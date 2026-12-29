/* stack-theme: check, show and select Stack themes from the command line.
 * Built on the core only (no GTK), so it also runs at build time to make
 * client/stack-theme-defaults.h. */
#include "../lib/core/core.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DATADIR
#define DATADIR "/usr/share/stack-theme"
#endif
#ifndef VERSION
#define VERSION "0"
#endif

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : NULL;
}

static const char *datadir(void)
{
    const char *d = getenv("STACK_THEME_DATADIR");
    return d && *d ? d : DATADIR;
}

static StOptions options(void)
{
    StOptions o = { .home = home(), .datadir = datadir() };
    return o;
}

static char *user_dir(void)
{
    return home() ? st_printf("%s/.stack/themes", home()) : NULL;
}

static char *default_link(void)
{
    return home() ? st_printf("%s/.stack/themes/default.stack-theme", home()) : NULL;
}

static void print_diag(const StResult *r)
{
    if (r->error)
        fprintf(stderr, "error: %s\n", r->error);
    for (int i = 0; i < r->warnings.n; i++)
        fprintf(stderr, "warning: %s\n", r->warnings.items[i]);
}

/* FILE, or the user's default theme, or the built-in one */
static StResult *load_arg(const char *path, const StOptions *o)
{
    if (path)
        return st_load_file(path, o);
    char *def = default_link();
    StResult *r = def && access(def, F_OK) == 0 ? st_load_file(def, o) : st_load_builtin(o);
    free(def);
    return r;
}

static int cmd_check(int argc, char **argv)
{
    if (argc < 1) {
        fprintf(stderr, "usage: stack-theme check FILE...\n");
        return 2;
    }
    StOptions o = options();
    o.check_unused = 1;
    int bad = 0;
    for (int i = 0; i < argc; i++) {
        if (access(argv[i], R_OK) != 0) {
            fprintf(stderr, "error: %s: %s\n", argv[i], strerror(errno));
            bad = 1;
            continue;
        }
        StResult *r = st_load_file(argv[i], &o);
        print_diag(r);
        if (r->error)
            bad = 1;
        else if (argc > 1 || r->warnings.n == 0)
            printf("%s: %s\n", argv[i], r->warnings.n ? "loads, with warnings" : "ok");
        st_result_free(r);
    }
    return bad;
}

static int cmd_dump(int argc, char **argv)
{
    StOptions o = options();
    StResult *r = load_arg(argc > 0 ? argv[0] : NULL, &o);
    print_diag(r);
    printf("// %s%s%s\n", r->name, r->path ? ": " : " (built-in)", r->path ? r->path : "");
    char buf[48];
    for (int k = 0; k < ST_N_KEYS; k++) {
        st_color_format(&r->colors[k], buf, sizeof buf);
        printf("%-15s %s\n", st_key_names[k], buf);
    }
    st_color_format(&r->bg, buf, sizeof buf);
    printf("// background: %s %s %s\n", st_bg_mode_names[r->mode], buf,
           r->image ? r->image : "(no image)");
    int err = r->error != NULL;
    st_result_free(r);
    return err;
}

static void css_out(FILE *out, const StResult *r, const char *indent, const char *nl)
{
    char buf[48];
    for (int k = 0; k < ST_N_KEYS; k++) {
        st_color_format(&r->colors[k], buf, sizeof buf);
        fprintf(out, "%s--st-%s: %s;%s", indent, st_key_names[k], buf, nl);
    }
    for (int k = 0; k < ST_N_FONTS; k++) {
        if (!*st_font_defaults[k])
            continue;
        fprintf(out, "%s--st-%s: %s%s;%s", indent, st_font_names[k], st_font_defaults[k],
                st_font_is_size[k] ? "pt" : "", nl);
    }
}

static int cmd_css(int argc, char **argv)
{
    StOptions o = options();
    StResult *r = load_arg(argc > 0 ? argv[0] : NULL, &o);
    print_diag(r);
    printf(":root {\n");
    css_out(stdout, r, "  ", "\n");
    printf("}\n");
    st_result_free(r);
    return 0;
}

static int has_suffix(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a > b && strcmp(s + a - b, suf) == 0;
}

static void list_dir(const char *dir, const char *current, const char *kind)
{
    struct dirent **ents;
    int n = scandir(dir, &ents, NULL, alphasort);
    if (n < 0)
        return;
    StOptions o = options();
    for (int i = 0; i < n; i++) {
        const char *f = ents[i]->d_name;
        if (has_suffix(f, ".stack-theme") && strcmp(f, "default.stack-theme") != 0) {
            char *path = st_printf("%s/%s", dir, f);
            char *real = realpath(path, NULL);
            StResult *r = st_load_file(path, &o);
            int id_len = (int)(strlen(f) - strlen(".stack-theme"));
            printf("%c %-20.*s %-24s %s%s\n",
                   current && real && strcmp(real, current) == 0 ? '*' : ' ',
                   id_len, f, r->name, kind, r->error ? " (syntax error)" : "");
            st_result_free(r);
            free(real);
            free(path);
        }
        free(ents[i]);
    }
    free(ents);
}

static int cmd_list(void)
{
    char *link = default_link();
    char *current = link ? realpath(link, NULL) : NULL;
    if (!current) {
        /* no theme chosen: the built-in Stack Dark, installed as stack-dark */
        char *dark = st_printf("%s/stack-dark.stack-theme", datadir());
        current = realpath(dark, NULL);
        free(dark);
        if (!current)
            printf("* %-20s %-24s %s\n", "stack-dark", "Stack Dark", "built-in");
    }
    list_dir(datadir(), current, "predefined");
    char *dir = user_dir();
    if (dir)
        list_dir(dir, current, "yours");
    free(dir);
    free(current);
    free(link);
    return 0;
}

/* Point default.stack-theme at a theme, atomically */
static int cmd_set(int argc, char **argv)
{
    if (argc != 1) {
        fprintf(stderr, "usage: stack-theme set THEME   (a theme id from 'stack-theme list', or a file)\n");
        return 2;
    }
    if (!home()) {
        fprintf(stderr, "error: HOME is not set\n");
        return 1;
    }
    char *error;
    if (st_set_default(home(), datadir(), argv[0], &error) < 0) {
        fprintf(stderr, "error: %s\n", error);
        free(error);
        return 1;
    }
    StOptions o = options();
    StResult *r = load_arg(NULL, &o);
    printf("%s is now your theme\n", r->name);
    st_result_free(r);
    return 0;
}

/* The dialog and the session use the GTK library; this tool has none. Run
 * the small program that does: next to this one in a build, else in LIBEXEC. */
static int run_helper(const char *name)
{
    char self[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) {
        self[n] = '\0';
        char *slash = strrchr(self, '/');
        if (slash && strlen(name) < sizeof self - (size_t)(slash + 1 - self)) {
            strcpy(slash + 1, name);
            if (access(self, X_OK) == 0)
                execl(self, self, (char *)NULL);
        }
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", LIBEXEC, name);
    execl(path, name, (char *)NULL);
    fprintf(stderr, "error: can't run %s: %s\n", path, strerror(errno));
    return 1;
}

/* The built-in colours as a C header, for programs that use the library
 * through stack-theme-client.h: the key enums, and what they show when the
 * library isn't installed. */
static void upper(const char *name, char *out)
{
    for (; *name; name++)
        *out++ = *name == '-' ? '_' : (char)(*name >= 'a' && *name <= 'z' ? *name - 32 : *name);
    *out = 0;
}

static int cmd_defaults_h(void)
{
    StResult *r = st_load_builtin(NULL);
    if (r->warnings.n) {
        print_diag(r);
        return 1;
    }
    char id[64];
    printf("/* Generated by `stack-theme defaults-h` from themes/stack-dark.stack-theme\n"
           " * (stack-theme %s). Do not edit. */\n"
           "#ifndef STACK_THEME_DEFAULTS_H\n#define STACK_THEME_DEFAULTS_H\n\n", VERSION);
    printf("#ifndef STACK_THEME_H\n/* the same enums as <stack-theme.h> */\ntypedef enum {\n");
    for (int k = 0; k < ST_N_KEYS; k++) {
        upper(st_key_names[k], id);
        printf("    STACK_THEME_%s,\n", id);
    }
    printf("    STACK_THEME_N_KEYS\n} StackThemeKey;\n\ntypedef enum {\n");
    for (int k = 0; k < ST_N_FONTS; k++) {
        upper(st_font_names[k], id);
        printf("    STACK_THEME_%s,\n", id);
    }
    printf("    STACK_THEME_N_FONTS\n} StackThemeFont;\n#endif\n\n");

    printf("static const float stack_theme_default_colors[][4] = {\n");
    for (int k = 0; k < ST_N_KEYS; k++) {
        const StVal *v = &r->colors[k];
        printf("    { %.4ff, %.4ff, %.4ff, %.4ff },  /* %s */\n", v->r, v->g, v->b, v->a,
               st_key_names[k]);
    }
    printf("};\n\n/* family, or size in points */\nstatic const char *const stack_theme_default_fonts[] = {\n");
    for (int k = 0; k < ST_N_FONTS; k++)
        printf("    \"%s\",  /* %s */\n", st_font_defaults[k], st_font_names[k]);
    printf("};\n\nstatic const char stack_theme_default_font_is_size[] = {");
    for (int k = 0; k < ST_N_FONTS; k++)
        printf("%s%d", k ? ", " : " ", st_font_is_size[k]);
    printf(" };\n\nstatic const char stack_theme_default_css[] =\n    \":root {\"\n");
    css_out(stdout, r, "    \"", "\"\n");
    printf("    \"}\";\n\n#endif\n");
    st_result_free(r);
    return 0;
}

static void usage(FILE *out)
{
    fprintf(out,
            "usage: stack-theme COMMAND [ARGS]\n"
            "\n"
            "  check FILE...   check theme files; prints syntax errors and warnings\n"
            "  dump [FILE]     the colours of a theme (default: your current theme)\n"
            "  css [FILE]      the same as CSS custom properties\n"
            "  list            predefined themes and yours; * marks the current one\n"
            "  set THEME       make THEME (an id from list, or a file) your theme\n"
            "  dialog          show the theme dialog\n"
            "  session         keep swaybg and labwc in step with the theme (labwc autostart)\n"
            "  defaults-h      the built-in colours as a C header (for the build)\n"
            "  version\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    argc -= 2;
    argv += 2;
    if (strcmp(cmd, "check") == 0) return cmd_check(argc, argv);
    if (strcmp(cmd, "dump") == 0) return cmd_dump(argc, argv);
    if (strcmp(cmd, "css") == 0) return cmd_css(argc, argv);
    if (strcmp(cmd, "list") == 0) return cmd_list();
    if (strcmp(cmd, "set") == 0) return cmd_set(argc, argv);
    if (strcmp(cmd, "dialog") == 0) return run_helper("stack-theme-dialog");
    if (strcmp(cmd, "session") == 0) return run_helper("stack-theme-session");
    if (strcmp(cmd, "defaults-h") == 0) return cmd_defaults_h();
    if (strcmp(cmd, "version") == 0) { printf("stack-theme %s\n", VERSION); return 0; }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0) { usage(stdout); return 0; }
    fprintf(stderr, "stack-theme: unknown command '%s'\n", cmd);
    usage(stderr);
    return 2;
}
