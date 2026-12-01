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

#include "ShroudViewCommands.h"
#include "Commands.h"

#include <Misc/ShroudView.h>
#include <Replay/ReplaySystem.h>

#include <HouseClass.h>
#include <StringTable.h>

namespace Commands
{
	namespace
	{
		const wchar_t* SpectatorCategory()
		{
			return StringTable::TryFetchString("TXT_SPECTATOR_CATEGORY", L"Spectator");
		}

		// Only for a spectator or a replay viewer; a player's key press does nothing.
		bool CanStep()
		{
			return ReplaySystem::IsPlaybackActive() || HouseClass::IsCurrentPlayerObserver();
		}

		class ShroudViewNextCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ShroudViewNext"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_SHROUD_VIEW_NEXT", L"Next Player's View"); }

			virtual const wchar_t* GetUICategory() const override { return SpectatorCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_SHROUD_VIEW_NEXT_DESC",
					L"Shows what the next player can see: their shroud, and in a replay their sidebar too. "
					L"After the last player comes the whole map.");
			}

			virtual void Execute(WWKey) const override
			{
				if (CanStep())
					ShroudView::Step(1);
			}
		};

		class ShroudViewPreviousCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ShroudViewPrevious"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_SHROUD_VIEW_PREVIOUS", L"Previous Player's View"); }

			virtual const wchar_t* GetUICategory() const override { return SpectatorCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_SHROUD_VIEW_PREVIOUS_DESC",
					L"Shows what the previous player can see. Before the first player comes the whole map.");
			}

			virtual void Execute(WWKey) const override
			{
				if (CanStep())
					ShroudView::Step(-1);
			}
		};

		class ShroudViewWholeMapCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ShroudViewWholeMap"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_SHROUD_VIEW_WHOLE", L"Whole Map View"); }

			virtual const wchar_t* GetUICategory() const override { return SpectatorCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_SHROUD_VIEW_WHOLE_DESC",
					L"Goes back to showing the whole map, as a spectator sees it.");
			}

			virtual void Execute(WWKey) const override
			{
				if (CanStep())
					ShroudView::Show(nullptr);
			}
		};
	}

	void RegisterShroudViewCommands()
	{
		MakeCommand<ShroudViewNextCommandClass>();
		MakeCommand<ShroudViewPreviousCommandClass>();
		MakeCommand<ShroudViewWholeMapCommandClass>();
	}
}
