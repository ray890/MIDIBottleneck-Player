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
/* boot_safe.h - "is this a safe-mode start?" for the modules that load or save stored data (blueprint 17.5).
 * In safe mode they start from factory values, read nothing stored and queue no save.
 * Weak, so a test or build that links such a module without boot.c counts as a normal start. Never include this
 * file in boot.c or in a file that defines boot_safe_mode(). Own code. */
#ifndef BOOT_SAFE_H
#define BOOT_SAFE_H

extern int boot_safe_mode(void) __attribute__((weak));   /* ctx: ANY. boot.h; decided before the first module loads anything */

/* ctx: ANY (flash code) */
static inline int boot_is_safe(void) { return &boot_safe_mode != 0 && boot_safe_mode() != 0; }

#endif
