/* From statement tree to colours: interpret what the library understands
 * (and warn about the rest), follow the extends chain down to the built-in
 * theme, check every expression, then evaluate each key with late binding:
 * an inherited formula sees the values of the theme that inherits it. */
#include "core.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ------------------------------------------------------------ the model */

typedef struct Def {
    const char *name;
    StComp *expr;           /* the components after "=" */
    int primary;
    int line, col;
    const char *reason;     /* set by the static check: why it can't be used */
    int r_line, r_col;
    int shadowed;           /* replaced by a later one in the same file */
    struct File *file;
    struct Def *next;
} Def;

typedef struct File {
    char *path;             /* NULL for the built-in */
    char *dir;
    const char *label;      /* for messages: file name or "<built-in>" */
    const char *name;
    const char *extends;
    int ext_line, ext_col;
    const char *image;      /* as written */
    int image_line, image_col, image_set;
    int mode, mode_set;
    StComp *bgcolor;
    int bg_line, bg_col;
    Def *defs, *defs_tail;
    struct File *parent;
} File;

typedef struct {
    StArena *arena;
    const StOptions *o;
    StResult *res;
    File *chain[ST_MAX_CHAIN + 2];
    int nchain;
} Ctx;

static void warn(Ctx *c, const File *f, int line, int col, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void warn(Ctx *c, const File *f, int line, int col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *msg = NULL;
    if (vasprintf(&msg, fmt, ap) < 0)
        abort();
    va_end(ap);
    st_strv_add(&c->res->warnings, st_printf("%s:%d:%d: %s", f->label, line, col, msg));
    free(msg);
}

static int count(const StComp *c)
{
    int n = 0;
    for (; c; c = c->next)
        n++;
    return n;
}

static int is_delim(const StComp *c, char ch)
{
    return c && c->kind == ST_C_DELIM && c->text[0] == ch;
}

/* ------------------------------------------------------------ interpreting */

static void add_def(Ctx *c, File *f, const StStmt *s, int primary)
{
    for (Def *d = f->defs; d; d = d->next) {
        if (!d->shadowed && strcmp(d->name, s->name) == 0) {
            d->shadowed = 1;
            warn(c, f, s->line, s->col, "'%s' set twice, the later one counts", s->name);
        }
    }
    Def *d = st_alloc(c->arena, sizeof *d);
    d->name = s->name;
    d->expr = s->comps->next;
    d->primary = primary;
    d->line = s->line;
    d->col = s->col;
    d->file = f;
    if (f->defs_tail)
        f->defs_tail->next = d;
    else
        f->defs = d;
    f->defs_tail = d;
}

static void interpret_assignments(Ctx *c, File *f, const StStmt *s, int primary)
{
    const char *block = primary ? "primary" : "derived";
    for (; s; s = s->next) {
        if (s->has_block)
            warn(c, f, s->line, s->col, "unknown block '%s' in '%s', skipped", s->name, block);
        else if (!is_delim(s->comps, '='))
            warn(c, f, s->line, s->col, "unknown statement '%s' in '%s', skipped", s->name, block);
        else if (!s->comps->next)
            warn(c, f, s->line, s->col, "'%s' has no value, skipped", s->name);
        else
            add_def(c, f, s, primary);
    }
}

static const StComp *single_string(const StStmt *s)
{
    return s->comps && !s->comps->next && s->comps->kind == ST_C_STRING ? s->comps : NULL;
}

#define SET_ONCE(flag, what) do { \
        if (flag) warn(c, f, s->line, s->col, "'%s' set twice, the later one counts", what); \
        flag = 1; } while (0)

static void interpret_background(Ctx *c, File *f, const StStmt *s)
{
    for (; s; s = s->next) {
        if (s->has_block) {
            warn(c, f, s->line, s->col, "unknown block '%s' in 'background', skipped", s->name);
        } else if (strcmp(s->name, "image") == 0) {
            const StComp *str = single_string(s);
            if (!str) {
                warn(c, f, s->line, s->col, "'image' needs one string, skipped");
                continue;
            }
            SET_ONCE(f->image_set, "image");
            f->image = str->text;
            f->image_line = str->line;
            f->image_col = str->col;
        } else if (strcmp(s->name, "mode") == 0) {
            int m = -1;
            if (s->comps && !s->comps->next && s->comps->kind == ST_C_IDENT)
                for (int i = 0; st_bg_mode_names[i]; i++)
                    if (strcmp(st_bg_mode_names[i], s->comps->text) == 0)
                        m = i;
            if (m < 0) {
                warn(c, f, s->line, s->col,
                     "'mode' needs one of fill, fit, center, tile, stretch or solid, skipped");
                continue;
            }
            SET_ONCE(f->mode_set, "mode");
            f->mode = m;
        } else if (strcmp(s->name, "color") == 0) {
            if (!s->comps) {
                warn(c, f, s->line, s->col, "'color' has no value, skipped");
                continue;
            }
            if (f->bgcolor)
                warn(c, f, s->line, s->col, "'color' set twice, the later one counts");
            f->bgcolor = s->comps;
            f->bg_line = s->line;
            f->bg_col = s->col;
        } else {
            warn(c, f, s->line, s->col, "unknown statement '%s' in 'background', skipped", s->name);
        }
    }
}

static void interpret(Ctx *c, File *f, const StStmt *s)
{
    int name_set = 0, extends_set = 0;
    for (; s; s = s->next) {
        int is_name = strcmp(s->name, "name") == 0;
        int is_extends = strcmp(s->name, "extends") == 0;
        int is_bg = strcmp(s->name, "background") == 0;
        int is_primary = strcmp(s->name, "primary") == 0;
        int is_derived = strcmp(s->name, "derived") == 0;

        if (is_name || is_extends) {
            const StComp *str = single_string(s);
            if (s->has_block || !str) {
                warn(c, f, s->line, s->col, "'%s' needs one string, skipped", s->name);
            } else if (is_name) {
                SET_ONCE(name_set, "name");
                f->name = str->text;
            } else {
                SET_ONCE(extends_set, "extends");
                f->extends = str->text;
                f->ext_line = str->line;
                f->ext_col = str->col;
            }
        } else if (is_bg || is_primary || is_derived) {
            if (!s->has_block || s->comps) {
                warn(c, f, s->line, s->col, "'%s' needs a block and nothing before it, skipped",
                     s->name);
            } else if (is_bg) {
                interpret_background(c, f, s->block);
            } else {
                interpret_assignments(c, f, s->block, is_primary);
            }
        } else {
            warn(c, f, s->line, s->col, "unknown %s '%s', skipped",
                 s->has_block ? "block" : "statement", s->name);
        }
    }
}

/* ------------------------------------------------------------ functions */

typedef enum { FN_RGB, FN_RGBA, FN_HSL, FN_MIX, FN_LIGHTEN, FN_DARKEN, FN_SATURATE,
               FN_DESATURATE, FN_ROTATE, FN_ALPHA, FN_CONTRAST } FnId;

static const struct {
    const char *name;
    int nargs;
    const char *types;      /* c: colour, n: number */
} fns[] = {
    [FN_RGB]        = { "rgb",        3, "nnn" },
    [FN_RGBA]       = { "rgba",       4, "nnnn" },
    [FN_HSL]        = { "hsl",        3, "nnn" },
    [FN_MIX]        = { "mix",        3, "ccn" },
    [FN_LIGHTEN]    = { "lighten",    2, "cn" },
    [FN_DARKEN]     = { "darken",     2, "cn" },
    [FN_SATURATE]   = { "saturate",   2, "cn" },
    [FN_DESATURATE] = { "desaturate", 2, "cn" },
    [FN_ROTATE]     = { "rotate",     2, "cn" },
    [FN_ALPHA]      = { "alpha",      2, "cn" },
    [FN_CONTRAST]   = { "contrast",   3, "ccc" },
};
#define N_FNS ((int)(sizeof fns / sizeof fns[0]))

static int fn_lookup(const char *name)
{
    for (int i = 0; i < N_FNS; i++)
        if (strcmp(fns[i].name, name) == 0)
            return i;
    return -1;
}

/* Split a function's components at "," into at most max arguments. */
static int split_args(const StComp *c, const StComp **start, int *len, int max)
{
    int n = 0;
    if (!c)
        return 0;
    start[0] = c;
    len[0] = 0;
    for (; c; c = c->next) {
        if (is_delim(c, ',')) {
            if (++n >= max)
                return max + 1;
            start[n] = c->next;
            len[n] = 0;
        } else {
            len[n]++;
        }
    }
    return n + 1;
}

/* ------------------------------------------------------------ static check */

typedef struct {
    const char *msg;        /* malloc'd */
    int line, col;
} Fail;

static int fail(Fail *f, const StComp *at, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static int fail(Fail *f, const StComp *at, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *msg = NULL;
    if (vasprintf(&msg, fmt, ap) < 0)
        abort();
    va_end(ap);
    f->msg = msg;
    f->line = at ? at->line : 0;
    f->col = at ? at->col : 0;
    return -1;
}

/* Is this exactly one expression the library understands? */
static int check_expr(const StComp *e, int n, Fail *f)
{
    if (n != 1)
        return fail(f, e, "not one expression");
    switch (e->kind) {
    case ST_C_HASH: {
        StVal v;
        if (st_color_parse_hash(e->text, &v) < 0)
            return fail(f, e, "'#%s' is not a colour", e->text);
        return 0;
    }
    case ST_C_NUMBER:
    case ST_C_PERCENT:
    case ST_C_IDENT:
        return 0;
    case ST_C_DIMENSION:
        return fail(f, e, "dimension '%s' isn't understood", e->text);
    case ST_C_STRING:
        return fail(f, e, "a string isn't understood here");
    case ST_C_DELIM:
        return fail(f, e, "'%s' isn't understood here", e->text);
    case ST_C_PAREN:
    case ST_C_BRACKET:
        return fail(f, e, "'%s' isn't understood here", e->text);
    case ST_C_FUNCTION: {
        int id = fn_lookup(e->text);
        if (id < 0)
            return fail(f, e, "unknown function '%s'", e->text);
        const StComp *a[8];
        int len[8];
        int na = split_args(e->children, a, len, fns[id].nargs);
        if (na != fns[id].nargs)
            return fail(f, e, "%s takes %d arguments", e->text, fns[id].nargs);
        for (int i = 0; i < na; i++) {
            if (!len[i])
                return fail(f, e, "%s: argument %d is empty", e->text, i + 1);
            if (check_expr(a[i], len[i], f) < 0)
                return -1;
        }
        return 0;
    }
    }
    return 0;
}

/* ------------------------------------------------------------ evaluation */

typedef enum { UNSEEN, VISITING, DONE } State;

typedef struct Name {
    const char *name;
    State state;
    int ok;
    int used;
    StVal val;
    struct Name *next;
} Name;

typedef struct {
    Ctx *c;
    Name *names;
    const char *stack[64];
    int depth;
} Eval;

static Name *name_get(Eval *ev, const char *name)
{
    for (Name *n = ev->names; n; n = n->next)
        if (strcmp(n->name, name) == 0)
            return n;
    Name *n = st_alloc(ev->c->arena, sizeof *n);
    n->name = name;
    n->next = ev->names;
    ev->names = n;
    return n;
}

static int has_def(Eval *ev, const char *name)
{
    for (int i = 0; i < ev->c->nchain; i++)
        for (Def *d = ev->c->chain[i]->defs; d; d = d->next)
            if (!d->shadowed && strcmp(d->name, name) == 0)
                return 1;
    return 0;
}

static int eval_name(Eval *ev, const char *name, StVal *out, Fail *why, const StComp *at);

static int range(Fail *f, const StComp *at, const char *fn, int i, double v, double lo, double hi)
{
    if (v < lo || v > hi)
        return fail(f, at, "%s: argument %d is out of range", fn, i);
    return 0;
}

static double clamp01(double x)
{
    return x < 0 ? 0 : x > 1 ? 1 : x;
}

static double hue2rgb(double p, double q, double t)
{
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 1.0 / 2) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

static double contrast_ratio(const StVal *a, const StVal *b)
{
    double la = st_color_luminance(a) + 0.05, lb = st_color_luminance(b) + 0.05;
    return la > lb ? la / lb : lb / la;
}

static int eval_expr(Eval *ev, const StComp *e, StVal *out, Fail *f)
{
    memset(out, 0, sizeof *out);
    switch (e->kind) {
    case ST_C_HASH:
        st_color_parse_hash(e->text, out);
        return 0;
    case ST_C_NUMBER:
        out->type = ST_V_NUMBER;
        out->n = e->num;
        return 0;
    case ST_C_PERCENT:
        out->type = ST_V_NUMBER;
        out->n = e->num / 100.0;
        return 0;
    case ST_C_IDENT:
        return eval_name(ev, e->text, out, f, e);
    case ST_C_FUNCTION:
        break;
    default:
        return fail(f, e, "'%s' isn't understood here", e->text);
    }

    int id = fn_lookup(e->text);
    const StComp *a[8];
    int len[8];
    split_args(e->children, a, len, fns[id].nargs);
    StVal v[4];
    for (int i = 0; i < fns[id].nargs; i++) {
        if (eval_expr(ev, a[i], &v[i], f) < 0)
            return -1;
        StValType want = fns[id].types[i] == 'c' ? ST_V_COLOR : ST_V_NUMBER;
        if (v[i].type != want)
            return fail(f, a[i], "%s: argument %d must be a %s", e->text, i + 1,
                        want == ST_V_COLOR ? "colour" : "number");
    }

    double lab[3], L, C, h;
    out->type = ST_V_COLOR;
    switch ((FnId)id) {
    case FN_RGB:
    case FN_RGBA:
        for (int i = 0; i < 3; i++)
            if (range(f, a[i], e->text, i + 1, v[i].n, 0, 255) < 0)
                return -1;
        out->r = v[0].n / 255;
        out->g = v[1].n / 255;
        out->b = v[2].n / 255;
        out->a = 1;
        if (id == FN_RGBA) {
            if (range(f, a[3], e->text, 4, v[3].n, 0, 1) < 0)
                return -1;
            out->a = v[3].n;
        }
        break;
    case FN_HSL: {
        if (range(f, a[1], e->text, 2, v[1].n, 0, 1) < 0 ||
            range(f, a[2], e->text, 3, v[2].n, 0, 1) < 0)
            return -1;
        double hh = fmod(v[0].n, 360) / 360, s = v[1].n, l = v[2].n;
        if (hh < 0) hh += 1;
        double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
        out->r = hue2rgb(p, q, hh + 1.0 / 3);
        out->g = hue2rgb(p, q, hh);
        out->b = hue2rgb(p, q, hh - 1.0 / 3);
        out->a = 1;
        break;
    }
    case FN_MIX: {
        if (range(f, a[2], e->text, 3, v[2].n, 0, 1) < 0)
            return -1;
        double p = v[2].n;
        out->r = v[0].r * (1 - p) + v[1].r * p;
        out->g = v[0].g * (1 - p) + v[1].g * p;
        out->b = v[0].b * (1 - p) + v[1].b * p;
        out->a = v[0].a * (1 - p) + v[1].a * p;
        break;
    }
    case FN_LIGHTEN:
    case FN_DARKEN:
    case FN_SATURATE:
    case FN_DESATURATE:
        if (range(f, a[1], e->text, 2, v[1].n, 0, 1) < 0)
            return -1;
        /* fall through */
    case FN_ROTATE:
        st_color_to_oklab(&v[0], lab);
        L = lab[0];
        C = hypot(lab[1], lab[2]);
        h = atan2(lab[2], lab[1]);
        if (id == FN_LIGHTEN) L = clamp01(L + v[1].n);
        if (id == FN_DARKEN) L = clamp01(L - v[1].n);
        if (id == FN_SATURATE) C *= 1 + v[1].n;
        if (id == FN_DESATURATE) C *= 1 - v[1].n;
        if (id == FN_ROTATE) h += v[1].n * M_PI / 180;
        lab[0] = L;
        lab[1] = C * cos(h);
        lab[2] = C * sin(h);
        st_color_from_oklab(lab, v[0].a, out);
        break;
    case FN_ALPHA:
        if (range(f, a[1], e->text, 2, v[1].n, 0, 1) < 0)
            return -1;
        *out = v[0];
        out->a = v[1].n;
        break;
    case FN_CONTRAST:
        *out = contrast_ratio(&v[0], &v[2]) > contrast_ratio(&v[0], &v[1]) ? v[2] : v[1];
        break;
    }
    st_color_clip(out);
    return 0;
}

/* Evaluate a name: its definitions from the top of the chain down, the
 * first one that works counts. A definition that fails is warned about,
 * and the next one down (the inherited formula) is tried. */
static int eval_name(Eval *ev, const char *name, StVal *out, Fail *why, const StComp *at)
{
    Name *n = name_get(ev, name);
    if (at)
        n->used = 1;    /* referenced from a formula */
    if (n->state == DONE) {
        if (!n->ok)
            return fail(why, at, "'%s' isn't set", name);
        *out = n->val;
        return 0;
    }
    if (n->state == VISITING) {
        char path[512];
        size_t off = 0;
        int from = 0;
        for (int i = 0; i < ev->depth; i++)
            if (strcmp(ev->stack[i], name) == 0)
                from = i;
        for (int i = from; i < ev->depth && off < sizeof path; i++)
            off += snprintf(path + off, sizeof path - off, "%s -> ", ev->stack[i]);
        if (off < sizeof path)
            snprintf(path + off, sizeof path - off, "%s", name);
        return fail(why, at, "cycle %s", path);
    }
    if (!has_def(ev, name))
        return fail(why, at, "unknown name '%s'", name);
    if (ev->depth == (int)(sizeof ev->stack / sizeof ev->stack[0]))
        return fail(why, at, "formulas nested too deep at '%s'", name);

    n->state = VISITING;
    ev->stack[ev->depth++] = name;
    Ctx *c = ev->c;
    for (int i = 0; i < c->nchain && !n->ok; i++) {
        for (Def *d = c->chain[i]->defs; d; d = d->next) {
            if (d->shadowed || strcmp(d->name, name) != 0 || d->reason)
                continue;
            Fail f = { 0 };
            StVal v;
            int r = eval_expr(ev, d->expr, &v, &f);
            if (r == 0 && st_key_lookup(name) >= 0 && v.type != ST_V_COLOR)
                r = fail(&f, d->expr, "a number is not a colour");
            if (r == 0) {
                n->ok = 1;
                n->val = v;
            } else {
                int below = 0;
                for (int j = i + 1; j < c->nchain && !below; j++)
                    for (Def *e = c->chain[j]->defs; e && !below; e = e->next)
                        below = !e->shadowed && !e->reason && strcmp(e->name, name) == 0;
                warn(c, d->file, f.line, f.col, "%s, '%s' %s", f.msg, name,
                     below ? "inherited" : "skipped");
                free((void *)f.msg);
            }
            break;
        }
    }
    ev->depth--;
    n->state = DONE;
    if (!n->ok)
        return fail(why, at, "'%s' isn't set", name);
    *out = n->val;
    return 0;
}

/* ------------------------------------------------------------ loading */

static char *read_file(const char *path, size_t *len, char **error)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        *error = st_printf("%s", strerror(errno));
        return NULL;
    }
    char *buf = malloc(ST_MAX_FILE + 2);
    if (!buf)
        abort();
    size_t n = fread(buf, 1, ST_MAX_FILE + 1, fp);
    int err = ferror(fp);
    fclose(fp);
    if (err) {
        free(buf);
        *error = st_printf("read error");
        return NULL;
    }
    buf[n] = '\0';
    *len = n;
    return buf;
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

/* Parse and interpret one file (text given, or read from path). Returns
 * NULL on a syntax error, with *error set to "label:line:col: message". */
static File *load_one(Ctx *c, const char *path, const char *label, const char *text, size_t len,
                      char **error)
{
    char *owned = NULL;
    *error = NULL;
    if (!text) {
        char *why = NULL;
        owned = read_file(path, &len, &why);
        if (!owned) {
            *error = st_printf("%s: %s", path, why);
            free(why);
            return NULL;
        }
        text = owned;
    }

    File *f = st_alloc(c->arena, sizeof *f);
    if (path) {
        char *real = realpath(path, NULL);
        f->path = st_strdup(c->arena, real ? real : path);
        free(real);
        f->label = st_strdup(c->arena, base_name(path));
        char *slash = strrchr(f->path, '/');
        f->dir = slash ? st_strndup(c->arena, f->path, (size_t)(slash - f->path)) : ".";
    } else {
        f->label = label ? label : "<input>";
        f->dir = ".";
    }

    StStmt *tree;
    char *perr;
    int r = st_parse(c->arena, text, len, &tree, &perr);
    free(owned);
    if (r < 0) {
        *error = st_printf("%s:%s", f->label, perr);
        free(perr);
        return NULL;
    }
    interpret(c, f, tree);
    if (!f->name && path) {
        const char *b = base_name(path);
        const char *dot = strstr(b, ".stack-theme");
        f->name = dot ? st_strndup(c->arena, b, (size_t)(dot - b)) : b;
    }
    return f;
}

static File *builtin(Ctx *c)
{
    char *error;
    File *f = load_one(c, NULL, "<built-in>", st_builtin_text, strlen(st_builtin_text), &error);
    if (!f) {
        /* the build checks the built-in theme, so this can't happen */
        fprintf(stderr, "libstacktheme: built-in theme: %s\n", error);
        abort();
    }
    return f;
}

static int valid_id(const char *id)
{
    if (!*id || strcmp(id, "default") == 0)
        return 0;
    for (const char *p = id; *p; p++)
        if (!(*p == '-' || *p == '_' || (*p >= 'a' && *p <= 'z') ||
              (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')))
            return 0;
    return 1;
}

static char *find_theme(Ctx *c, const char *id)
{
    char *p;
    if (c->o->home) {
        p = st_printf("%s/.stack/themes/%s.stack-theme", c->o->home, id);
        if (access(p, R_OK) == 0)
            return p;
        free(p);
    }
    /* the predefined stack-dark is the built-in theme: skip the copy */
    if (c->o->datadir && strcmp(id, "stack-dark") != 0) {
        p = st_printf("%s/%s.stack-theme", c->o->datadir, id);
        if (access(p, R_OK) == 0)
            return p;
        free(p);
    }
    return NULL;
}

/* Follow extends from the top file; always end with the built-in theme. */
static void build_chain(Ctx *c, File *top)
{
    c->chain[c->nchain++] = top;
    File *f = top;
    while (f && f->extends) {
        File *next = NULL;
        const char *id = f->extends;
        if (!valid_id(id)) {
            warn(c, f, f->ext_line, f->ext_col, "can't extend '%s', inheriting from Stack Dark", id);
            break;
        }
        char *path = find_theme(c, id);
        if (!path) {
            if (strcmp(id, "stack-dark") != 0)
                warn(c, f, f->ext_line, f->ext_col, "theme '%s' not found, inheriting from Stack Dark", id);
            break;
        }
        char *real = realpath(path, NULL);
        int loop = 0;
        for (int i = 0; i < c->nchain && real; i++)
            loop |= c->chain[i]->path && strcmp(c->chain[i]->path, real) == 0;
        free(real);
        if (loop) {
            warn(c, f, f->ext_line, f->ext_col, "extending '%s' makes a loop, inheriting from Stack Dark", id);
            free(path);
            break;
        }
        if (c->nchain == ST_MAX_CHAIN) {
            warn(c, f, f->ext_line, f->ext_col, "more than %d levels of extends, inheriting from Stack Dark",
                 ST_MAX_CHAIN);
            free(path);
            break;
        }
        char *error;
        next = load_one(c, path, NULL, NULL, 0, &error);
        free(path);
        if (!next) {
            warn(c, f, f->ext_line, f->ext_col, "theme '%s' can't be used (%s), inheriting from Stack Dark",
                 id, error);
            free(error);
            break;
        }
        c->chain[c->nchain++] = next;
        f = next;
    }
    c->chain[c->nchain++] = builtin(c);
}

static void check_defs(Ctx *c)
{
    for (int i = 0; i < c->nchain; i++) {
        for (Def *d = c->chain[i]->defs; d; d = d->next) {
            Fail f = { 0 };
            if (check_expr(d->expr, count(d->expr), &f) == 0)
                continue;
            d->reason = f.msg;
            d->r_line = f.line;
            d->r_col = f.col;
        }
    }
    /* now that every reason is known, say what happens instead */
    for (int i = 0; i < c->nchain; i++) {
        for (Def *d = c->chain[i]->defs; d; d = d->next) {
            if (!d->reason)
                continue;
            if (d->shadowed) {
                warn(c, d->file, d->r_line, d->r_col, "%s", d->reason);
            } else {
                int below = 0;
                for (int j = i + 1; j < c->nchain && !below; j++)
                    for (Def *e = c->chain[j]->defs; e && !below; e = e->next)
                        below = !e->shadowed && !e->reason && strcmp(e->name, d->name) == 0;
                warn(c, d->file, d->r_line, d->r_col, "%s, '%s' %s", d->reason, d->name,
                     below ? "inherited" : "skipped");
            }
            free((void *)d->reason);
            d->reason = "";     /* still marks it unusable */
        }
    }
}

static char *resolve_image(Ctx *c, const File *f)
{
    const char *img = f->image;
    if (img[0] == '/')
        return st_printf("%s", img);
    if (img[0] == '~' && img[1] == '/')
        return c->o->home ? st_printf("%s/%s", c->o->home, img + 2) : NULL;
    return st_printf("%s/%s", f->dir, img);
}

static int prefix(const char *s, const char *p)
{
    return strncmp(s, p, strlen(p)) == 0;
}

static void background(Ctx *c, Eval *ev)
{
    StResult *r = c->res;
    const File *img = NULL, *mode = NULL;
    for (int i = 0; i < c->nchain; i++) {
        const File *f = c->chain[i];
        if (!img && f->image_set) img = f;
        if (!mode && f->mode_set) mode = f;
    }
    r->mode = mode ? (StBgMode)mode->mode : ST_BG_FILL;

    /* the colour: the topmost one that evaluates, else base */
    int have = 0;
    for (int i = 0; i < c->nchain && !have; i++) {
        const File *f = c->chain[i];
        if (!f->bgcolor)
            continue;
        Fail fl = { 0 };
        StVal v;
        if (check_expr(f->bgcolor, count(f->bgcolor), &fl) == 0 &&
            eval_expr(ev, f->bgcolor, &v, &fl) == 0 && v.type == ST_V_COLOR) {
            r->bg = v;
            have = 1;
        } else {
            warn(c, f, fl.msg ? fl.line : f->bg_line, fl.msg ? fl.col : f->bg_col,
                 "%s, background 'color' inherited", fl.msg ? fl.msg : "a number is not a colour");
            free((void *)fl.msg);
        }
    }
    if (!have)
        r->bg = r->colors[ST_KEY_BASE];

    if (!img || !img->image[0] || r->mode == ST_BG_SOLID)
        return;
    char *path = resolve_image(c, img);
    char *real = path ? realpath(path, NULL) : NULL;
    const char *why = NULL;
    struct stat st;
    if (!real || access(real, R_OK) != 0 || stat(real, &st) != 0 || !S_ISREG(st.st_mode)) {
        why = "not found";
    } else if (c->o->restricted) {
        char *bg = c->o->home ? st_printf("%s/.stack/backgrounds/", c->o->home) : NULL;
        if (!((bg && prefix(real, bg)) || prefix(real, "/usr/share/")))
            why = "outside ~/.stack/backgrounds";
        else if (st.st_size > ST_MAX_IMAGE)
            why = "larger than 32 MiB";
        free(bg);
    }
    if (why) {
        warn(c, img, img->image_line, img->image_col, "background image '%s' %s, shown as solid",
             img->image, why);
        r->mode = ST_BG_SOLID;
        free(real);
    } else {
        r->image = real;
    }
    free(path);
}

static void unused(Ctx *c, Eval *ev)
{
    File *top = c->chain[0];
    for (Def *d = top->defs; d; d = d->next) {
        if (d->shadowed || st_key_lookup(d->name) >= 0)
            continue;
        Name *n = name_get(ev, d->name);
        if (!n->used)
            warn(c, top, d->line, d->col, "'%s' is not a key and isn't used", d->name);
    }
}

/* ------------------------------------------------------------ editor info */

static void comps_text(const StComp *c, char **buf, size_t *len, size_t *cap);

static void put(char **buf, size_t *len, size_t *cap, const char *s)
{
    size_t n = strlen(s);
    if (*len + n + 1 > *cap) {
        *cap = (*len + n + 1) * 2;
        *buf = realloc(*buf, *cap);
        if (!*buf)
            abort();
    }
    memcpy(*buf + *len, s, n + 1);
    *len += n;
}

static void comp_text(const StComp *c, char **buf, size_t *len, size_t *cap)
{
    switch (c->kind) {
    case ST_C_HASH:
        put(buf, len, cap, "#");
        put(buf, len, cap, c->text);
        break;
    case ST_C_STRING:
        put(buf, len, cap, "\"");
        for (const char *p = c->text; *p; p++) {
            char e[3] = { *p, 0, 0 };
            if (*p == '"' || *p == '\\') { e[0] = '\\'; e[1] = *p; }
            else if (*p == '\n') { e[0] = '\\'; e[1] = 'n'; }
            else if (*p == '\t') { e[0] = '\\'; e[1] = 't'; }
            put(buf, len, cap, e);
        }
        put(buf, len, cap, "\"");
        break;
    case ST_C_FUNCTION:
    case ST_C_PAREN:
    case ST_C_BRACKET:
        put(buf, len, cap, c->kind == ST_C_FUNCTION ? c->text : "");
        put(buf, len, cap, c->kind == ST_C_BRACKET ? "[" : "(");
        comps_text(c->children, buf, len, cap);
        put(buf, len, cap, c->kind == ST_C_BRACKET ? "]" : ")");
        break;
    default:
        put(buf, len, cap, c->text);
        break;
    }
}

/* "mix(text, frame, 30%)": a space between components, none before ","
 * and a space after it */
static void comps_text(const StComp *c, char **buf, size_t *len, size_t *cap)
{
    for (const StComp *x = c; x; x = x->next) {
        if (x != c && !is_delim(x, ','))
            put(buf, len, cap, " ");
        comp_text(x, buf, len, cap);
    }
}

char *st_comps_text(const StComp *c)
{
    char *buf = NULL;
    size_t len = 0, cap = 0;
    put(&buf, &len, &cap, "");
    comps_text(c, &buf, &len, &cap);
    return buf;
}

static char *dup_or_null(const char *s)
{
    return s ? strdup(s) : NULL;
}

static Def *own_def(const File *f, const char *name)
{
    for (Def *d = f->defs; d; d = d->next)
        if (!d->shadowed && strcmp(d->name, name) == 0)
            return d;
    return NULL;
}

static void fill_info_def(Ctx *c, StDefInfo *di, const char *name, int key)
{
    di->name = strdup(name);
    di->key = key;
    Def *own = own_def(c->chain[0], name);
    if (own) {
        di->own = st_comps_text(own->expr);
        di->own_primary = own->primary;
    }
    for (int i = 1; i < c->nchain && !di->inherited; i++) {
        Def *d = own_def(c->chain[i], name);
        if (d)
            di->inherited = st_comps_text(d->expr);
    }
}

static void fill_info(Ctx *c, StResult *r)
{
    File *top = c->chain[0];
    StInfo *in = calloc(1, sizeof *in);
    if (!in)
        abort();
    /* the built-in theme as the top file has nothing of its own */
    int own = top->path != NULL || strcmp(top->label, "<built-in>") != 0;
    in->name = own ? dup_or_null(top->name) : NULL;
    in->extends = own ? dup_or_null(top->extends) : NULL;
    in->image = own && top->image_set ? strdup(top->image) : NULL;
    in->mode = own && top->mode_set ? top->mode : -1;
    in->bgcolor = own && top->bgcolor ? st_comps_text(top->bgcolor) : NULL;

    int helpers = 0;
    for (Def *d = top->defs; d; d = d->next)
        helpers += !d->shadowed && st_key_lookup(d->name) < 0;
    in->defs = calloc((size_t)(ST_N_KEYS + helpers), sizeof *in->defs);
    if (!in->defs)
        abort();
    for (int k = 0; k < ST_N_KEYS; k++)
        fill_info_def(c, &in->defs[in->ndefs++], st_key_names[k], k);
    if (own)
        for (Def *d = top->defs; d; d = d->next)
            if (!d->shadowed && st_key_lookup(d->name) < 0)
                fill_info_def(c, &in->defs[in->ndefs++], d->name, -1);
    if (!own)
        for (int i = 0; i < in->ndefs; i++) {
            /* everything of the built-in theme counts as inherited */
            if (in->defs[i].own && !in->defs[i].inherited) {
                in->defs[i].inherited = in->defs[i].own;
                in->defs[i].own = NULL;
            }
        }
    r->info = in;
}

static StResult *finish(Ctx *c, File *top)
{
    StResult *r = c->res;
    build_chain(c, top);
    check_defs(c);

    Eval ev = { .c = c };
    for (int k = 0; k < ST_N_KEYS; k++) {
        Fail f = { 0 };
        if (eval_name(&ev, st_key_names[k], &r->colors[k], &f, NULL) < 0) {
            /* only a broken built-in theme gets here */
            free((void *)f.msg);
            r->colors[k] = (StVal){ ST_V_COLOR, 1, 0, 1, 1, 0 };
        }
    }
    if (c->o->check_unused)
        unused(c, &ev);

    background(c, &ev);

    r->name = strdup(top->name ? top->name : "Stack Dark");
    r->chain = calloc((size_t)c->nchain + 1, sizeof *r->chain);
    for (int i = 0; i < c->nchain; i++)
        r->chain[i] = strdup(c->chain[i]->path ? c->chain[i]->path : "<built-in>");
    if (top->path)
        r->path = strdup(top->path);
    if (c->o->want_info)
        fill_info(c, r);
    return r;
}

static StResult *load(const char *text, size_t len, const char *path, const StOptions *o)
{
    static const StOptions none = { 0 };
    Ctx c = { .arena = st_arena_new(), .o = o ? o : &none };
    c.res = calloc(1, sizeof *c.res);
    if (!c.res)
        abort();

    char *error = NULL;
    File *top = (text || path) ? load_one(&c, path, NULL, text, len, &error) : builtin(&c);
    if (!top) {
        c.res->error = error;
        top = builtin(&c);
    }
    finish(&c, top);
    st_arena_free(c.arena);
    return c.res;
}

StResult *st_load_file(const char *path, const StOptions *o)
{
    return load(NULL, 0, path, o);
}

StResult *st_load_text(const char *text, size_t len, const char *path, const StOptions *o)
{
    return load(text, len, path, o);
}

StResult *st_load_builtin(const StOptions *o)
{
    return load(NULL, 0, NULL, o);
}

void st_result_free(StResult *r)
{
    if (!r)
        return;
    free(r->error);
    st_strv_clear(&r->warnings);
    free(r->name);
    free(r->path);
    free(r->image);
    if (r->chain)
        for (char **p = r->chain; *p; p++)
            free(*p);
    free(r->chain);
    if (r->info) {
        StInfo *in = r->info;
        for (int i = 0; i < in->ndefs; i++) {
            free(in->defs[i].name);
            free(in->defs[i].own);
            free(in->defs[i].inherited);
        }
        free(in->defs);
        free(in->name);
        free(in->extends);
        free(in->image);
        free(in->bgcolor);
        free(in);
    }
    free(r);
}

static int same_val(const StVal *a, const StVal *b)
{
    char x[32], y[32];
    st_color_format(a, x, sizeof x);
    st_color_format(b, y, sizeof y);
    return strcmp(x, y) == 0;
}

int st_result_same(const StResult *a, const StResult *b)
{
    for (int k = 0; k < ST_N_KEYS; k++)
        if (!same_val(&a->colors[k], &b->colors[k]))
            return 0;
    if (a->mode != b->mode || !same_val(&a->bg, &b->bg))
        return 0;
    if ((a->image == NULL) != (b->image == NULL))
        return 0;
    return !a->image || strcmp(a->image, b->image) == 0;
}
