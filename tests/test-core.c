/* Tests of the core: parser, interpreter, evaluator, colours. Run from the
 * repository root (make check). */
#include "../lib/core/core.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); } } while (0)

static StResult *text(const char *t)
{
    return st_load_text(t, strlen(t), NULL, NULL);
}

static int has_warning(const StResult *r, const char *want)
{
    for (int i = 0; i < r->warnings.n; i++)
        if (strstr(r->warnings.items[i], want))
            return 1;
    return 0;
}

static void dump_warnings(const StResult *r)
{
    for (int i = 0; i < r->warnings.n; i++)
        fprintf(stderr, "    warning: %s\n", r->warnings.items[i]);
}

static const char *hex(const StVal *v)
{
    static char buf[4][48];
    static int i;
    i = (i + 1) % 4;
    st_color_format(v, buf[i], sizeof buf[i]);
    return buf[i];
}

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *b = calloc(1, ST_MAX_FILE + 1);
    size_t n = fread(b, 1, ST_MAX_FILE, f);
    b[n] = 0;
    fclose(f);
    return b;
}

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a > b && strcmp(s + a - b, suf) == 0;
}

/* ------------------------------------------------------------ examples */

static void test_examples(void)
{
    DIR *d = opendir("examples");
    CHECK(d, "can't open examples/ (run from the repository root)");
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!ends_with(e->d_name, ".stack-theme"))
            continue;
        char path[512];
        snprintf(path, sizeof path, "examples/%s", e->d_name);
        StResult *r = st_load_file(path, NULL);
        CHECK(!r->error, "%s: %s", path, r->error);
        st_result_free(r);
    }
    closedir(d);
}

/* The header of from-the-future lists every warning it must give. */
static void test_future_warnings(void)
{
    const char *path = "examples/from-the-future.stack-theme";
    char *src = slurp(path);
    StResult *r = st_load_file(path, NULL);
    int expected = 0;
    for (char *line = strtok(src, "\n"); line; line = strtok(NULL, "\n")) {
        int l, c, n = 0;
        if (sscanf(line, "//   :%d:%d %n", &l, &c, &n) != 2 || !n)
            continue;
        char want[256];
        snprintf(want, sizeof want, "from-the-future.stack-theme:%d:%d: %s", l, c, line + n);
        int found = 0;
        for (int i = 0; i < r->warnings.n; i++)
            found |= strcmp(r->warnings.items[i], want) == 0;
        CHECK(found, "missing warning: %s", want);
        expected++;
    }
    CHECK(r->warnings.n == expected, "%d warnings, the header lists %d", r->warnings.n, expected);
    if (r->warnings.n != expected)
        dump_warnings(r);
    st_result_free(r);
    free(src);
}

static void test_invalid(void)
{
    DIR *d = opendir("examples/invalid");
    CHECK(d, "can't open examples/invalid");
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!ends_with(e->d_name, ".stack-theme"))
            continue;
        char path[512];
        snprintf(path, sizeof path, "examples/invalid/%s", e->d_name);
        char *src = slurp(path);
        char *exp = strstr(src, "// Expected: ");
        CHECK(exp, "%s: no Expected line", path);
        if (exp) {
            exp += strlen("// Expected: ");
            *strchr(exp, '\n') = 0;
            StResult *r = st_load_file(path, NULL);
            CHECK(r->error && strcmp(r->error, exp) == 0, "%s:\n    got  %s\n    want %s", path,
                  r->error ? r->error : "(no error)", exp);
            st_result_free(r);
        }
        free(src);
    }
    closedir(d);
}

/* ------------------------------------------------------------ the built-in theme */

static void test_builtin(void)
{
    StResult *r = st_load_builtin(NULL);
    CHECK(!r->error && r->warnings.n == 0, "the built-in theme has %d warnings", r->warnings.n);
    dump_warnings(r);
    for (int k = 0; k < ST_N_KEYS; k++)
        CHECK(r->colors[k].type == ST_V_COLOR, "key %s has no colour", st_key_names[k]);
    CHECK(strcmp(hex(&r->colors[ST_KEY_FRAME]), "#353535") == 0, "frame %s", hex(&r->colors[ST_KEY_FRAME]));
    CHECK(strcmp(hex(&r->colors[ST_KEY_TERM_15]), "#eeeeec") == 0, "term-15");
    CHECK(strcmp(r->name, "Stack Dark") == 0, "name %s", r->name);
    st_result_free(r);
}

/* How far is Stack Dark from the colours it replaces? Phase 0 aims at
 * 0.02 for all of them; for now, report those above and fail above 0.06.
 * (A key that folds two different old colours can't be close to both.) */
static void test_audit(void)
{
    FILE *f = fopen("tests/audit.txt", "r");
    CHECK(f, "tests/audit.txt");
    if (!f)
        return;
    StResult *r = st_load_builtin(NULL);
    char line[256];
    double worst = 0;
    int over = 0, n = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#')
            continue;
        char *key = strtok(line, " \n");
        int k = key ? st_key_lookup(key) : -1;
        CHECK(!key || k >= 0, "audit: unknown key %s", key);
        if (k < 0)
            continue;
        for (char *h = strtok(NULL, " \n"); h; h = strtok(NULL, " \n")) {
            StVal want;
            st_color_parse_hash(h + 1, &want);
            double de = st_color_delta_e(&r->colors[k], &want);
            n++;
            if (de > worst)
                worst = de;
            if (de > 0.02) {
                over++;
                printf("  audit: %-14s %s, was %s (%.3f)\n", key, hex(&r->colors[k]), h, de);
            }
            CHECK(de <= 0.06, "audit: %s is %s, was %s (%.3f)", key, hex(&r->colors[k]), h, de);
        }
    }
    printf("  audit: %d colours, %d above 0.02, worst %.3f\n", n, over, worst);
    fclose(f);
    st_result_free(r);
}

/* ------------------------------------------------------------ syntax */

static void expect_error(const char *src, size_t len, const char *want)
{
    StResult *r = st_load_text(src, len, NULL, NULL);
    CHECK(r->error && strcmp(r->error, want) == 0, "%s:\n    got  %s\n    want %s", src,
          r->error ? r->error : "(no error)", want);
    st_result_free(r);
}

static void test_syntax(void)
{
    expect_error("x = (a;", 7, "<input>:1:7: expected ')' before ';' (the '(' at 1:5)");
    expect_error("a }", 3, "<input>:1:3: expected ';' before '}'");
    expect_error("}", 1, "<input>:1:1: '}' without '{'");
    expect_error("#abc;", 5, "<input>:1:1: expected a name, not '#abc'");
    expect_error("a b", 3, "<input>:1:4: expected ';' at the end of the file");
    expect_error("a [b) ;", 7, "<input>:1:5: expected ']' before ')' (the '[' at 1:3)");
    expect_error("/* x", 4, "<input>:1:1: comment is not closed");
    expect_error("a \"x\\q\";", 8, "<input>:1:5: unknown escape '\\q' in string");
    /* columns count characters, not bytes */
    expect_error("/* \xc3\xa9\xc3\xa9 */ a;\n  \xc3\xa9", 18, "<input>:2:3: unexpected character '\xc3\xa9'");
    expect_error("a\x01;", 3, "<input>:1:2: unexpected byte 0x01");
    expect_error("a;\0b;", 5, "<input>:1:3: unexpected NUL byte");

    char deep[200] = "a ";
    for (int i = 0; i < 40; i++)
        strcat(deep, "(");
    expect_error(deep, strlen(deep), "<input>:1:35: nested more than 32 deep");

    char *big = malloc(ST_MAX_FILE + 2);
    memset(big, ' ', ST_MAX_FILE + 1);
    big[ST_MAX_FILE + 1] = 0;
    expect_error(big, ST_MAX_FILE + 1, "<input>:1:1: the file is larger than 1024 KiB");
    free(big);

    /* accepted: BOM, empty file, stray semicolons, empty blocks and groups,
     * dimensions, signs, exponents, every delimiter */
    const char *ok[] = {
        "\xef\xbb\xbfname \"x\";", "", ";;;", "a {} b { c { } }", "a () [] f();",
        "a 9pt -1.5e3 +2% .5 1e5px;", "a ! # $ % & ' * + , - . / : < = > ? @ \\ ^ ` | ~;",
        "a \"\\\" \\\\ \\n \\t\";", "a // comment\n;", "a /* c ** */ ;",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        StResult *r = text(ok[i]);
        CHECK(!r->error, "'%s': %s", ok[i], r->error);
        st_result_free(r);
    }
}

/* ------------------------------------------------------------ meaning */

static void expect_warning(const char *src, const char *want)
{
    StResult *r = text(src);
    CHECK(!r->error, "%s: %s", src, r->error);
    CHECK(has_warning(r, want), "%s: no warning '%s'", src, want);
    if (!has_warning(r, want))
        dump_warnings(r);
    st_result_free(r);
}

static void test_meaning(void)
{
    StResult *base = st_load_builtin(NULL);

    expect_warning("derived { text-dim = acent; }", "1:22: unknown name 'acent', 'text-dim' inherited");
    expect_warning("derived { text-dim = 50%; }", "1:22: a number is not a colour, 'text-dim' inherited");
    expect_warning("derived { text-dim = mix(text, frame, 140%); }",
                   "1:39: mix: argument 3 is out of range, 'text-dim' inherited");
    expect_warning("derived { text-dim = mix(text, 3, 1); }",
                   "1:32: mix: argument 2 must be a colour, 'text-dim' inherited");
    expect_warning("derived { text-dim = mix(text, frame); }",
                   "1:22: mix takes 3 arguments, 'text-dim' inherited");
    expect_warning("derived { text-dim = #12345; }", "1:22: '#12345' is not a colour, 'text-dim' inherited");
    expect_warning("derived { helper = foo(1); }", "1:20: unknown function 'foo', 'helper' skipped");
    expect_warning("derived { text-dim = mix(text-body, frame, 10%); text-body = mix(text-dim, frame, 10%); }",
                   "cycle text-body -> text-dim -> text-body, 'text-dim' inherited");
    expect_warning("name \"A\"; name \"B\";", "1:11: 'name' set twice, the later one counts");
    expect_warning("name 5;", "1:1: 'name' needs one string, skipped");
    expect_warning("primary;", "1:1: 'primary' needs a block and nothing before it, skipped");
    expect_warning("background { mode sideways; }", "'mode' needs one of fill, fit, center, tile, stretch or solid");
    expect_warning("background { image \"/nonexistent.png\"; }", "background image '/nonexistent.png' not found, shown as solid");
    expect_warning("extends \"nope\";", "1:9: theme 'nope' not found, inheriting from Stack Dark");
    expect_warning("extends \"default\";", "1:9: can't extend 'default', inheriting from Stack Dark");
    expect_warning("extends \"../x\";", "can't extend '../x'");
    expect_warning("derived { x; }", "1:11: unknown statement 'x' in 'derived', skipped");
    expect_warning("derived { x = ; }", "1:11: 'x' has no value, skipped");

    /* late binding: an inherited formula uses this theme's primaries */
    StResult *r = text("primary { accent = #ff0000; }");
    CHECK(r->warnings.n == 0, "warnings");
    CHECK(strcmp(hex(&r->colors[ST_KEY_ACCENT]), "#ff0000") == 0, "accent");
    CHECK(strcmp(hex(&r->colors[ST_KEY_ACCENT_HOVER]), hex(&base->colors[ST_KEY_ACCENT_HOVER])) != 0,
          "accent-hover didn't follow the accent");
    CHECK(strcmp(hex(&r->colors[ST_KEY_FRAME]), "#353535") == 0, "frame inherited");
    st_result_free(r);

    /* number helpers; a later name wins */
    r = text("derived { step = 50%; text-dim = mix(#000000, #ffffff, step); }"
             "derived { text-dim = mix(#000000, #ffffff, 25%); }");
    CHECK(strcmp(hex(&r->colors[ST_KEY_TEXT_DIM]), "#404040") == 0, "text-dim %s", hex(&r->colors[ST_KEY_TEXT_DIM]));
    st_result_free(r);

    /* the background */
    r = text("background { mode solid; color mix(#000000, #ffffff, 50%); }");
    CHECK(r->mode == ST_BG_SOLID && !r->image, "solid");
    CHECK(strcmp(hex(&r->bg), "#808080") == 0, "bg %s", hex(&r->bg));
    st_result_free(r);
    r = text("primary { base = #102030; } background { mode solid; }");
    CHECK(strcmp(hex(&r->bg), hex(&base->colors[ST_KEY_SURFACE])) != 0, "bg follows base");
    st_result_free(r);

    /* unused helpers, only when asked */
    StOptions o = { .check_unused = 1 };
    const char *src = "derived { accnt = #2a9d8f; step = 5%; accent-hover = lighten(accent, step); }";
    r = st_load_text(src, strlen(src), NULL, &o);
    CHECK(has_warning(r, "'accnt' is not a key and isn't used"), "unused accnt");
    CHECK(!has_warning(r, "'step'"), "step is used");
    st_result_free(r);

    st_result_free(base);
}

/* ------------------------------------------------------------ colours */

static StVal ev(const char *expr)
{
    char src[256];
    snprintf(src, sizeof src, "derived { text-dim = %s; }", expr);
    StResult *r = text(src);
    CHECK(r->warnings.n == 0, "%s: warning %s", expr, r->warnings.n ? r->warnings.items[0] : "");
    StVal v = r->colors[ST_KEY_TEXT_DIM];
    st_result_free(r);
    return v;
}

static void expect_color(const char *expr, const char *want)
{
    StVal v = ev(expr);
    CHECK(strcmp(hex(&v), want) == 0, "%s = %s, want %s", expr, hex(&v), want);
}

static void test_colors(void)
{
    expect_color("#abc", "#aabbcc");
    expect_color("#abcd", "rgba(170,187,204,0.867)");
    expect_color("#AbCdEf", "#abcdef");
    expect_color("#11223380", "rgba(17,34,51,0.502)");
    expect_color("mix(#000000, #ffffff, 0.5)", "#808080");
    expect_color("mix(#ff0000, #0000ff, 0%)", "#ff0000");
    expect_color("rgb(255, 128, 0)", "#ff8000");
    expect_color("rgba(0, 0, 0, 55%)", "rgba(0,0,0,0.549)");
    expect_color("hsl(0, 100%, 50%)", "#ff0000");
    expect_color("hsl(120, 1, 0.25)", "#008000");
    expect_color("hsl(-120, 1, 0.5)", "#0000ff");
    expect_color("alpha(#ffffff, 6%)", "rgba(255,255,255,0.059)");
    expect_color("contrast(#000000, #ffffff, #000000)", "#ffffff");
    expect_color("contrast(#ffffff, #ffffff, #000000)", "#000000");
    expect_color("lighten(#000000, 100%)", "#ffffff");
    expect_color("darken(#ffffff, 100%)", "#000000");
    StVal g = ev("desaturate(#ff0000, 100%)");
    CHECK(strcmp(hex(&g), "#000000") != 0 && fabs(g.r - g.g) < 0.01 && fabs(g.g - g.b) < 0.01,
          "desaturate gives grey: %s", hex(&g));
    expect_color("rotate(#808080, 90)", "#808080");

    /* OKLab round trip */
    StVal c;
    st_color_parse_hash("2f6db0", &c);
    double lab[3];
    st_color_to_oklab(&c, lab);
    StVal back;
    st_color_from_oklab(lab, 1, &back);
    CHECK(st_color_delta_e(&c, &back) < 1e-6, "OKLab round trip");
    CHECK(strcmp(hex(&back), "#2f6db0") == 0, "round trip %s", hex(&back));
}

/* ------------------------------------------------------------ files */

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    fputs(text, f);
    fclose(f);
}

static void test_files(void)
{
    char tmpl[] = "/tmp/stack-theme-test-XXXXXX";
    char *home = mkdtemp(tmpl);
    CHECK(home, "mkdtemp");
    if (!home)
        return;
    char p[512], q[512];
    snprintf(p, sizeof p, "%s/.stack", home);
    mkdir(p, 0700);
    snprintf(p, sizeof p, "%s/.stack/themes", home);
    mkdir(p, 0700);
    snprintf(p, sizeof p, "%s/.stack/backgrounds", home);
    mkdir(p, 0700);
    StOptions o = { .home = home, .datadir = "themes" };

    /* a chain: mine -> stack-dark-green (predefined) -> built-in */
    snprintf(p, sizeof p, "%s/.stack/themes/mine.stack-theme", home);
    write_file(p, "extends \"stack-dark-green\"; primary { frame = #202020; }");
    StResult *r = st_load_file(p, &o);
    CHECK(r->warnings.n == 0 && !r->error, "chain warnings");
    dump_warnings(r);
    CHECK(strcmp(hex(&r->colors[ST_KEY_ACCENT]), "#2e8b57") == 0, "accent from stack-dark-green");
    CHECK(strcmp(hex(&r->colors[ST_KEY_FRAME]), "#202020") == 0, "frame from mine");
    CHECK(strcmp(r->name, "mine") == 0, "name from the file name: %s", r->name);
    int n = 0;
    while (r->chain[n])
        n++;
    CHECK(n == 3, "chain of %d", n);
    st_result_free(r);

    /* a loop */
    snprintf(p, sizeof p, "%s/.stack/themes/a.stack-theme", home);
    write_file(p, "extends \"b\";");
    snprintf(q, sizeof q, "%s/.stack/themes/b.stack-theme", home);
    write_file(q, "extends \"a\";");
    r = st_load_file(p, &o);
    CHECK(has_warning(r, "b.stack-theme:1:9: extending 'a' makes a loop"), "loop");
    st_result_free(r);

    /* a parent with a syntax error */
    write_file(q, "primary {");
    r = st_load_file(p, &o);
    CHECK(has_warning(r, "theme 'b' can't be used (b.stack-theme:1:9: '{' is not closed)"), "broken parent");
    st_result_free(r);

    /* images: relative, ~/, and the login screen's restriction */
    snprintf(p, sizeof p, "%s/.stack/backgrounds/bg.png", home);
    write_file(p, "png");
    snprintf(p, sizeof p, "%s/outside.png", home);
    write_file(p, "png");
    snprintf(p, sizeof p, "%s/.stack/themes/img.stack-theme", home);
    write_file(p, "background { image \"../backgrounds/bg.png\"; }");
    r = st_load_file(p, &o);
    CHECK(r->image && strstr(r->image, "/.stack/backgrounds/bg.png"), "relative image %s", r->image);
    st_result_free(r);
    write_file(p, "background { image \"~/outside.png\"; }");
    r = st_load_file(p, &o);
    CHECK(r->image && strstr(r->image, "/outside.png"), "~ image");
    st_result_free(r);
    o.restricted = 1;
    r = st_load_file(p, &o);
    CHECK(!r->image && r->mode == ST_BG_SOLID, "restricted image refused");
    CHECK(has_warning(r, "outside ~/.stack/backgrounds"), "restricted warning");
    st_result_free(r);
    write_file(p, "background { image \"~/.stack/backgrounds/bg.png\"; }");
    r = st_load_file(p, &o);
    CHECK(r->image != NULL, "restricted image allowed");
    st_result_free(r);

    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", home);
    CHECK(system(cmd) == 0, "cleanup");
}

int main(void)
{
    test_builtin();
    test_audit();
    test_examples();
    test_future_warnings();
    test_invalid();
    test_syntax();
    test_meaning();
    test_colors();
    test_files();
    printf("test-core: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
