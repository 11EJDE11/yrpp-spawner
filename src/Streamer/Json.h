/**
*  yrpp-spawner
*
*  Copyright(C) 2026-present CnCNet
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

#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <Windows.h>

namespace Streamer
{
	// JSON text written front to back: the writer opens and closes objects and arrays and puts the
	// commas in. A null key is an array's element.
	class JsonWriter
	{
	public:
		JsonWriter& BeginObject(const char* key = nullptr) { Open(key, '{'); return *this; }
		JsonWriter& EndObject() { Close('}'); return *this; }
		JsonWriter& BeginArray(const char* key = nullptr) { Open(key, '['); return *this; }
		JsonWriter& EndArray() { Close(']'); return *this; }

		JsonWriter& Value(const char* key, int value)
		{
			Name(key);
			char text[16];
			sprintf_s(text, "%d", value);
			Out += text;
			return *this;
		}

		JsonWriter& Value(const char* key, double value)
		{
			Name(key);
			char text[32];
			sprintf_s(text, "%.3f", value);
			Out += text;
			return *this;
		}

		JsonWriter& Value(const char* key, bool value)
		{
			Name(key);
			Out += value ? "true" : "false";
			return *this;
		}

		JsonWriter& Value(const char* key, const char* value)
		{
			Name(key);
			if (!value)
			{
				Out += "null";
				return *this;
			}

			Quote(value);
			return *this;
		}

		JsonWriter& Value(const char* key, const wchar_t* value)
		{
			if (!value)
				return Value(key, static_cast<const char*>(nullptr));

			return Value(key, Utf8(value).c_str());
		}

		JsonWriter& Null(const char* key)
		{
			Name(key);
			Out += "null";
			return *this;
		}

		// Text that is already JSON.
		JsonWriter& Raw(const char* key, const std::string& json)
		{
			Name(key);
			Out += json;
			return *this;
		}

		const std::string& Text() const { return Out; }

		static std::string Utf8(const wchar_t* text)
		{
			if (!text || !*text)
				return {};

			const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			if (length <= 1)
				return {};

			std::string out(static_cast<size_t>(length - 1), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), length, nullptr, nullptr);
			return out;
		}

	private:
		std::string Out;
		std::vector<bool> First; // per open object or array: nothing written in it yet

		void Name(const char* key)
		{
			if (!First.empty())
			{
				if (!First.back())
					Out += ',';

				First.back() = false;
			}

			if (key)
			{
				Quote(key);
				Out += ':';
			}
		}

		void Open(const char* key, char bracket)
		{
			Name(key);
			Out += bracket;
			First.push_back(true);
		}

		void Close(char bracket)
		{
			Out += bracket;
			if (!First.empty())
				First.pop_back();
		}

		void Quote(const char* text)
		{
			Out += '"';
			for (const char* p = text; *p; ++p)
			{
				const unsigned char c = static_cast<unsigned char>(*p);
				switch (c)
				{
				case '"': Out += "\\\""; break;
				case '\\': Out += "\\\\"; break;
				case '\n': Out += "\\n"; break;
				case '\r': Out += "\\r"; break;
				case '\t': Out += "\\t"; break;
				default:
					if (c < 0x20)
					{
						char escaped[8];
						sprintf_s(escaped, "\\u%04x", c);
						Out += escaped;
					}
					else
					{
						Out += static_cast<char>(c);
					}
					break;
				}
			}
			Out += '"';
		}
	};

	// The few things read from what an overlay sends: flat objects of strings, booleans and numbers.
	inline bool JsonFind(const std::string& text, const char* key, size_t& valueAt)
	{
		const std::string quoted = std::string("\"") + key + "\"";
		size_t at = text.find(quoted);
		while (at != std::string::npos)
		{
			size_t p = at + quoted.size();
			while (p < text.size() && (text[p] == ' ' || text[p] == '\t' || text[p] == '\r' || text[p] == '\n'))
				++p;

			if (p < text.size() && text[p] == ':')
			{
				++p;
				while (p < text.size() && (text[p] == ' ' || text[p] == '\t' || text[p] == '\r' || text[p] == '\n'))
					++p;

				valueAt = p;
				return true;
			}

			at = text.find(quoted, at + 1);
		}

		return false;
	}

	inline bool JsonString(const std::string& text, const char* key, std::string& out)
	{
		size_t p;
		if (!JsonFind(text, key, p) || p >= text.size() || text[p] != '"')
			return false;

		const size_t end = text.find('"', p + 1);
		if (end == std::string::npos)
			return false;

		out = text.substr(p + 1, end - p - 1);
		return true;
	}

	inline bool JsonBool(const std::string& text, const char* key, bool& out)
	{
		size_t p;
		if (!JsonFind(text, key, p))
			return false;

		if (text.compare(p, 4, "true") == 0)
			out = true;
		else if (text.compare(p, 5, "false") == 0)
			out = false;
		else
			return false;

		return true;
	}

	inline bool JsonNumber(const std::string& text, const char* key, double& out)
	{
		size_t p;
		if (!JsonFind(text, key, p) || p >= text.size())
			return false;

		char* end = nullptr;
		const double value = std::strtod(text.c_str() + p, &end);
		if (end == text.c_str() + p || !std::isfinite(value))
			return false;

		out = value;
		return true;
	}
}
