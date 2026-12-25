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
/* ui_proposals.h - the compile switch for the PROPOSED pages (6 Dec 2026, R72: "Some interface
 * proposals/mockups/etc that I can actually see with actual features in the firmware would help me decide").
 * FMX_UI_PROPOSALS = 1 (the default since queue 35, project decision of 11 Dec 2026): the pages are
 * wired in ui_screen.c (ENV, LFO, SEL on Home; handover/q35-pages-1211.md) and listed in fm1.toml.
 * FMX_UI_PROPOSALS = 0: pg_env.c, pg_lfo.c, pg_browse.c and ui_fav.c compile to nothing and no button reaches
 * them. Own code. Every word on these pages is PROVISIONAL (names wait for the user, R70). */
#ifndef UI_PROPOSALS_H
#define UI_PROPOSALS_H
#ifndef FMX_UI_PROPOSALS
#define FMX_UI_PROPOSALS 1                    /* on since queue 35 (project decision of 11 Dec 2026) */
#endif
#endif
