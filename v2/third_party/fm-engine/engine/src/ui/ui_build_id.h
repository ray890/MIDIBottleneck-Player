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
/* ui_build_id.h - the build label shown on the start screen and the monitor page. Own code.
 * The device build (tools/build-device.ps1) replaces this file in its staging copy with one line
 * `#define FMX_BUILD_ID "B YYMMDD-HHMM abcdef1"`: the commit date in UTC and the short commit,
 * with "+" when firmware/ has uncommitted changes. No wall clock, so two builds of one commit
 * stay identical. This default is used by the PC builds. */
#ifndef FMX_BUILD_ID
#define FMX_BUILD_ID "B PC-BUILD"
#endif
