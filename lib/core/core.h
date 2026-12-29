/* The GLib-free core of libstacktheme: parse a .stack-theme file into a
 * statement tree, interpret it, follow its extends chain down to the
 * built-in theme and evaluate every key. Plain C and libc only, so it can be
 * tested and fuzzed on its own. */
#ifndef ST_CORE_H
#define ST_CORE_H

#include <stddef.h>

#define ST_MAX_FILE   (1024 * 1024)   /* bytes */
#define ST_MAX_DEPTH  32              /* nested blocks and calls */
#define ST_MAX_CHAIN  8               /* extends levels */
#define ST_MAX_IMAGE  (32 * 1024 * 1024)

/* ------------------------------------------------------------ keys */

typedef enum {
#define KEY(id, name, kind, doc) ST_KEY_##id,
#include "../../include/stack-theme/keys.def"
#undef KEY
    ST_N_KEYS
} StKey;

typedef enum {
#define FONT(id, name, type, def, doc) ST_FONT_##id,
#include "../../include/stack-theme/fonts.def"
#undef FONT
    ST_N_FONTS
} StFontKey;

extern const char *const st_key_names[ST_N_KEYS];
extern const int st_key_primary[ST_N_KEYS];
extern const char *const st_font_names[ST_N_FONTS];
extern const char *const st_font_defaults[ST_N_FONTS];
extern const int st_font_is_size[ST_N_FONTS];
int st_key_lookup(const char *name);        /* -1 when not a key */

/* ------------------------------------------------------------ arena */

typedef struct StArena StArena;
StArena *st_arena_new(void);
void     st_arena_free(StArena *a);
void    *st_alloc(StArena *a, size_t n);    /* zeroed */
char    *st_strndup(StArena *a, const char *s, size_t n);
char    *st_strdup(StArena *a, const char *s);

/* ------------------------------------------------------------ diagnostics */

typedef struct {
    char **items;
    int    n, cap;
} StStrv;
void st_strv_add(StStrv *v, char *s);       /* takes s */
void st_strv_clear(StStrv *v);
char *st_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ------------------------------------------------------------ tree */

typedef enum {
    ST_C_IDENT, ST_C_HASH, ST_C_NUMBER, ST_C_PERCENT, ST_C_DIMENSION,
    ST_C_STRING, ST_C_DELIM, ST_C_FUNCTION, ST_C_PAREN, ST_C_BRACKET,
} StCompKind;

typedef struct StComp {
    StCompKind kind;
    const char *text;   /* ident or function name, hash digits, string
                           value, delimiter, dimension unit; the source
                           text for numbers */
    double num;         /* number, percentage (as written), dimension */
    int line, col;
    struct StComp *children;    /* function arguments, group contents */
    struct StComp *next;
} StComp;

typedef struct StStmt {
    const char *name;
    int line, col;
    StComp *comps;
    int has_block;
    struct StStmt *block;
    struct StStmt *next;
} StStmt;

/* Parse text (NUL-terminated, len bytes) into a tree in arena a. Returns 0
 * and sets *out, or -1 and sets *error to "LINE:COL: message" (malloc'd). */
int st_parse(StArena *a, const char *text, size_t len, StStmt **out, char **error);

/* ------------------------------------------------------------ values */

typedef enum { ST_V_NONE, ST_V_COLOR, ST_V_NUMBER } StValType;
typedef struct {
    StValType type;
    double r, g, b, a;  /* colour, 0-1, sRGB */
    double n;           /* number */
} StVal;

typedef enum {
    ST_BG_FILL, ST_BG_FIT, ST_BG_CENTER, ST_BG_TILE, ST_BG_STRETCH, ST_BG_SOLID,
} StBgMode;
extern const char *const st_bg_mode_names[];

/* ------------------------------------------------------------ loading */

typedef struct {
    const char *home;           /* for ~/ and ~/.stack/themes; NULL: no user dir */
    const char *datadir;        /* predefined themes; NULL: none */
    int restricted;             /* the login screen: images only from
                                   home/.stack/backgrounds and /usr/share */
    int check_unused;           /* warn about unused helpers (stack-theme check) */
    int want_info;              /* fill StResult.info, for the editor */
} StOptions;

/* What the theme's own file sets, and what it would inherit: for the
 * editor, which writes only the differences. Formulas are given as text. */
typedef struct {
    char *name;                 /* a key, or a helper of the theme's own file */
    char *own;                  /* formula in the theme's own file, or NULL */
    char *inherited;            /* the formula it inherits, or NULL */
    int   own_primary;          /* the own formula is in a primary block */
    int   key;                  /* index in keys.def, -1 for a helper */
} StDefInfo;

typedef struct {
    char *name;                 /* as written, or NULL */
    char *extends;
    char *image;
    int   mode;                 /* -1: not set */
    char *bgcolor;              /* formula text, or NULL */
    StDefInfo *defs;            /* every key in keys.def order, then helpers */
    int   ndefs;
} StInfo;

typedef struct {
    char   *error;              /* syntax error of the theme itself, or NULL */
    StStrv  warnings;           /* "file:line:col: message" */
    StVal   colors[ST_N_KEYS];
    char   *name;
    char   *path;               /* the file loaded, NULL for the built-in */
    char   *image;              /* existing, readable file, or NULL */
    StBgMode mode;
    StVal   bg;
    char  **chain;              /* paths of the extends chain, NULL-terminated */
    StInfo *info;               /* with StOptions.want_info */
} StResult;

/* Load the file at path (a symlink is followed). On a syntax error in that
 * file the result holds the error and the built-in theme's values. */
StResult *st_load_file(const char *path, const StOptions *o);
/* Load text as if it were the file at path (path may be NULL). */
StResult *st_load_text(const char *text, size_t len, const char *path, const StOptions *o);
/* The built-in theme. */
StResult *st_load_builtin(const StOptions *o);
void      st_result_free(StResult *r);

/* The text of a list of components, as the editor shows a formula. */
char *st_comps_text(const StComp *c);       /* malloc'd */

/* ------------------------------------------------------------ user files */

/* mkdir -p, every missing level with mode */
int st_mkdir_p(const char *path, int mode);
/* Point home/.stack/themes/default.stack-theme at a theme: an id (looked up
 * in the user's folder, then datadir) or a file. Checks that it parses,
 * then replaces the link atomically. On error returns -1 and sets *error. */
int st_set_default(const char *home, const char *datadir, const char *theme, char **error);
int       st_result_same(const StResult *a, const StResult *b);

/* The source text of the built-in theme (themes/stack-dark.stack-theme). */
extern const char st_builtin_text[];

/* ------------------------------------------------------------ colours */

int    st_color_parse_hash(const char *digits, StVal *out);   /* 0 on success */
void   st_color_format(const StVal *c, char *buf, size_t n);  /* #rrggbb or rgba() */
void   st_color_to_oklab(const StVal *c, double lab[3]);
void   st_color_from_oklab(const double lab[3], double alpha, StVal *out);
double st_color_luminance(const StVal *c);                     /* WCAG */
double st_color_delta_e(const StVal *a, const StVal *b);       /* OKLab distance */
void   st_color_clip(StVal *c);

#endif
