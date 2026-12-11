/**
*  yrpp-spawner
*
*  Copyright(C) 2022-present CnCNet
*
*  This program is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation, either version 3 of the License, or
*  (at your option) any later version.
*
*  This program is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with this program.If not, see <http://www.gnu.org/licenses/>.
*/

// Taken from the observer sidebar pages (branch sidebar-pages-yrbuild), which draw the same cameos.

#include "Observers.Cameo.h"

#include <AircraftTypeClass.h>
#include <BuildingTypeClass.h>
#include <CCINIClass.h>
#include <ConvertClass.h>
#include <Drawing.h>
#include <FileFormats/SHP.h>
#include <FileSystem.h>
#include <InfantryTypeClass.h>
#include <PCX.h>
#include <Surface.h>
#include <TechnoTypeClass.h>
#include <UnitTypeClass.h>

#include <cstring>
#include <unordered_map>

namespace ObserverCameo
{
	namespace
	{
		// A frame of a shape as palette indices on its full canvas, 0 for transparent.
		bool DecodeFrame(SHPStruct* pShape, int frame, std::vector<uint8_t>& pixels, int& width, int& height)
		{
			const auto pFile = pShape ? pShape->GetData() : nullptr;
			if (!pFile || frame >= pFile->Frames)
				return false;

			width = pFile->Width;
			height = pFile->Height;
			pixels.assign(static_cast<size_t>(width) * height, 0);

			const auto& header = pFile->GetFrameHeader(frame);
			const auto pData = pShape->GetPixels(frame);
			if (!pData || header.Width <= 0 || header.Height <= 0)
				return true;

			auto put = [&](int x, int y, uint8_t value)
			{
				const int px = header.Left + x;
				const int py = header.Top + y;
				if (px >= 0 && px < width && py >= 0 && py < height)
					pixels[static_cast<size_t>(py) * width + px] = value;
			};

			if (header.Flags & 2)
			{
				// Scanlines, each led by its length; with bit 1 also set, runs of 0 are packed as 0, count.
				const bool packed = (header.Flags & 1) != 0;
				auto pLine = pData;
				for (int y = 0; y < header.Height; ++y)
				{
					const int length = *reinterpret_cast<const uint16_t*>(pLine);
					if (length < 2)
						break;

					auto p = pLine + 2;
					const auto pEnd = pLine + length;
					int x = 0;
					while (p < pEnd && x < header.Width)
					{
						const uint8_t value = *p++;
						if (packed && value == 0)
						{
							if (p >= pEnd)
								break;

							x += *p++;
						}
						else
						{
							put(x++, y, value);
						}
					}

					pLine = pEnd;
				}
			}
			else
			{
				for (int y = 0; y < header.Height; ++y)
				{
					for (int x = 0; x < header.Width; ++x)
						put(x, y, pData[y * header.Width + x]);
				}
			}

			return true;
		}

		void Unpack(uint16_t color, int& r, int& g, int& b)
		{
			r = ((color >> Drawing::RedShiftLeft) & (0xFF >> Drawing::RedShiftRight)) << Drawing::RedShiftRight;
			g = ((color >> Drawing::GreenShiftLeft) & (0xFF >> Drawing::GreenShiftRight)) << Drawing::GreenShiftRight;
			b = ((color >> Drawing::BlueShiftLeft) & (0xFF >> Drawing::BlueShiftRight)) << Drawing::BlueShiftRight;
		}

		// The game's stand-in for a type without a cameo of its own (XXICON.SHP, or what Phobos's
		// MissingCameo= names in its place).
		bool IsMissingCameo(const SHPStruct* pShape)
		{
			const auto pReference = pShape ? pShape->AsReference() : nullptr;
			return !pShape || (pReference && pReference->Filename && _strnicmp(pReference->Filename, "XXICON", 6) == 0);
		}

		bool SameCameoName(const SHPStruct* pShape, const char* pName)
		{
			const auto pReference = pShape ? pShape->AsReference() : nullptr;
			if (!pReference || !pReference->Filename)
				return false;

			const size_t length = strlen(pName);
			return _strnicmp(pReference->Filename, pName, length) == 0
				&& (!pReference->Filename[length] || pReference->Filename[length] == '.');
		}

		// The cameo the game already loaded for some type under this name, if any.
		template <typename TType>
		SHPStruct* LoadedCameo(const DynamicVectorClass<TType*>& types, const char* pName)
		{
			for (const auto pType : types)
			{
				const auto pShape = pType ? pType->GetCameo() : nullptr;
				if (SameCameoName(pShape, pName))
					return pShape;
			}

			return nullptr;
		}

		// The game reads a type's cameo only the first time it reads its rules, from the art of the image
		// it has then. A type given another Image= later keeps that first cameo: Blitz's buildable oil
		// derrick (NAPSYB, the psychic beacon, Image=CAOILD) keeps the beacon's PSYBICON, where Ares's
		// build strip shows the CAOILDICON its image's art names. When the two differ, the cameo the game
		// loaded under that name for another type (here CAOILD's) is used; nothing is loaded here.
		std::unordered_map<const TechnoTypeClass*, SHPStruct*> ImageCameos;

		SHPStruct* CameoOf(const TechnoTypeClass* pType)
		{
			if (!pType)
				return nullptr;

			const auto found = ImageCameos.find(pType);
			if (found != ImageCameos.end())
				return found->second;

			auto pShape = pType->GetCameo();

			char name[0x20] = "";
			if (pType->ImageFile[0]
				&& CCINIClass::INI_Art.ReadString(pType->ImageFile, "Cameo", "", name, sizeof(name)) > 0
				&& !SameCameoName(pShape, name))
			{
				SHPStruct* pImageCameo = LoadedCameo(BuildingTypeClass::Array, name);
				if (!pImageCameo)
					pImageCameo = LoadedCameo(UnitTypeClass::Array, name);
				if (!pImageCameo)
					pImageCameo = LoadedCameo(InfantryTypeClass::Array, name);
				if (!pImageCameo)
					pImageCameo = LoadedCameo(AircraftTypeClass::Array, name);

				if (pImageCameo)
					pShape = pImageCameo;
			}

			// A building with no cameo that packs into a unit - a construction yard - shows the unit's (the MCV).
			if (IsMissingCameo(pShape) && pType->WhatAmI() == AbstractType::BuildingType && pType->UndeploysInto)
			{
				const auto pUnitCameo = pType->UndeploysInto->GetCameo();
				if (!IsMissingCameo(pUnitCameo))
					pShape = pUnitCameo;
			}

			ImageCameos.emplace(pType, pShape);
			return pShape;
		}

		// Ares's PCX cameos: CameoPCX= (AltCameoPCX= when spied) in the art section of the type's image.
		std::unordered_map<const TechnoTypeClass*, BSurface*> PcxCameos[2];

		BSurface* PcxCameoOf(const TechnoTypeClass* pType, bool alt)
		{
			auto& cache = PcxCameos[alt ? 1 : 0];
			const auto found = cache.find(pType);
			if (found != cache.end())
				return found->second;

			BSurface* pSurface = nullptr;
			char name[0x40] = "";
			if (pType->ImageFile[0]
				&& CCINIClass::INI_Art.ReadString(pType->ImageFile, alt ? "AltCameoPCX" : "CameoPCX", "", name, sizeof(name)) > 0
				&& PCX::Instance.LoadFile(name))
			{
				pSurface = PCX::Instance.GetSurface(name);
			}

			cache.emplace(pType, pSurface);
			return pSurface;
		}

	}

	bool CameoImage(const TechnoTypeClass* pType, SHPStruct* pShape, std::vector<uint32_t>& rgba, int& width, int& height)
	{
		// Ares's PCX cameo first, as the build strip; purple is see-through.
		if (BSurface* pPcx = pType ? PcxCameoOf(pType, false) : nullptr)
		{
			width = pPcx->GetWidth();
			height = pPcx->GetHeight();
			const auto pBase = pPcx->GetBytesPerPixel() == 2 ? static_cast<const uint8_t*>(pPcx->Lock(0, 0)) : nullptr;
			if (pBase && width > 0 && height > 0)
			{
				const int pitch = pPcx->GetPitch();
				rgba.assign(static_cast<size_t>(width) * height, 0);
				for (int y = 0; y < height; ++y)
				{
					const auto pRow = reinterpret_cast<const uint16_t*>(pBase + static_cast<size_t>(y) * pitch);
					for (int x = 0; x < width; ++x)
					{
						if (pRow[x] == PCX::DefaultTransparentColor)
							continue;

						int r, g, b;
						Unpack(pRow[x], r, g, b);
						rgba[static_cast<size_t>(y) * width + x] = 0xFF000000u | (b << 16) | (g << 8) | r;
					}
				}

				pPcx->Unlock();
				return true;
			}

			if (pBase)
				pPcx->Unlock();
		}

		if (!pShape && pType)
			pShape = CameoOf(pType);

		const auto pDrawer = FileSystem::CAMEO_PAL;
		std::vector<uint8_t> pixels;
		if (!pShape || !pDrawer || pDrawer->BytesPerPixel != 2 || !DecodeFrame(pShape, 0, pixels, width, height)
			|| width <= 0 || height <= 0)
		{
			return false;
		}

		const auto pPalette = reinterpret_cast<const uint16_t*>(pDrawer->PaletteData);
		rgba.assign(static_cast<size_t>(width) * height, 0);
		for (size_t i = 0; i < pixels.size(); ++i)
		{
			if (!pixels[i])
				continue;

			int r, g, b;
			Unpack(pPalette[pixels[i]], r, g, b);
			rgba[i] = 0xFF000000u | (b << 16) | (g << 8) | r;
		}

		return true;
	}

	void Forget()
	{
		ImageCameos.clear();
		PcxCameos[0].clear();
		PcxCameos[1].clear();
	}
}
