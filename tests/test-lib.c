/* Tests of the public API: loading, CSS, fonts, a reload when the default
 * theme changes on disk, and the theme dialog's preview. Runs in a scratch
 * HOME and runtime folder. */
#include <stack-theme.h>

#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); } } while (0)

static int changed;
static GMainLoop *loop;

static void on_changed(StackTheme *t, void *user)
{
    (void)t; (void)user;
    changed++;
    g_main_loop_quit(loop);
}

static gboolean on_timeout(gpointer d)
{
    *(guint *)d = 0;
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static void wait_change(void)
{
    static guint id;
    id = g_timeout_add(3000, on_timeout, &id);
    g_main_loop_run(loop);
    if (id)
        g_source_remove(id);
}

/* The preview's first line, as the dialog writes it: the pid and start
 * time of the process showing the dialog. */
static char *preview_header(long pid)
{
    char *path = g_strdup_printf("/proc/%ld/stat", pid), *stat = NULL;
    unsigned long long start = 0;
    if (g_file_get_contents(path, &stat, NULL, NULL))
        sscanf(strrchr(stat, ')') + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u"
               " %*u %*u %*d %*d %*d %*d %*d %*d %llu", &start);
    g_free(path);
    g_free(stat);
    return g_strdup_printf("// stack-theme preview %ld %llu\n", pid, start);
}

static int byte(float x)
{
    return (int)(x * 255 + 0.5f);
}

int main(void)
{
    char *home = g_dir_make_tmp("stack-theme-lib-XXXXXX", NULL);
    g_setenv("HOME", home, TRUE);
    g_setenv("STACK_THEME_DATADIR", "themes", TRUE);
    char *run = g_build_filename(home, "run", NULL);
    g_mkdir(run, 0700);
    g_setenv("XDG_RUNTIME_DIR", run, TRUE);
    loop = g_main_loop_new(NULL, FALSE);

    /* no theme yet: the built-in one */
    StackTheme *t = stack_theme_open(on_changed, NULL);
    CHECK(t && stack_theme_path(t) == NULL, "built-in");
    CHECK(strcmp(stack_theme_name(t), "Stack Dark") == 0, "name");
    CHECK(stack_theme_n_keys() == STACK_THEME_N_KEYS, "n_keys");
    CHECK(strcmp(stack_theme_key_name(STACK_THEME_ACCENT_HOVER), "accent-hover") == 0, "key name");
    CHECK(stack_theme_key_is_primary(STACK_THEME_ACCENT) && !stack_theme_key_is_primary(STACK_THEME_DROP), "primary");
    CHECK(byte(stack_theme_colors(t)[STACK_THEME_FRAME].r) == 0x35, "frame");
    CHECK(stack_theme_prefer_dark(t), "prefer dark");
    char *css = stack_theme_css(t);
    CHECK(strstr(css, "--st-frame: #353535;") && strstr(css, "--st-size-body: 9.5pt;") &&
          strstr(css, "--st-font-ui: Sans;") && !strstr(css, "--st-font-term"), "css:\n%s", css);
    g_free(css);
    CHECK(strcmp(stack_theme_font_family(NULL, STACK_THEME_FONT_UI), "Sans") == 0, "font-ui");
    CHECK(stack_theme_font_size(t, STACK_THEME_SIZE_BODY) == 9.5, "size-body");
    CHECK(stack_theme_font_family(t, STACK_THEME_SIZE_BODY) == NULL, "family of a size");

    /* the theme folder appears, with a theme and the link: a reload */
    char *dir = g_build_filename(home, ".stack", "themes", NULL);
    g_mkdir_with_parents(dir, 0700);
    char *mine = g_build_filename(dir, "mine.stack-theme", NULL);
    char *link = g_build_filename(dir, "default.stack-theme", NULL);
    g_file_set_contents(mine, "name \"Mine\"; primary { accent = #ff0000; }", -1, NULL);
    CHECK(symlink("mine.stack-theme", link) == 0, "symlink");
    wait_change();
    CHECK(changed == 1, "callback after the link appeared (%d)", changed);
    CHECK(strcmp(stack_theme_name(t), "Mine") == 0, "name %s", stack_theme_name(t));
    CHECK(byte(stack_theme_colors(t)[STACK_THEME_ACCENT].r) == 255, "accent");

    /* an editor saving by rename */
    g_file_set_contents(mine, "name \"Mine\"; primary { accent = #00ff00; }", -1, NULL);
    wait_change();
    CHECK(changed == 2, "callback after the file changed (%d)", changed);
    CHECK(byte(stack_theme_colors(t)[STACK_THEME_ACCENT].g) == 255, "accent green");

    /* a syntax error keeps the last good theme, without a callback */
    g_file_set_contents(mine, "primary {", -1, NULL);
    wait_change();
    CHECK(changed == 2, "no callback on a syntax error");
    CHECK(byte(stack_theme_colors(t)[STACK_THEME_ACCENT].g) == 255, "kept the last good theme");

    /* the link moved to a predefined theme */
    char *pre = g_canonicalize_filename("themes/stack-light.stack-theme", NULL);
    char *tmp = g_strconcat(link, ".tmp", NULL);
    CHECK(symlink(pre, tmp) == 0 && rename(tmp, link) == 0, "relink");
    wait_change();
    CHECK(changed == 3, "callback after relinking (%d)", changed);
    CHECK(strcmp(stack_theme_name(t), "Stack Light") == 0, "light");
    CHECK(!stack_theme_prefer_dark(t), "prefer light");

    /* a change that doesn't change any colour: no callback */
    g_file_set_contents(mine, "name \"Other\"; primary { accent = #0000ff; }", -1, NULL);
    wait_change();
    CHECK(changed == 3, "no callback for a theme that isn't the default");

    /* a preview from a dialog in this process (as in StackTask, whose
     * process isn't named after the dialog): shown while it is there */
    char *pdir = g_build_filename(run, "stack-theme", NULL);
    char *preview = g_build_filename(pdir, "preview.stack-theme", NULL);
    g_mkdir_with_parents(pdir, 0700);
    char *head = preview_header((long)getpid());
    char *text = g_strconcat(head, "name \"Preview\"; primary { accent = #00ff00; }", NULL);
    g_file_set_contents(preview, text, -1, NULL);
    wait_change();
    CHECK(changed == 4, "callback for a preview (%d)", changed);
    CHECK(strcmp(stack_theme_name(t), "Preview") == 0, "shows the preview");

    /* the dialog closed: back to the theme in use */
    g_unlink(preview);
    wait_change();
    CHECK(changed == 5, "callback when the preview went (%d)", changed);
    CHECK(strcmp(stack_theme_name(t), "Stack Light") == 0, "back to the theme in use");

    /* left behind by a process that is gone, or whose pid was reused:
     * ignored */
    g_free(text);
    text = g_strconcat("// stack-theme preview 999999999 12345\n",
                       "name \"Stale\"; primary { accent = #ff00ff; }", NULL);
    g_file_set_contents(preview, text, -1, NULL);
    g_free(text);
    text = g_strdup_printf("// stack-theme preview %ld 1\nname \"Reused\";", (long)getpid());
    wait_change();
    g_file_set_contents(preview, text, -1, NULL);
    wait_change();
    CHECK(changed == 5, "no callback for a stale preview (%d)", changed);
    CHECK(strcmp(stack_theme_name(t), "Stack Light") == 0, "stale preview ignored");
    g_unlink(preview);
    g_free(text);
    g_free(head);
    g_free(preview);
    g_free(pdir);
    stack_theme_close(t);

    /* the session helper's theme never follows a preview */
    g_setenv("STACK_THEME_NO_PREVIEW", "1", TRUE);
    head = preview_header((long)getpid());
    text = g_strconcat(head, "name \"Preview\";", NULL);
    preview = g_build_filename(run, "stack-theme", "preview.stack-theme", NULL);
    g_file_set_contents(preview, text, -1, NULL);
    t = stack_theme_open(on_changed, NULL);
    CHECK(strcmp(stack_theme_name(t), "Stack Light") == 0, "no preview with STACK_THEME_NO_PREVIEW");
    stack_theme_close(t);
    g_unsetenv("STACK_THEME_NO_PREVIEW");
    g_unlink(preview);
    g_free(preview);
    g_free(text);
    g_free(head);
    g_free(run);

    /* loading */
    StackTheme *l = stack_theme_load("examples/from-the-future.stack-theme");
    int n = 0;
    for (const char *const *w = stack_theme_warnings(l); *w; w++)
        n++;
    CHECK(n == 7, "%d warnings", n);
    stack_theme_close(l);
    CHECK(stack_theme_load("/nonexistent") == NULL, "missing file");
    CHECK(stack_theme_load_for_user("no-such-user-here") == NULL, "no such user");

    char *cmd = g_strdup_printf("rm -rf '%s'", home);
    CHECK(system(cmd) == 0, "cleanup");
    printf("test-lib: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
