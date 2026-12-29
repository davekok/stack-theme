/* The lexer (re2c) and the parse driver: splits a .stack-theme file into
 * tokens, feeds them to the lemon parser and turns syntax errors into
 * messages that name what is missing. Token rules follow stack-theme.abnf;
 * re2c's longest match gives the "a token runs as far as it can" rule. */
#include "parse.h"
#include "grammar.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_SKIP = -1, T_ERROR = -2, T_EOF = 0 };

typedef struct {
    const unsigned char *start, *cur, *end, *marker;
    const unsigned char *pos_ptr;   /* line/col below are for this point */
    int line, col;
    char *error;
    int err_line, err_col;
} Lexer;

/* Advance the line/column counter to p. Columns count characters: UTF-8
 * continuation bytes don't count, a tab is one column. */
static void pos_to(Lexer *l, const unsigned char *p)
{
    for (const unsigned char *q = l->pos_ptr; q < p; q++) {
        if (*q == '\n') {
            l->line++;
            l->col = 1;
        } else if ((*q & 0xc0) != 0x80) {
            l->col++;
        }
    }
    l->pos_ptr = p;
}

static int lex_error(Lexer *l, const unsigned char *at, const char *fmt, ...)
{
    pos_to(l, at);
    l->err_line = l->line;
    l->err_col = l->col;
    va_list ap;
    va_start(ap, fmt);
    if (vasprintf(&l->error, fmt, ap) < 0)
        abort();
    va_end(ap);
    return T_ERROR;
}

static int bad_char(Lexer *l, const unsigned char *at)
{
    unsigned char c = *at;
    if (c >= 0x20 && c < 0x7f)
        return lex_error(l, at, "unexpected character '%c'", c);
    if (c >= 0xc2 && c <= 0xf4) {
        int n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        int ok = at + n <= l->end;
        for (int i = 1; ok && i < n; i++)
            ok = (at[i] & 0xc0) == 0x80;
        if (ok)
            return lex_error(l, at, "unexpected character '%.*s'", n, (const char *)at);
    }
    return lex_error(l, at, "unexpected byte 0x%02x", c);
}

/* Scan one token from l->cur. Returns a token code, T_SKIP for spacing and
 * comments, T_EOF or T_ERROR; tok gets the text and the position. */
static int scan(Lexer *l, StTok *tok)
{
    const unsigned char *s = l->cur;
    const unsigned char *YYMARKER = NULL;
    const unsigned char *YYCURSOR = s;
    (void)YYMARKER;
#define RET(code) do { l->cur = YYCURSOR; tok->s = (const char *)s; \
        tok->len = (size_t)(YYCURSOR - s); return (code); } while (0)

    /*!re2c
        re2c:define:YYCTYPE = "unsigned char";
        re2c:yyfill:enable = 0;

        digits    = [0-9]+;
        mantissa  = digits ("." digits)? | "." digits;
        exponent  = [eE] [+-]? digits;
        number    = [+-]? mantissa exponent?;
        namechar  = [A-Za-z0-9_-];
        ident     = [A-Za-z_] namechar*;
        strchar   = [^"\\\x00-\x1f\x7f] | "\\" ["\\nt];

        "\x00"                      { if (YYCURSOR - 1 == l->end) { l->cur = YYCURSOR - 1; return T_EOF; }
                                      return lex_error(l, s, "unexpected NUL byte"); }
        [ \t\r\n]+                  { l->cur = YYCURSOR; return T_SKIP; }
        "//" [^\n\x00]*             { l->cur = YYCURSOR; return T_SKIP; }
        "/*" ([^*\x00] | "*"+ [^*/\x00])* "*"+ "/"
                                    { l->cur = YYCURSOR; return T_SKIP; }
        "/*"                        { return lex_error(l, s, "comment is not closed"); }

        ident "("                   { RET(ST_T_FUNCTION); }
        ident                       { RET(ST_T_IDENT); }
        "#" namechar+               { RET(ST_T_HASH); }
        number                      { RET(ST_T_NUMBER); }
        number "%"                  { RET(ST_T_PERCENT); }
        number ident                { RET(ST_T_DIMENSION); }

        ["] strchar* ["]            { RET(ST_T_STRING); }
        ["] strchar* "\\" [^\x00]   { return lex_error(l, YYCURSOR - 2, "unknown escape '\\%c' in string",
                                          YYCURSOR[-1] >= 0x20 && YYCURSOR[-1] < 0x7f ? YYCURSOR[-1] : '?'); }
        ["]                         { return lex_error(l, s, "string is not closed"); }

        "{"                         { RET(ST_T_LBRACE); }
        "}"                         { RET(ST_T_RBRACE); }
        "("                         { RET(ST_T_LPAREN); }
        ")"                         { RET(ST_T_RPAREN); }
        "["                         { RET(ST_T_LBRACKET); }
        "]"                         { RET(ST_T_RBRACKET); }
        ";"                         { RET(ST_T_SEMI); }
        [!#$%&'*+,\-./:<=>?@\\^`|~] { RET(ST_T_DELIM); }

        *                           { return bad_char(l, s); }
    */
#undef RET
}

/* ------------------------------------------------------------ tree building */

static char *unescape(StArena *a, const char *s, size_t len)
{
    char *out = st_alloc(a, len + 1), *o = out;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            char c = s[++i];
            *o++ = c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            *o++ = s[i];
        }
    }
    *o = '\0';
    return out;
}

StComp *st_comp_new(StParseCtx *c, StCompKind kind, StTok t)
{
    StComp *x = st_alloc(c->arena, sizeof *x);
    x->kind = kind;
    x->line = t.line;
    x->col = t.col;
    switch (kind) {
    case ST_C_HASH:
        x->text = st_strndup(c->arena, t.s + 1, t.len - 1);
        break;
    case ST_C_STRING:
        x->text = unescape(c->arena, t.s + 1, t.len - 2);
        break;
    case ST_C_NUMBER:
    case ST_C_PERCENT:
        x->text = st_strndup(c->arena, t.s, t.len);
        x->num = strtod(x->text, NULL);
        break;
    case ST_C_DIMENSION:
        x->text = st_strndup(c->arena, t.s, t.len);
        x->num = strtod(x->text, NULL);
        break;
    default:
        x->text = st_strndup(c->arena, t.s, t.len);
        break;
    }
    return x;
}

StComp *st_comp_group(StParseCtx *c, StCompKind kind, StTok open, StCompList items)
{
    StComp *x = st_alloc(c->arena, sizeof *x);
    x->kind = kind;
    x->line = open.line;
    x->col = open.col;
    x->text = kind == ST_C_FUNCTION ? st_strndup(c->arena, open.s, open.len - 1)
            : kind == ST_C_PAREN ? "(" : "[";
    x->children = items.head;
    return x;
}

StStmt *st_stmt_new(StParseCtx *c, StTok name, StCompList comps, int has_block, StStmtList block)
{
    StStmt *s = st_alloc(c->arena, sizeof *s);
    s->name = st_strndup(c->arena, name.s, name.len);
    s->line = name.line;
    s->col = name.col;
    s->comps = comps.head;
    s->has_block = has_block;
    s->block = block.head;
    return s;
}

/* ------------------------------------------------------------ syntax errors */

static void set_error(StParseCtx *c, int line, int col, const char *fmt, ...)
{
    if (c->error)
        return;
    va_list ap;
    va_start(ap, fmt);
    char *msg = NULL;
    if (vasprintf(&msg, fmt, ap) < 0)
        abort();
    va_end(ap);
    c->error = st_printf("%d:%d: %s", line, col, msg);
    free(msg);
}

static char closer(char open)
{
    return open == '{' ? '}' : open == '(' ? ')' : ']';
}

void st_syntax_error(StParseCtx *c, int major, StTok tok)
{
    const StOpen *top = c->depth ? &c->stack[c->depth - 1] : NULL;
    int in_group = top && top->ch != '{';
    char t = tok.len ? tok.s[0] : 0;

    switch (major) {
    case 0:
        if (top)
            set_error(c, top->line, top->col, "'%c' is not closed", top->ch);
        else if (c->in_stmt)
            set_error(c, tok.line, tok.col, "expected ';' at the end of the file");
        else
            set_error(c, tok.line, tok.col, "unexpected end of the file");
        return;
    case ST_T_RBRACE:
    case ST_T_RPAREN:
    case ST_T_RBRACKET:
    case ST_T_SEMI:
    case ST_T_LBRACE:
        if (in_group) {
            set_error(c, tok.line, tok.col, "expected '%c' before '%c' (the '%c' at %d:%d)",
                      closer(top->ch), t, top->ch, top->line, top->col);
            return;
        }
        if (major == ST_T_RBRACE && c->in_stmt) {
            set_error(c, tok.line, tok.col, "expected ';' before '}'");
            return;
        }
        if (major == ST_T_RBRACE || major == ST_T_RPAREN || major == ST_T_RBRACKET) {
            char open = major == ST_T_RBRACE ? '{' : major == ST_T_RPAREN ? '(' : '[';
            set_error(c, tok.line, tok.col, "'%c' without '%c'", t, open);
            return;
        }
        if (major == ST_T_LBRACE) {
            set_error(c, tok.line, tok.col, "expected a name before '{'");
            return;
        }
        break;
    default:
        if (!c->in_stmt) {
            set_error(c, tok.line, tok.col, "expected a name, not '%.*s'",
                      (int)(tok.len > 24 ? 24 : tok.len), tok.s);
            return;
        }
        break;
    }
    set_error(c, tok.line, tok.col, "unexpected '%.*s'", (int)(tok.len > 24 ? 24 : tok.len), tok.s);
}

/* Keep the bracket stack and the statement state that the error messages
 * use. Called after the parser has accepted the token. */
static int track(StParseCtx *c, int major, StTok tok)
{
    int member_level = c->depth == 0 || c->stack[c->depth - 1].ch == '{';
    switch (major) {
    case ST_T_IDENT:
        if (member_level && !c->in_stmt)
            c->in_stmt = 1;
        break;
    case ST_T_SEMI:
        if (member_level)
            c->in_stmt = 0;
        break;
    case ST_T_LBRACE:
    case ST_T_LPAREN:
    case ST_T_LBRACKET:
    case ST_T_FUNCTION:
        if (c->depth == ST_MAX_DEPTH) {
            set_error(c, tok.line, tok.col, "nested more than %d deep", ST_MAX_DEPTH);
            return -1;
        }
        c->stack[c->depth].ch = major == ST_T_LBRACE ? '{' : major == ST_T_LBRACKET ? '[' : '(';
        c->stack[c->depth].line = tok.line;
        c->stack[c->depth].col = major == ST_T_FUNCTION ? tok.col + (int)tok.len - 1 : tok.col;
        c->depth++;
        if (major == ST_T_LBRACE)
            c->in_stmt = 0;
        break;
    case ST_T_RBRACE:
    case ST_T_RPAREN:
    case ST_T_RBRACKET:
        if (c->depth)
            c->depth--;
        break;
    }
    return 0;
}

int st_parse(StArena *a, const char *text, size_t len, StStmt **out, char **error)
{
    *out = NULL;
    *error = NULL;
    if (len > ST_MAX_FILE) {
        *error = st_printf("1:1: the file is larger than %d KiB", ST_MAX_FILE / 1024);
        return -1;
    }

    Lexer l = { 0 };
    l.start = l.cur = l.pos_ptr = (const unsigned char *)text;
    l.end = l.start + len;
    l.line = l.col = 1;
    if (len >= 3 && memcmp(text, "\xef\xbb\xbf", 3) == 0)
        l.cur = l.pos_ptr = l.start + 3;

    StParseCtx c = { .arena = a };
    void *p = StParseAlloc(malloc);
    if (!p)
        abort();

    for (;;) {
        StTok tok = { 0 };
        int code = scan(&l, &tok);
        if (code == T_SKIP)
            continue;
        if (code == T_ERROR) {
            set_error(&c, l.err_line, l.err_col, "%s", l.error);
            free(l.error);
            break;
        }
        pos_to(&l, code == T_EOF ? l.cur : (const unsigned char *)tok.s);
        tok.line = l.line;
        tok.col = l.col;
        StParse(p, code, tok, &c);
        if (c.error || code == T_EOF)
            break;
        if (track(&c, code, tok) < 0)
            break;
    }
    StParseFree(p, free);

    if (c.error) {
        *error = c.error;
        return -1;
    }
    *out = c.root;
    return 0;
}
