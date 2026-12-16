/* SPDX-License-Identifier: MIT -- see tt_path.h */
#define _DEFAULT_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "tt_path.h"

#define TT_PATH_SLOTS 8

/* Directory containing the running executable (symlinks resolved). */
static int exe_dir(char *out, size_t len)
{
    char exe[PATH_MAX];
#ifdef __APPLE__
    uint32_t size = sizeof(exe);
    if (_NSGetExecutablePath(exe, &size) != 0)
        return -1;
#else
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0)
        return -1;
    exe[n] = '\0';
#endif
    char *slash = strrchr(exe, '/');
    if (!slash)
        return -1;
    *slash = '\0';
    snprintf(out, len, "%s", exe);
    return 0;
}

static int try_dir(char *out, size_t len, const char *dir, const char *rel)
{
    if (!dir || !dir[0])
        return 0;
    snprintf(out, len, "%s/%s", dir, rel);
    return access(out, R_OK) == 0;
}

const char *tt_path(const char *rel)
{
    static char slots[TT_PATH_SLOTS][PATH_MAX];
    static int next = 0;
    char *out = slots[next];
    next = (next + 1) % TT_PATH_SLOTS;

    if (rel[0] == '/') {
        snprintf(out, PATH_MAX, "%s", rel);
        return out;
    }

    if (try_dir(out, PATH_MAX, getenv("TT_DATA_DIR"), rel))
        return out;
#ifdef TT_DATA_DIR
    if (try_dir(out, PATH_MAX, TT_DATA_DIR, rel))
        return out;
#endif
    /* bin/.. (installed tree) or build/<platform>/../.. (source tree) */
    char dir[PATH_MAX];
    if (exe_dir(dir, sizeof(dir)) == 0) {
        for (int up = 0; up < 3; up++) {
            if (try_dir(out, PATH_MAX, dir, rel))
                return out;
            char *slash = strrchr(dir, '/');
            if (!slash || slash == dir)
                break;
            *slash = '\0';
        }
    }

    /* fall back to cwd-relative; callers report the missing file */
    snprintf(out, PATH_MAX, "%s", rel);
    return out;
}
