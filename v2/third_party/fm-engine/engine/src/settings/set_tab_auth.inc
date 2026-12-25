/* FM engine package: the FM synthesis engine of the FM-1 custom firmware, for PC players.
 * Copyright (C) 2026 Ray890
 *
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
 * Public License as published by the Free Software Foundation, version 3 of the License.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along with this program (the file COPYING).
 * If not, see <https://www.gnu.org/licenses/>. Third-party parts: THIRD-PARTY-LICENSES.md. */
/* set_tab_auth.inc - group SET_G_AUTH (0x10): the computer link's permission (REMOTE, user decision
   2026-11-24, R103; src/auth/auth_remote.c). The whole group is panel-only (auth_setting_class), so no
   computer command can change these. "REMOTE" is the user's word. "ASK FIRST" is PROVISIONAL (the user's
   to rename): ON = the screen asks "ALLOW COMPUTER?" once per switch-on of REMOTE; OFF = allowed directly. */
SETROW(SET_AUTH_REMOTE, 0, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 0, "REMOTE", 0)
SETROW(SET_AUTH_ASK, 0, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 1, "ASK FIRST", 0)   /* PROVISIONAL name */
/* 6 Dec (user, R212: "maybe a bluetooth setting in global settings would be good and the setting carries through reboots").
   Kept in this group on purpose: it is the last group set_task() applies, so adding the row moves no other row's delivery
   (golden sim/s15_gm4_regression, see the comment at 0x0300 in set_tab_keys.inc). Panel-only like the rest of the group.
   PROVISIONAL: the name is a placeholder (PH); the DEFAULT (OFF here) is not decided yet, it is the user's to choose.
   Shown only in Bluetooth builds (set_wire_live). */
SETROW(SET_AUTH_BLUETOOTH, 0, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 0, "BLUETOOTH", 0)   /* PH name; PH default OFF (open with the user) */
#if FMX_UNRESTRICTED
/* 24 Dec (R248, R251): never saved, so off after every power-on; panel-only like the rest of the group. */
SETROW(SET_AUTH_UNRESTRICTED, N_, SET_FMT_ONOFF, MN(BRIDGE), 0, 1, 0, "UNRESTRICTED", 0)
#endif
