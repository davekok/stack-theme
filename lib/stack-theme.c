/* The GTK side of libstacktheme: the public API, watching the default theme
 * in the GLib main loop and keeping a CSS provider current. */
#include "core/core.h"
#include "stack-theme.h"

#include <pwd.h>
#include <string.h>
#include <unistd.h>

#ifndef DATADIR
#define DATADIR "/usr/share/stack-theme"
#endif

_Static_assert((int)STACK_THEME_N_KEYS == (int)ST_N_KEYS, "keys.def");
_Static_assert((int)STACK_THEME_N_FONTS == (int)ST_N_FONTS, "fonts.def");

struct StackTheme {
    StResult *res;
    StackThemeColor colors[ST_N_KEYS];
    GtkCssProvider *provider;
    StackThemeChanged cb;
    void *user;
    char *home;
    GPtrArray *monitors;
    guint reload_id;
};

const char *stack_theme_data_dir(void)
{
    const char *env = g_getenv("STACK_THEME_DATADIR");
    return env && *env ? env : DATADIR;
}

char *stack_theme_user_dir(void)
{
    return g_build_filename(g_get_home_dir(), ".stack", "themes", NULL);
}

static void fill_options(StOptions *o, const char *home, int restricted)
{
    memset(o, 0, sizeof *o);
    o->home = home;
    o->datadir = stack_theme_data_dir();
    o->restricted = restricted;
}

static gboolean prefer_dark(const StResult *r)
{
    double lab[3];
    st_color_to_oklab(&r->colors[ST_KEY_FRAME], lab);
    return lab[0] < 0.6;        /* OKLab lightness of the frame */
}

/* GTK's own light or dark, for what the theme's CSS doesn't style:
 * scrollbars, switches, popovers, the file chooser. Done for a program that
 * uses the theme's style provider. Plain Adwaita, as a desktop setting like
 * Adwaita-dark would otherwise keep everything dark. */
static void apply_gtk_settings(StackTheme *t)
{
    GtkSettings *s = gtk_settings_get_default();
    if (!s || !t->res)
        return;
    /* only on a real change: each set makes GTK restyle every window */
    char *name = NULL;
    gboolean dark = FALSE, want = prefer_dark(t->res);
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    g_object_get(s, "gtk-theme-name", &name, "gtk-application-prefer-dark-theme", &dark, NULL);
    if (g_strcmp0(name, "Adwaita") != 0)
        g_object_set(s, "gtk-theme-name", "Adwaita", NULL);
    if (dark != want)
        g_object_set(s, "gtk-application-prefer-dark-theme", want, NULL);
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_free(name);
}

static void set_result(StackTheme *t, StResult *r)
{
    st_result_free(t->res);
    t->res = r;
    for (int k = 0; k < ST_N_KEYS; k++) {
        const StVal *v = &r->colors[k];
        t->colors[k] = (StackThemeColor){ (float)v->r, (float)v->g, (float)v->b, (float)v->a };
    }
    if (t->provider) {
        char *css = stack_theme_css(t);
        gtk_css_provider_load_from_string(t->provider, css);
        g_free(css);
        apply_gtk_settings(t);
    }
}

static char *default_path(const char *home)
{
    return g_build_filename(home, ".stack", "themes", "default.stack-theme", NULL);
}

/* The default theme, or the built-in one when there is none. A syntax
 * error loads the built-in colours and keeps the error. */
static StResult *load_default(const char *home)
{
    StOptions o;
    fill_options(&o, home, 0);
    char *path = default_path(home);
    StResult *r = access(path, F_OK) == 0 ? st_load_file(path, &o) : st_load_builtin(&o);
    g_free(path);
    return r;
}

/* ------------------------------------------------------------ watching */

static void watch(StackTheme *t);

static gboolean on_reload(gpointer data)
{
    StackTheme *t = data;
    t->reload_id = 0;
    StResult *r = load_default(t->home);
    /* a syntax error keeps the last good theme */
    if (r->error && t->res && !t->res->error) {
        g_warning("stack-theme: %s", r->error);
        st_result_free(r);
        watch(t);
        return G_SOURCE_REMOVE;
    }
    int same = t->res && st_result_same(t->res, r);
    set_result(t, r);
    watch(t);
    if (!same)
        t->cb(t, t->user);
    return G_SOURCE_REMOVE;
}

static void on_changed(GFileMonitor *m, GFile *file, GFile *other, GFileMonitorEvent ev, gpointer data)
{
    (void)m; (void)file; (void)other; (void)ev;
    StackTheme *t = data;
    if (t->reload_id)
        g_source_remove(t->reload_id);
    t->reload_id = g_timeout_add(150, on_reload, t);
}

static void watch_dir(StackTheme *t, GHashTable *seen, const char *dir)
{
    /* a directory that doesn't exist yet: watch the nearest one that does */
    char *d = g_strdup(dir);
    while (!g_file_test(d, G_FILE_TEST_IS_DIR) && strcmp(d, "/") != 0) {
        char *up = g_path_get_dirname(d);
        g_free(d);
        d = up;
    }
    if (g_hash_table_contains(seen, d)) {
        g_free(d);
        return;
    }
    g_hash_table_add(seen, d);
    GFile *f = g_file_new_for_path(d);
    GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    g_object_unref(f);
    if (!m)
        return;
    g_signal_connect(m, "changed", G_CALLBACK(on_changed), t);
    g_ptr_array_add(t->monitors, m);
}

/* Watch the user's theme folder, the folder of the file the link points to
 * and the folder of every theme it extends. */
static void watch(StackTheme *t)
{
    g_ptr_array_set_size(t->monitors, 0);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    char *dir = g_build_filename(t->home, ".stack", "themes", NULL);
    watch_dir(t, seen, dir);
    g_free(dir);
    for (char **p = t->res ? t->res->chain : NULL; p && *p; p++) {
        if (**p != '/')
            continue;
        char *d = g_path_get_dirname(*p);
        watch_dir(t, seen, d);
        g_free(d);
    }
    g_hash_table_destroy(seen);
}

static void unref_monitor(gpointer p)
{
    g_file_monitor_cancel(p);
    g_object_unref(p);
}

static StackTheme *theme_new(void)
{
    StackTheme *t = g_new0(StackTheme, 1);
    t->monitors = g_ptr_array_new_with_free_func(unref_monitor);
    return t;
}

/* ------------------------------------------------------------ public API */

StackTheme *stack_theme_open(StackThemeChanged cb, void *user)
{
    g_return_val_if_fail(cb != NULL, NULL);
    StackTheme *t = theme_new();
    t->cb = cb;
    t->user = user;
    t->home = g_strdup(g_get_home_dir());
    StResult *r = load_default(t->home);
    if (r->error)
        g_warning("stack-theme: %s", r->error);
    set_result(t, r);
    watch(t);
    return t;
}

StackTheme *stack_theme_load(const char *path)
{
    g_return_val_if_fail(path != NULL, NULL);
    if (access(path, R_OK) != 0)
        return NULL;
    StOptions o;
    fill_options(&o, g_get_home_dir(), 0);
    StackTheme *t = theme_new();
    set_result(t, st_load_file(path, &o));
    return t;
}

StackTheme *stack_theme_load_for_user(const char *user)
{
    g_return_val_if_fail(user != NULL, NULL);
    struct passwd *pw = getpwnam(user);
    if (!pw || !pw->pw_dir)
        return NULL;
    char *home = g_strdup(pw->pw_dir);
    char *path = default_path(home);
    StackTheme *t = NULL;
    if (access(path, R_OK) == 0) {
        StOptions o;
        fill_options(&o, home, 1);
        StResult *r = st_load_file(path, &o);
        if (r->error) {
            st_result_free(r);
        } else {
            t = theme_new();
            t->home = home;
            home = NULL;
            set_result(t, r);
        }
    }
    g_free(path);
    g_free(home);
    return t;
}

void stack_theme_close(StackTheme *t)
{
    if (!t)
        return;
    if (t->reload_id)
        g_source_remove(t->reload_id);
    g_ptr_array_unref(t->monitors);
    g_clear_object(&t->provider);
    st_result_free(t->res);
    g_free(t->home);
    g_free(t);
}

unsigned stack_theme_n_keys(void)
{
    return ST_N_KEYS;
}

const char *stack_theme_key_name(StackThemeKey k)
{
    return (unsigned)k < ST_N_KEYS ? st_key_names[k] : NULL;
}

gboolean stack_theme_key_is_primary(StackThemeKey k)
{
    return (unsigned)k < ST_N_KEYS && st_key_primary[k];
}

const StackThemeColor *stack_theme_colors(StackTheme *t)
{
    return t->colors;
}

const char *stack_theme_name(StackTheme *t)
{
    return t->res->name;
}

const char *stack_theme_path(StackTheme *t)
{
    return t->res->path;
}

const char *stack_theme_bg_image(StackTheme *t)
{
    return t->res->image;
}

StackThemeBgMode stack_theme_bg_mode(StackTheme *t)
{
    return (StackThemeBgMode)t->res->mode;
}

StackThemeColor stack_theme_bg_color(StackTheme *t)
{
    const StVal *v = &t->res->bg;
    return (StackThemeColor){ (float)v->r, (float)v->g, (float)v->b, (float)v->a };
}

const char *stack_theme_error(StackTheme *t)
{
    return t->res->error;
}

const char *const *stack_theme_warnings(StackTheme *t)
{
    static const char *const none[] = { NULL };
    return t->res->warnings.items ? (const char *const *)t->res->warnings.items : none;
}

char *stack_theme_css(StackTheme *t)
{
    GString *s = g_string_new(":root {\n");
    for (int k = 0; k < ST_N_KEYS; k++) {
        char buf[48];
        st_color_format(&t->res->colors[k], buf, sizeof buf);
        g_string_append_printf(s, "  --st-%s: %s;\n", st_key_names[k], buf);
    }
    for (int k = 0; k < ST_N_FONTS; k++) {
        const char *v = st_font_defaults[k];
        if (!*v)
            continue;
        if (st_font_is_size[k])
            g_string_append_printf(s, "  --st-%s: %spt;\n", st_font_names[k], v);
        else
            g_string_append_printf(s, "  --st-%s: %s;\n", st_font_names[k], v);
    }
    g_string_append(s, "}\n");
    return g_string_free(s, FALSE);
}

GtkStyleProvider *stack_theme_css_provider(StackTheme *t)
{
    if (!t->provider) {
        t->provider = gtk_css_provider_new();
        char *css = stack_theme_css(t);
        gtk_css_provider_load_from_string(t->provider, css);
        g_free(css);
    }
    apply_gtk_settings(t);      /* also when a program switches back to this theme */
    return GTK_STYLE_PROVIDER(t->provider);
}

gboolean stack_theme_prefer_dark(StackTheme *t)
{
    return prefer_dark(t->res);
}

unsigned stack_theme_n_fonts(void)
{
    return ST_N_FONTS;
}

const char *stack_theme_font_name(StackThemeFont k)
{
    return (unsigned)k < ST_N_FONTS ? st_font_names[k] : NULL;
}

const char *stack_theme_font_family(StackTheme *t, StackThemeFont k)
{
    (void)t;
    if ((unsigned)k >= ST_N_FONTS || st_font_is_size[k])
        return NULL;
    return st_font_defaults[k];
}

double stack_theme_font_size(StackTheme *t, StackThemeFont k)
{
    (void)t;
    if ((unsigned)k >= ST_N_FONTS || !st_font_is_size[k])
        return 0;
    return g_ascii_strtod(st_font_defaults[k], NULL);
}
