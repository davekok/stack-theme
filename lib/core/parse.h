/* Shared between the lexer/driver (lexer.re) and the grammar (grammar.y). */
#ifndef ST_PARSE_H
#define ST_PARSE_H

#include "core.h"

typedef struct {
    const char *s;      /* token text in the source */
    size_t len;
    int line, col;
} StTok;

typedef struct {
    char ch;            /* '{', '(' or '[' */
    int line, col;
} StOpen;

typedef struct {
    StArena *arena;
    StStmt  *root;
    char    *error;     /* "LINE:COL: message", malloc'd */
    StOpen   stack[ST_MAX_DEPTH + 1];
    int      depth;
    int      in_stmt;   /* a statement has started and not yet ended */
} StParseCtx;

void st_syntax_error(StParseCtx *c, int major, StTok tok);

/* tree building, used by the grammar actions */
typedef struct { StComp *head, *tail; } StCompList;
typedef struct { StStmt *head, *tail; } StStmtList;
StComp *st_comp_new(StParseCtx *c, StCompKind kind, StTok t);
StComp *st_comp_group(StParseCtx *c, StCompKind kind, StTok open, StCompList items);
StStmt *st_stmt_new(StParseCtx *c, StTok name, StCompList comps, int has_block, StStmtList block);

/* lemon */
void *StParseAlloc(void *(*malloc_fn)(size_t));
void  StParse(void *p, int major, StTok minor, StParseCtx *ctx);
void  StParseFree(void *p, void (*free_fn)(void *));

#endif
