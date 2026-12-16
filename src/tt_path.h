/*
 * Tiny Titan resource path resolution.
 *
 * Shaders, images and fonts used to be loaded from hardcoded paths relative
 * to $HOME ("SPH/shaders/...") on the Pi and to the source tree elsewhere.
 * tt_path() resolves a relative resource name against, in order:
 *   1. the directory named by the TT_DATA_DIR environment variable
 *   2. the directory compiled in as TT_DATA_DIR (set by `make install`)
 *   3. the executable's directory and up to two levels above it
 *      (covers PREFIX/bin/.. and build/<platform>/../..)
 *   4. the current working directory
 * The first location where the file exists wins.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef TT_PATH_H
#define TT_PATH_H

/* Returns a pointer to a static buffer; up to 8 results may be live at once. */
const char *tt_path(const char *relative);

#endif
