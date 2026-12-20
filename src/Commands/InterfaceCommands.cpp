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

#include "InterfaceCommands.h"
#include "Commands.h"

#include <Misc/HideInterface.h>

#include <StringTable.h>

namespace Commands
{
	namespace
	{
		const wchar_t* InterfaceCategory()
		{
			return StringTable::TryFetchString("TXT_INTERFACE", L"Interface");
		}

		class ToggleSidebarCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ToggleSidebar"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_TOGGLE_SIDEBAR", L"Show/Hide Sidebar"); }

			virtual const wchar_t* GetUICategory() const override { return InterfaceCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_TOGGLE_SIDEBAR_DESC",
					L"Hides the sidebar and the bottom bar.");
			}

			virtual void Execute(WWKey) const override { HideInterface::Toggle(HideInterface::Part::Sidebar); }
		};

		class ToggleBottomBarCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ToggleBottomBar"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_TOGGLE_BOTTOM_BAR", L"Show/Hide Bottom Bar"); }

			virtual const wchar_t* GetUICategory() const override { return InterfaceCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_TOGGLE_BOTTOM_BAR_DESC",
					L"Hides the bottom command bar.");
			}

			virtual void Execute(WWKey) const override { HideInterface::Toggle(HideInterface::Part::BottomBar); }
		};

		class ToggleSuperWeaponTimersCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ToggleSuperWeaponTimers"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_TOGGLE_SW_TIMERS", L"Show/Hide Superweapon Timers"); }

			virtual const wchar_t* GetUICategory() const override { return InterfaceCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_TOGGLE_SW_TIMERS_DESC",
					L"Hides the superweapon timers at the bottom right.");
			}

			virtual void Execute(WWKey) const override { HideInterface::Toggle(HideInterface::Part::Timers); }
		};

		class ToggleMinimapCommandClass : public CommandClass
		{
		public:
			virtual const char* GetName() const override { return "ToggleMinimap"; }

			virtual const wchar_t* GetUIName() const override
				{ return StringTable::TryFetchString("TXT_TOGGLE_MINIMAP", L"Show/Hide Minimap"); }

			virtual const wchar_t* GetUICategory() const override { return InterfaceCategory(); }

			virtual const wchar_t* GetUIDescription() const override
			{
				return StringTable::TryFetchString("TXT_TOGGLE_MINIMAP_DESC",
					L"With the sidebar hidden, keeps the radar in a corner of the battlefield.");
			}

			virtual void Execute(WWKey) const override { HideInterface::ToggleMinimap(); }
		};
	}

	void RegisterInterfaceCommands()
	{
		MakeCommand<ToggleSidebarCommandClass>();
		MakeCommand<ToggleBottomBarCommandClass>();
		MakeCommand<ToggleSuperWeaponTimersCommandClass>();
		MakeCommand<ToggleMinimapCommandClass>();
	}
}
