/* The user's files: making folders and pointing the default link. */
#include "core.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int st_mkdir_p(const char *path, int mode)
{
    char *p = strdup(path);
    if (!p)
        abort();
    for (char *s = p + 1; *s; s++) {
        if (*s != '/')
            continue;
        *s = '\0';
        if (mkdir(p, (mode_t)mode) < 0 && errno != EEXIST) {
            free(p);
            return -1;
        }
        *s = '/';
    }
    int r = mkdir(p, (mode_t)mode) < 0 && errno != EEXIST ? -1 : 0;
    free(p);
    return r;
}

static int has_suffix(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a > b && strcmp(s + a - b, suf) == 0;
}

int st_set_default(const char *home, const char *datadir, const char *theme, char **error)
{
    *error = NULL;
    char *dir = st_printf("%s/.stack/themes", home);
    char *link = st_printf("%s/default.stack-theme", dir);
    char *target = NULL;
    int r = -1;

    if (strchr(theme, '/') || has_suffix(theme, ".stack-theme")) {
        target = realpath(theme, NULL);
        char *real_dir = realpath(dir, NULL);
        size_t n = real_dir ? strlen(real_dir) : 0;
        if (target && n && strncmp(target, real_dir, n) == 0 && target[n] == '/' &&
            !strchr(target + n + 1, '/')) {
            /* one of your own: relative, so it survives moving ~ */
            char *rel = strdup(target + n + 1);
            free(target);
            target = rel;
        }
        free(real_dir);
    } else {
        char *mine = st_printf("%s/%s.stack-theme", dir, theme);
        char *pre = datadir ? st_printf("%s/%s.stack-theme", datadir, theme) : NULL;
        if (access(mine, R_OK) == 0)
            target = st_printf("%s.stack-theme", theme);   /* relative: survives moving ~ */
        else if (pre && access(pre, R_OK) == 0)
            target = realpath(pre, NULL);      /* absolute, even if datadir isn't */
        free(mine);
        free(pre);
    }
    if (!target) {
        *error = st_printf("no theme '%s'", theme);
        goto out;
    }

    StOptions o = { .home = home, .datadir = datadir };
    char *check = target[0] == '/' ? strdup(target) : st_printf("%s/%s", dir, target);
    StResult *res = st_load_file(check, &o);
    free(check);
    if (res->error) {
        *error = st_printf("%s", res->error);
        st_result_free(res);
        goto out;
    }
    st_result_free(res);

    char *stack = st_printf("%s/.stack", home);
    int made = st_mkdir_p(stack, 0700) == 0 && st_mkdir_p(dir, 0700) == 0;
    free(stack);
    if (!made) {
        *error = st_printf("%s: %s", dir, strerror(errno));
        goto out;
    }
    char *tmp = st_printf("%s.tmp", link);
    unlink(tmp);
    if (symlink(target, tmp) < 0 || rename(tmp, link) < 0) {
        *error = st_printf("%s: %s", link, strerror(errno));
        unlink(tmp);
    } else {
        r = 0;
    }
    free(tmp);
out:
    free(target);
    free(link);
    free(dir);
    return r;
}
