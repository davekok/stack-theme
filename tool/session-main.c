/* stack-theme-session: keeps the desktop in step with the theme (PLAN.md §7,
 * "swaybg and labwc"). Started from labwc's autostart in place of swaybg.
 * On start and on every theme change it:
 *   1. starts swaybg with the theme's background, then stops the previous
 *      one, so the desktop never shows bare;
 *   2. writes labwc's window theme to ~/.local/share/themes/Stack, linking
 *      the system theme's button images, and asks labwc to reload it when
 *      the colours changed;
 *   3. sets the desktop's light or dark preference (GSettings
 *      org.gnome.desktop.interface color-scheme) to match the theme, so
 *      other GTK and libadwaita apps follow it too;
 *   4. gives new files in ~/.stack/themes and ~/.stack/backgrounds the login
 *      screen's access again, when the user switched that on.
 * It needs GLib only: no display, no GTK widgets. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <glib.h>
#include <glib-unix.h>
#include <gio/gio.h>

#include "stack-theme.h"

#define SYSTEM_THEME "/usr/share/themes/Stack/openbox-3"

static StackTheme *theme;
static GPid swaybg_pid;
static GMainLoop *loop;

/* ------------------------------------------------------------ colours */

static void hex(StackThemeColor c, char out[16])
{
    int r = (int)(c.r * 255 + .5), g = (int)(c.g * 255 + .5), b = (int)(c.b * 255 + .5);
    snprintf(out, 16, "#%02x%02x%02x", CLAMP(r, 0, 255), CLAMP(g, 0, 255), CLAMP(b, 0, 255));
}

static const char *key(StackThemeKey k)
{
    static char buf[8][16];
    static int n;
    char *out = buf[n++ & 7];
    hex(stack_theme_colors(theme)[k], out);
    return out;
}

/* ------------------------------------------------------------ swaybg */

static void on_swaybg_exit(GPid pid, int status, gpointer data)
{
    (void)status; (void)data;
    if (pid == swaybg_pid)
        swaybg_pid = 0;
    g_spawn_close_pid(pid);
}

static void start_swaybg(void)
{
    static const char *modes[] = { "fill", "fit", "center", "tile", "stretch" };
    char color[16];
    hex(stack_theme_bg_color(theme), color);
    const char *image = stack_theme_bg_image(theme);
    StackThemeBgMode mode = stack_theme_bg_mode(theme);
    GPtrArray *argv = g_ptr_array_new();
    g_ptr_array_add(argv, "swaybg");
    g_ptr_array_add(argv, "-c");
    g_ptr_array_add(argv, color);
    if (image && mode != STACK_THEME_BG_SOLID && access(image, R_OK) == 0) {
        g_ptr_array_add(argv, "-i");
        g_ptr_array_add(argv, (char *)image);
        g_ptr_array_add(argv, "-m");
        g_ptr_array_add(argv, (char *)modes[mode < 5 ? mode : 0]);
    }
    g_ptr_array_add(argv, NULL);

    GPid pid;
    GError *err = NULL;
    if (!g_spawn_async(NULL, (char **)argv->pdata, NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, &err)) {
        g_warning("can't start swaybg: %s", err->message);
        g_error_free(err);
        g_ptr_array_free(argv, TRUE);
        return;
    }
    g_ptr_array_free(argv, TRUE);
    g_child_watch_add(pid, on_swaybg_exit, NULL);
    GPid old = swaybg_pid;
    swaybg_pid = pid;
    if (old) {
        /* the new one draws over the old one first: no bare desktop between */
        g_usleep(300 * 1000);
        kill(old, SIGTERM);
    }
}

/* ------------------------------------------------------------ labwc */

static char *themerc_text(void)
{
    GString *s = g_string_new("");
    g_string_append_printf(s,
        "# Written by stack-theme session from the theme \"%s\"; rewritten on every\n"
        "# theme change. The button images link to " SYSTEM_THEME ".\n\n",
        stack_theme_name(theme));
    g_string_append(s,
        "border.width: 4\n"
        "padding.width: 0\n"
        "padding.height: 0\n\n");
    g_string_append_printf(s,
        "window.active.border.color: %s\n"
        "window.inactive.border.color: %s\n"
        "window.active.title.bg.color: %s\n"
        "window.inactive.title.bg.color: %s\n"
        "window.active.label.text.color: %s\n"
        "window.inactive.label.text.color: %s\n"
        "window.label.text.justify: center\n\n",
        key(STACK_THEME_FRAME), key(STACK_THEME_FRAME), key(STACK_THEME_FRAME),
        key(STACK_THEME_FRAME), key(STACK_THEME_TEXT), key(STACK_THEME_TEXT_BACKDROP));
    g_string_append_printf(s,
        "window.titlebar.padding.width: 0\n"
        "window.titlebar.padding.height: 0\n"
        "window.button.width: 22\n"
        "window.button.height: 29\n"
        "window.button.spacing: 0\n"
        "window.active.button.unpressed.image.color: %s\n"
        "window.inactive.button.unpressed.image.color: %s\n\n",
        key(STACK_THEME_TEXT), key(STACK_THEME_TEXT_BACKDROP));
    g_string_append(s,
        "# Shadows: 30% black on the active window, 20% on others\n"
        "window.active.shadow.color: #0000004d\n"
        "window.inactive.shadow.color: #00000033\n\n");
    g_string_append_printf(s,
        "menu.items.bg.color: %s\n"
        "menu.items.text.color: %s\n"
        "menu.items.active.bg.color: %s\n"
        "menu.items.active.text.color: %s\n"
        "menu.border.color: %s\n"
        "menu.separator.color: %s\n"
        "menu.title.bg.color: %s\n"
        "menu.title.text.color: %s\n\n",
        key(STACK_THEME_FRAME), key(STACK_THEME_TEXT), key(STACK_THEME_SELECTION),
        key(STACK_THEME_ACCENT_TEXT), key(STACK_THEME_MENU_BORDER), key(STACK_THEME_MENU_BORDER),
        key(STACK_THEME_POPOVER), key(STACK_THEME_TEXT));
    g_string_append_printf(s,
        "osd.bg.color: %s\n"
        "osd.border.color: %s\n"
        "osd.label.text.color: %s\n",
        key(STACK_THEME_FRAME), key(STACK_THEME_MENU_BORDER), key(STACK_THEME_TEXT));
    return g_string_free(s, FALSE);
}

/* The system theme's images, linked once; ours has only the colours. */
static void link_images(const char *dir)
{
    GDir *d = g_dir_open(SYSTEM_THEME, 0, NULL);
    if (!d)
        return;
    const char *name;
    while ((name = g_dir_read_name(d))) {
        if (!g_str_has_suffix(name, ".png") && !g_str_has_suffix(name, ".svg") &&
            !g_str_has_suffix(name, ".xbm"))
            continue;
        char *target = g_build_filename(SYSTEM_THEME, name, NULL);
        char *link = g_build_filename(dir, name, NULL);
        struct stat st;
        if (lstat(link, &st) != 0 && symlink(target, link) != 0)
            g_warning("can't link %s: %s", link, g_strerror(errno));
        g_free(target);
        g_free(link);
    }
    g_dir_close(d);
}

static void write_labwc_theme(void)
{
    char *dir = g_build_filename(g_get_user_data_dir(), "themes", "Stack", "openbox-3", NULL);
    char *path = g_build_filename(dir, "themerc", NULL);
    char *text = themerc_text(), *old = NULL;
    gboolean same = g_file_get_contents(path, &old, NULL, NULL) && strcmp(old, text) == 0;
    if (!same) {
        GError *err = NULL;
        if (g_mkdir_with_parents(dir, 0755) != 0)
            g_warning("can't make %s: %s", dir, g_strerror(errno));
        else if (!g_file_set_contents(path, text, -1, &err)) {
            g_warning("can't write %s: %s", path, err->message);
            g_error_free(err);
        } else {
            link_images(dir);
            /* labwc reads the theme again; only inside a labwc session */
            if (g_getenv("LABWC_PID")) {
                char *argv[] = { "labwc", "--reconfigure", NULL };
                g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                              G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
            }
        }
    }
    g_free(old);
    g_free(text);
    g_free(path);
    g_free(dir);
}

/* ------------------------------------------------------------ GTK apps */

/* Apps that don't use the theme (libadwaita and other GTK apps) pick light
 * or dark from color-scheme, through the settings portal or GSettings. Only
 * written when it differs: each write makes those apps restyle. Without the
 * schema (gsettings-desktop-schemas) there is nothing to set. */
static void set_color_scheme(void)
{
    static const char *schema_id = "org.gnome.desktop.interface";
    GSettingsSchemaSource *src = g_settings_schema_source_get_default();
    GSettingsSchema *schema = src ? g_settings_schema_source_lookup(src, schema_id, TRUE) : NULL;
    if (!schema)
        return;
    gboolean has_key = g_settings_schema_has_key(schema, "color-scheme");
    g_settings_schema_unref(schema);
    if (!has_key)
        return;
    const char *want = stack_theme_prefer_dark(theme) ? "prefer-dark" : "prefer-light";
    GSettings *gs = g_settings_new(schema_id);
    char *cur = g_settings_get_string(gs, "color-scheme");
    if (g_strcmp0(cur, want) != 0) {
        g_settings_set_string(gs, "color-scheme", want);
        g_settings_sync();
    }
    g_free(cur);
    g_object_unref(gs);
}

/* ------------------------------------------------------------ login screen */

/* Files copied in with cp -p, or by tools that set their own mode, may lack
 * the inherited entry: switching on again fills in what is missing. */
static void refresh_greeter_access(void)
{
    if (stack_theme_greeter_access() != STACK_THEME_ACCESS_PARTIAL)
        return;
    GError *err = NULL;
    if (!stack_theme_set_greeter_access(TRUE, &err)) {
        g_warning("login screen access: %s", err->message);
        g_error_free(err);
    }
}

/* ------------------------------------------------------------ main */

static void apply(void)
{
    start_swaybg();
    write_labwc_theme();
    set_color_scheme();
    refresh_greeter_access();
}

static void on_changed(StackTheme *t, void *user)
{
    (void)t; (void)user;
    apply();
}

static gboolean on_signal(gpointer data)
{
    (void)data;
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) {
        fprintf(stderr, "usage: stack-theme session\n");
        return 2;
    }
    /* the wallpaper and borders are the theme in use, not the dialog's
     * preview: the dialog shows its own of the wallpaper */
    g_setenv("STACK_THEME_NO_PREVIEW", "1", TRUE);
    theme = stack_theme_open(on_changed, NULL);
    g_unsetenv("STACK_THEME_NO_PREVIEW");
    if (stack_theme_error(theme))
        g_warning("%s", stack_theme_error(theme));
    apply();
    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGTERM, on_signal, NULL);
    g_unix_signal_add(SIGINT, on_signal, NULL);
    g_main_loop_run(loop);
    if (swaybg_pid)             /* the session ends: so does the wallpaper */
        kill(swaybg_pid, SIGTERM);
    stack_theme_close(theme);
    return 0;
}
