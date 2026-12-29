/* The login screen's access to the user's theme. The greeter runs as its
 * own system user (_greetd), and home folders are 0700. ACLs give that one
 * user exactly this, and nothing to anyone else:
 *
 *   ~                       pass through (x)
 *   ~/.stack                pass through (x)
 *   ~/.stack/themes         read (r-x), files r--, new files inherit it
 *   ~/.stack/backgrounds    the same
 */
#include "stack-theme.h"
#include "core/core.h"

#include <acl/libacl.h>
#include <dirent.h>
#include <errno.h>
#include <pwd.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/stat.h>

#ifndef GREETER_USER
#define GREETER_USER "_greetd"
#endif

enum { P_X = 1, P_R = 4 };

typedef struct {
    char *path;
    int perms;          /* for the access ACL */
    int dflt;           /* also a default ACL (r-x) */
} Target;

static GPtrArray *targets(const char *home)
{
    GPtrArray *t = g_ptr_array_new();
    char *themes = g_build_filename(home, ".stack", "themes", NULL);
    char *bgs = g_build_filename(home, ".stack", "backgrounds", NULL);
    Target *x;

    x = g_new0(Target, 1); x->path = g_strdup(home); x->perms = P_X; g_ptr_array_add(t, x);
    x = g_new0(Target, 1); x->path = g_build_filename(home, ".stack", NULL); x->perms = P_X;
    g_ptr_array_add(t, x);
    const char *dirs[] = { themes, bgs };
    for (int i = 0; i < 2; i++) {
        x = g_new0(Target, 1);
        x->path = g_strdup(dirs[i]);
        x->perms = P_R | P_X;
        x->dflt = 1;
        g_ptr_array_add(t, x);
        DIR *d = opendir(dirs[i]);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])))
                continue;
            char *p = g_build_filename(dirs[i], e->d_name, NULL);
            struct stat st;
            /* links (default.stack-theme) have no ACL of their own */
            if (lstat(p, &st) == 0 && (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) {
                x = g_new0(Target, 1);
                x->path = p;
                x->perms = S_ISDIR(st.st_mode) ? P_R | P_X : P_R;
                x->dflt = S_ISDIR(st.st_mode);
                g_ptr_array_add(t, x);
            } else {
                g_free(p);
            }
        }
        if (d)
            closedir(d);
    }
    g_free(themes);
    g_free(bgs);
    return t;
}

static void free_targets(GPtrArray *t)
{
    for (guint i = 0; i < t->len; i++) {
        Target *x = t->pdata[i];
        g_free(x->path);
        g_free(x);
    }
    g_ptr_array_free(t, TRUE);
}

static acl_entry_t find_user(acl_t acl, uid_t uid)
{
    acl_entry_t e;
    for (int r = acl_get_entry(acl, ACL_FIRST_ENTRY, &e); r == 1;
         r = acl_get_entry(acl, ACL_NEXT_ENTRY, &e)) {
        acl_tag_t tag;
        if (acl_get_tag_type(e, &tag) == 0 && tag == ACL_USER) {
            uid_t *q = acl_get_qualifier(e);
            int match = q && *q == uid;
            acl_free(q);
            if (match)
                return e;
        }
    }
    return NULL;
}

static int perms_of(acl_entry_t e)
{
    acl_permset_t ps;
    if (acl_get_permset(e, &ps) < 0)
        return 0;
    return (acl_get_perm(ps, ACL_READ) == 1 ? P_R : 0) | (acl_get_perm(ps, ACL_EXECUTE) == 1 ? P_X : 0);
}

static int mask_of(acl_t acl)
{
    acl_entry_t e;
    for (int r = acl_get_entry(acl, ACL_FIRST_ENTRY, &e); r == 1;
         r = acl_get_entry(acl, ACL_NEXT_ENTRY, &e)) {
        acl_tag_t tag;
        if (acl_get_tag_type(e, &tag) == 0 && tag == ACL_MASK)
            return perms_of(e);
    }
    return P_R | P_X;   /* no mask: nothing limits */
}

/* 1: the user has at least perms, 0: not, -1: error (errno) */
static int has(const char *path, acl_type_t type, uid_t uid, int perms)
{
    acl_t acl = acl_get_file(path, type);
    if (!acl)
        return -1;
    acl_entry_t e = find_user(acl, uid);
    int ok = e && (perms_of(e) & mask_of(acl) & perms) == perms;
    acl_free(acl);
    return ok;
}

/* Give uid perms on path (or take its entry away), recalculating the mask.
 * A default ACL that ends up without named entries is removed. */
static int set(const char *path, acl_type_t type, uid_t uid, int perms, int on)
{
    acl_t acl = acl_get_file(path, type);
    if (!acl)
        return -1;
    if (type == ACL_TYPE_DEFAULT && acl_entries(acl) == 0) {
        if (!on) {
            acl_free(acl);
            return 0;
        }
        struct stat st;
        acl_free(acl);
        if (stat(path, &st) < 0 || !(acl = acl_from_mode(st.st_mode & 0777)))
            return -1;
    }
    acl_entry_t e = find_user(acl, uid);
    int r = 0;
    if (on) {
        acl_permset_t ps;
        if (!e && (acl_create_entry(&acl, &e) < 0 || acl_set_tag_type(e, ACL_USER) < 0 ||
                   acl_set_qualifier(e, &uid) < 0))
            r = -1;
        if (r == 0 && acl_get_permset(e, &ps) == 0) {
            acl_clear_perms(ps);
            if (perms & P_R) acl_add_perm(ps, ACL_READ);
            if (perms & P_X) acl_add_perm(ps, ACL_EXECUTE);
            acl_set_permset(e, ps);
        }
    } else if (e) {
        acl_delete_entry(acl, e);
    }
    if (r == 0 && acl_calc_mask(&acl) < 0)
        r = -1;
    if (r == 0) {
        int named = 0;
        acl_entry_t x;
        for (int g = acl_get_entry(acl, ACL_FIRST_ENTRY, &x); g == 1;
             g = acl_get_entry(acl, ACL_NEXT_ENTRY, &x)) {
            acl_tag_t tag;
            if (acl_get_tag_type(x, &tag) == 0 && (tag == ACL_USER || tag == ACL_GROUP))
                named = 1;
        }
        if (type == ACL_TYPE_DEFAULT && !named)
            r = acl_delete_def_file(path);
        else
            r = acl_set_file(path, type, acl);
    }
    int saved = errno;
    acl_free(acl);
    errno = saved;
    return r;
}

static int greeter_uid(uid_t *uid)
{
    struct passwd *pw = getpwnam(GREETER_USER);
    if (!pw)
        return -1;
    *uid = pw->pw_uid;
    return 0;
}

StackThemeAccess stack_theme_greeter_access(void)
{
    uid_t uid;
    if (greeter_uid(&uid) < 0)
        return STACK_THEME_ACCESS_NO_GREETER;
    const char *home = g_get_home_dir();
    acl_t probe = acl_get_file(home, ACL_TYPE_ACCESS);
    if (!probe && (errno == ENOTSUP || errno == EOPNOTSUPP))
        return STACK_THEME_ACCESS_UNSUPPORTED;
    if (probe)
        acl_free(probe);

    GPtrArray *t = targets(home);
    int yes = 0, no = 0;
    for (guint i = 0; i < t->len; i++) {
        Target *x = t->pdata[i];
        int a = has(x->path, ACL_TYPE_ACCESS, uid, x->perms);
        int d = x->dflt ? has(x->path, ACL_TYPE_DEFAULT, uid, P_R | P_X) : 1;
        if (a < 0 && errno == ENOENT) {     /* a folder not made yet */
            no++;
            continue;
        }
        if (a == 1 && d == 1)
            yes++;
        else
            no++;
    }
    free_targets(t);
    if (!no)
        return STACK_THEME_ACCESS_ON;
    /* home and ~/.stack alone (x only) don't count as having switched it on */
    return yes > 2 ? STACK_THEME_ACCESS_PARTIAL : STACK_THEME_ACCESS_OFF;
}

gboolean stack_theme_set_greeter_access(gboolean on, GError **error)
{
    uid_t uid;
    if (greeter_uid(&uid) < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                    "There is no login screen user (%s) on this system", GREETER_USER);
        return FALSE;
    }
    const char *home = g_get_home_dir();
    if (on) {
        char *themes = g_build_filename(home, ".stack", "themes", NULL);
        char *bgs = g_build_filename(home, ".stack", "backgrounds", NULL);
        int ok = st_mkdir_p(themes, 0700) == 0 && st_mkdir_p(bgs, 0700) == 0;
        int e = errno;
        g_free(themes);
        g_free(bgs);
        if (!ok) {
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(e), "Can't make ~/.stack: %s",
                        g_strerror(e));
            return FALSE;
        }
    }
    GPtrArray *t = targets(home);
    gboolean ok = TRUE;
    /* switching off: the files first, home last */
    for (guint n = 0; n < t->len && ok; n++) {
        Target *x = t->pdata[on ? n : t->len - 1 - n];
        if (set(x->path, ACL_TYPE_ACCESS, uid, x->perms, on) < 0 ||
            (x->dflt && set(x->path, ACL_TYPE_DEFAULT, uid, P_R | P_X, on) < 0)) {
            int e = errno;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(e), "%s: %s", x->path,
                        e == ENOTSUP || e == EOPNOTSUPP
                            ? "this filesystem doesn't support ACLs" : g_strerror(e));
            ok = FALSE;
        }
    }
    free_targets(t);
    return ok;
}
