/* SPDX-License-Identifier: MIT -- see pihpc_path.h */
#define _DEFAULT_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "pihpc_path.h"

#define PIHPC_PATH_SLOTS 8

/* Directory containing the running executable (symlinks resolved), and the
 * executable's own name in *name (may be NULL). */
static int exe_dir(char *out, size_t len, char *name, size_t name_len)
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
    if (name)
        snprintf(name, name_len, "%s", slash + 1);
    if (strlen(exe) >= len)
        return -1;
    memcpy(out, exe, strlen(exe) + 1);
    return 0;
}

static int try_dir(char *out, size_t len, const char *dir, const char *rel)
{
    if (!dir || !dir[0])
        return 0;
    int n = snprintf(out, len, "%s/%s", dir, rel);
    if (n < 0 || (size_t)n >= len)
        return 0;
    return access(out, R_OK) == 0;
}

const char *pihpc_path(const char *rel)
{
    static char slots[PIHPC_PATH_SLOTS][PATH_MAX];
    static int next = 0;
    char *out = slots[next];
    next = (next + 1) % PIHPC_PATH_SLOTS;

    if (rel[0] == '/' || strlen(rel) >= PATH_MAX) {
        snprintf(out, PATH_MAX, "%.*s", PATH_MAX - 1, rel);
        return out;
    }

    if (try_dir(out, PATH_MAX, getenv("PIHPC_DATA_DIR"), rel))
        return out;
#ifdef PIHPC_DATA_DIR
    if (try_dir(out, PATH_MAX, PIHPC_DATA_DIR, rel))
        return out;
#endif
    /* bin/.. (installed tree) or build/<platform>/../.. (source tree) */
    char dir[PATH_MAX], name[NAME_MAX + 1], share[PATH_MAX];
    if (exe_dir(dir, sizeof(dir), name, sizeof(name)) == 0) {
        /* <prefix>/bin/<app> -> <prefix>/share/pihpc/<app> (make install) */
        int n = snprintf(share, sizeof(share), "%s/../share/pihpc/%s", dir, name);
        if (n > 0 && (size_t)n < sizeof(share) && try_dir(out, PATH_MAX, share, rel))
            return out;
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
    memcpy(out, rel, strlen(rel) + 1);
    return out;
}
