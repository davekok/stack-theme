/* The lemon grammar of .stack-theme files: stack-theme.abnf, from tokens up.
 * The lexer has already split the text into tokens; FUNCTION is an
 * identifier directly followed by "(" and is closed by RPAREN. */

%name StParse
%token_prefix ST_T_
%token_type { StTok }
%extra_argument { StParseCtx *ctx }

%include {
#include <assert.h>
#include "parse.h"
}

%syntax_error {
    st_syntax_error(ctx, yymajor, yyminor);
}

%type comps   { StCompList }
%type comp    { StComp * }
%type members { StStmtList }
%type block   { StStmtList }
%type stmt    { StStmt * }

/* Lists are never empty here: an empty list gets its own rule. (This lemon
 * can't handle a state whose only action is an empty reduction.) */

file ::= .                                      { ctx->root = NULL; }
file ::= members(M).                            { ctx->root = M.head; }

members(A) ::= SEMI.                            { A.head = A.tail = NULL; }
members(A) ::= stmt(S).                         { A.head = A.tail = S; }
members(A) ::= members(B) SEMI.                 { A = B; }
members(A) ::= members(B) stmt(S).              {
    A = B;
    if (A.tail) A.tail->next = S; else A.head = S;
    A.tail = S;
}

block(A) ::= LBRACE RBRACE.                     { A.head = A.tail = NULL; }
block(A) ::= LBRACE members(M) RBRACE.          { A = M; }

stmt(S) ::= IDENT(N) SEMI.                      { S = st_stmt_new(ctx, N, (StCompList){0}, 0, (StStmtList){0}); }
stmt(S) ::= IDENT(N) comps(C) SEMI.             { S = st_stmt_new(ctx, N, C, 0, (StStmtList){0}); }
stmt(S) ::= IDENT(N) block(M).                  { S = st_stmt_new(ctx, N, (StCompList){0}, 1, M); }
stmt(S) ::= IDENT(N) comps(C) block(M).         { S = st_stmt_new(ctx, N, C, 1, M); }

comps(A) ::= comp(X).                           { A.head = A.tail = X; }
comps(A) ::= comps(B) comp(X).                  {
    A = B;
    A.tail->next = X;
    A.tail = X;
}

comp(X) ::= IDENT(T).                           { X = st_comp_new(ctx, ST_C_IDENT, T); }
comp(X) ::= HASH(T).                            { X = st_comp_new(ctx, ST_C_HASH, T); }
comp(X) ::= NUMBER(T).                          { X = st_comp_new(ctx, ST_C_NUMBER, T); }
comp(X) ::= PERCENT(T).                         { X = st_comp_new(ctx, ST_C_PERCENT, T); }
comp(X) ::= DIMENSION(T).                       { X = st_comp_new(ctx, ST_C_DIMENSION, T); }
comp(X) ::= STRING(T).                          { X = st_comp_new(ctx, ST_C_STRING, T); }
comp(X) ::= DELIM(T).                           { X = st_comp_new(ctx, ST_C_DELIM, T); }
comp(X) ::= FUNCTION(T) RPAREN.                 { X = st_comp_group(ctx, ST_C_FUNCTION, T, (StCompList){0}); }
comp(X) ::= FUNCTION(T) comps(C) RPAREN.        { X = st_comp_group(ctx, ST_C_FUNCTION, T, C); }
comp(X) ::= LPAREN(T) RPAREN.                   { X = st_comp_group(ctx, ST_C_PAREN, T, (StCompList){0}); }
comp(X) ::= LPAREN(T) comps(C) RPAREN.          { X = st_comp_group(ctx, ST_C_PAREN, T, C); }
comp(X) ::= LBRACKET(T) RBRACKET.               { X = st_comp_group(ctx, ST_C_BRACKET, T, (StCompList){0}); }
comp(X) ::= LBRACKET(T) comps(C) RBRACKET.      { X = st_comp_group(ctx, ST_C_BRACKET, T, C); }
