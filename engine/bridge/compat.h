/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * @file compat.h names of OpenTTD internals that differ between the versions the bridge builds against
 *
 * OpenTTD 16 turned many plain enums into enum classes with new member names (CMD_END -> Commands::End, SM_NONE -> SwitchMode::None, ...). PYTTD_PICK(E, New, Old) is whichever of E::New and E::Old exists, decided at compile time, so the bridge needs no version checks. (A plain enum's members can be named through the enum too, e.g. SwitchMode::SM_NONE.)
 */

#ifndef PYTTD_BRIDGE_COMPAT_H
#define PYTTD_BRIDGE_COMPAT_H

#include "stdafx.h"
#include "openttd.h"
#include "command_type.h"
#include "driver.h"
#include "company_type.h"
#include "fileio_type.h"
#include "vehicle_type.h"
#include "network/network_type.h"
#include "script/script_config.hpp"
#if __has_include("saveload/saveload_func.h")
#	include "saveload/saveload_func.h"
#else
#	include "saveload/saveload.h"
#endif

#define PYTTD_PICK(E, NEW, OLD) ([]<typename T_ = E>() constexpr {if constexpr (requires { T_::NEW; }) { return T_::NEW; } else { return T_::OLD; }}())

namespace pyttd_bridge::compat {

inline constexpr auto COMMANDS_END = PYTTD_PICK(Commands, End, CMD_END);
inline constexpr int COMMAND_COUNT = static_cast<int>(COMMANDS_END);
inline constexpr auto CMD_COMPANY_CONTROL = PYTTD_PICK(Commands, CompanyControl, CMD_COMPANY_CTRL);
inline constexpr auto NEW_AI_COMPANY = PYTTD_PICK(CompanyCtrlAction, NewAI, CCA_NEW_AI);
inline constexpr auto REMOVE_REASON_NONE = PYTTD_PICK(CompanyRemoveReason, None, CRR_NONE);
inline constexpr auto CLIENT_ID_INVALID = PYTTD_PICK(ClientID, Invalid, INVALID_CLIENT_ID);

inline constexpr auto VEHICLE_TRAIN = PYTTD_PICK(VehicleType, Train, VEH_TRAIN);
inline constexpr auto VEHICLE_INVALID = PYTTD_PICK(VehicleType, Invalid, VEH_INVALID);

inline constexpr auto DRIVER_VIDEO = PYTTD_PICK(Driver::Type, Video, DT_VIDEO);

inline constexpr auto GAME_MENU = PYTTD_PICK(GameMode, Menu, GM_MENU);
inline constexpr auto GAME_NORMAL = PYTTD_PICK(GameMode, Normal, GM_NORMAL);
inline constexpr auto SWITCH_NONE = PYTTD_PICK(SwitchMode, None, SM_NONE);
inline constexpr auto SWITCH_NEW_GAME = PYTTD_PICK(SwitchMode, NewGame, SM_NEWGAME);
inline constexpr auto SWITCH_LOAD_GAME = PYTTD_PICK(SwitchMode, LoadGame, SM_LOAD_GAME);

inline constexpr auto CONFIG_FORCE_GAME = PYTTD_PICK(ScriptConfig::ScriptSettingSource, ForceCurrentGame, SSS_FORCE_GAME);

inline constexpr auto FILE_LOAD = PYTTD_PICK(SaveLoadOperation, Load, SLO_LOAD);
inline constexpr auto FILE_SAVE = PYTTD_PICK(SaveLoadOperation, Save, SLO_SAVE);
inline constexpr auto GAME_FILE = PYTTD_PICK(DetailedFileType, GameFile, DFT_GAME_FILE);
inline constexpr auto NO_SUBDIRECTORY = PYTTD_PICK(Subdirectory, None, NO_DIRECTORY);
using SaveResult = decltype(SaveOrLoad("", FILE_SAVE, GAME_FILE, NO_SUBDIRECTORY, false));
inline constexpr auto SAVE_OK = PYTTD_PICK(SaveResult, Ok, SL_OK);

} // namespace pyttd_bridge::compat

#endif /* PYTTD_BRIDGE_COMPAT_H */
