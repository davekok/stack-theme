/* libstacktheme: the colour theme of the Stack desktop.
 *
 * A program opens the user's theme with stack_theme_open(), adds
 * stack_theme_css_provider() to its display and uses var(--st-<key>) in
 * its CSS. The library watches ~/.stack/themes/default.stack-theme and
 * everything it extends; on a change it reloads, updates the provider (GTK
 * then restyles every widget) and calls the program's callback, for
 * colours used outside CSS.
 *
 * Programs load this library with dlopen() through stack-theme-client.h,
 * so they keep working, with the built-in colours, when it isn't installed.
 */
#ifndef STACK_THEME_H
#define STACK_THEME_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define STACK_THEME_API __attribute__((visibility("default")))

typedef struct { float r, g, b, a; } StackThemeColor;

typedef enum {
#define KEY(id, name, kind, doc) STACK_THEME_##id,
#include <stack-theme/keys.def>
#undef KEY
    STACK_THEME_N_KEYS
} StackThemeKey;

typedef enum {
#define FONT(id, name, type, def, doc) STACK_THEME_##id,
#include <stack-theme/fonts.def>
#undef FONT
    STACK_THEME_N_FONTS
} StackThemeFont;

typedef enum {
    STACK_THEME_BG_FILL,
    STACK_THEME_BG_FIT,
    STACK_THEME_BG_CENTER,
    STACK_THEME_BG_TILE,
    STACK_THEME_BG_STRETCH,
    STACK_THEME_BG_SOLID,
} StackThemeBgMode;

typedef struct StackTheme StackTheme;
typedef void (*StackThemeChanged)(StackTheme *t, void *user);

/* The user's default theme, watched in the GLib main loop. cb is required;
 * it runs after the CSS provider has been reloaded, and only when the
 * colours or the background really changed. While the theme dialog is open
 * this is the theme selected in it, edits included; closing the dialog goes
 * back to the default theme. With STACK_THEME_NO_PREVIEW set it is always
 * the default theme. */
STACK_THEME_API StackTheme *stack_theme_open(StackThemeChanged cb, void *user);
/* Any theme file, not watched (dialog previews, `stack-theme check`). NULL
 * only when the file can't be read; a syntax error gives the built-in
 * colours and stack_theme_error(). */
STACK_THEME_API StackTheme *stack_theme_load(const char *path);
/* A user's default theme as the login screen may see it: not watched, ~ is
 * that user's home, images only from their ~/.stack/backgrounds or
 * /usr/share. NULL when there is none, or it can't be read or parsed. */
STACK_THEME_API StackTheme *stack_theme_load_for_user(const char *user);
STACK_THEME_API void        stack_theme_close(StackTheme *t);

/* Keys */
STACK_THEME_API unsigned               stack_theme_n_keys(void);
STACK_THEME_API const char            *stack_theme_key_name(StackThemeKey k);
STACK_THEME_API gboolean               stack_theme_key_is_primary(StackThemeKey k);
STACK_THEME_API const StackThemeColor *stack_theme_colors(StackTheme *t);  /* n_keys entries */

/* The theme */
STACK_THEME_API const char       *stack_theme_name(StackTheme *t);
STACK_THEME_API const char       *stack_theme_path(StackTheme *t);     /* NULL: built-in */
STACK_THEME_API const char       *stack_theme_bg_image(StackTheme *t); /* NULL: none */
STACK_THEME_API StackThemeBgMode  stack_theme_bg_mode(StackTheme *t);
STACK_THEME_API StackThemeColor   stack_theme_bg_color(StackTheme *t);
STACK_THEME_API const char       *stack_theme_error(StackTheme *t);    /* syntax error or NULL */
STACK_THEME_API const char *const *stack_theme_warnings(StackTheme *t); /* NULL-terminated */

/* CSS: ":root { --st-frame: #353535; …; --st-font-ui: Sans; --st-size-body: 9.5pt; }"
 * and a few rules giving GTK's own widgets the accent and selection colours. */
STACK_THEME_API char             *stack_theme_css(StackTheme *t);      /* g_free() it */
STACK_THEME_API GtkStyleProvider *stack_theme_css_provider(StackTheme *t);
STACK_THEME_API gboolean          stack_theme_prefer_dark(StackTheme *t);

/* Fonts and sizes: always the key's default for now; t may be NULL. */
STACK_THEME_API unsigned    stack_theme_n_fonts(void);
STACK_THEME_API const char *stack_theme_font_name(StackThemeFont k);
STACK_THEME_API const char *stack_theme_font_family(StackTheme *t, StackThemeFont k); /* NULL for a size */
STACK_THEME_API double      stack_theme_font_size(StackTheme *t, StackThemeFont k);   /* points; 0 for a family */

/* Paths */
STACK_THEME_API char *stack_theme_user_dir(void);       /* ~/.stack/themes; g_free() it */
STACK_THEME_API const char *stack_theme_data_dir(void); /* predefined themes */

/* ------------------------------------------------------------ login screen */

/* Whether the login screen (greetd's user) can read ~/.stack/themes and
 * ~/.stack/backgrounds, through ACLs. */
typedef enum {
    STACK_THEME_ACCESS_OFF,
    STACK_THEME_ACCESS_ON,
    STACK_THEME_ACCESS_PARTIAL,         /* some ACLs missing: switch on to repair */
    STACK_THEME_ACCESS_UNSUPPORTED,     /* the filesystem has no ACLs */
    STACK_THEME_ACCESS_NO_GREETER,      /* no _greetd user on this system */
} StackThemeAccess;

STACK_THEME_API StackThemeAccess stack_theme_greeter_access(void);
STACK_THEME_API gboolean         stack_theme_set_greeter_access(gboolean on, GError **error);

/* ------------------------------------------------------------ the dialog */

/* The theme dialog: one per process, brought to the front if already open.
 * parent may be NULL. */
STACK_THEME_API void stack_theme_dialog_present(GtkWindow *parent);

G_END_DECLS

#endif
