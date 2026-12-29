/* Key tables, the arena and small string helpers. */
#include "core.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PRIMARY 1
#define DERIVED 0
#define FAMILY 0
#define SIZE 1

const char *const st_key_names[ST_N_KEYS] = {
#define KEY(id, name, kind, doc) name,
#include "../../include/stack-theme/keys.def"
#undef KEY
};

const int st_key_primary[ST_N_KEYS] = {
#define KEY(id, name, kind, doc) kind,
#include "../../include/stack-theme/keys.def"
#undef KEY
};

const char *const st_font_names[ST_N_FONTS] = {
#define FONT(id, name, type, def, doc) name,
#include "../../include/stack-theme/fonts.def"
#undef FONT
};

const char *const st_font_defaults[ST_N_FONTS] = {
#define FONT(id, name, type, def, doc) def,
#include "../../include/stack-theme/fonts.def"
#undef FONT
};

const int st_font_is_size[ST_N_FONTS] = {
#define FONT(id, name, type, def, doc) type,
#include "../../include/stack-theme/fonts.def"
#undef FONT
};

const char *const st_bg_mode_names[] = {
    "fill", "fit", "center", "tile", "stretch", "solid", NULL,
};

int st_key_lookup(const char *name)
{
    for (int i = 0; i < ST_N_KEYS; i++)
        if (strcmp(st_key_names[i], name) == 0)
            return i;
    return -1;
}

/* ------------------------------------------------------------ arena */

typedef struct Chunk {
    struct Chunk *next;
    size_t used, size;
    max_align_t data[];
} Chunk;

struct StArena {
    Chunk *head;
};

StArena *st_arena_new(void)
{
    StArena *a = calloc(1, sizeof *a);
    if (!a)
        abort();
    return a;
}

void st_arena_free(StArena *a)
{
    if (!a)
        return;
    for (Chunk *c = a->head, *n; c; c = n) {
        n = c->next;
        free(c);
    }
    free(a);
}

void *st_alloc(StArena *a, size_t n)
{
    n = (n + sizeof(max_align_t) - 1) & ~(sizeof(max_align_t) - 1);
    Chunk *c = a->head;
    if (!c || c->size - c->used < n) {
        size_t size = n > 16384 ? n : 16384;
        c = malloc(sizeof *c + size);
        if (!c)
            abort();
        c->used = 0;
        c->size = size;
        c->next = a->head;
        a->head = c;
    }
    void *p = (char *)c->data + c->used;
    c->used += n;
    memset(p, 0, n);
    return p;
}

char *st_strndup(StArena *a, const char *s, size_t n)
{
    char *p = st_alloc(a, n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *st_strdup(StArena *a, const char *s)
{
    return st_strndup(a, s, strlen(s));
}

/* ------------------------------------------------------------ strings */

void st_strv_add(StStrv *v, char *s)
{
    if (v->n + 2 > v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->items = realloc(v->items, v->cap * sizeof *v->items);
        if (!v->items)
            abort();
    }
    v->items[v->n++] = s;
    v->items[v->n] = NULL;
}

void st_strv_clear(StStrv *v)
{
    for (int i = 0; i < v->n; i++)
        free(v->items[i]);
    free(v->items);
    v->items = NULL;
    v->n = v->cap = 0;
}

char *st_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *s = NULL;
    if (vasprintf(&s, fmt, ap) < 0)
        abort();
    va_end(ap);
    return s;
}
