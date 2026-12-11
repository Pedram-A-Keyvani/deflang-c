/* The runtime of a compiled def-lang program: values, who frees them, and errors.
 * What words do with values belongs in the libraries. */
#ifndef DL_H
#define DL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DL_UNSET, DL_NOTHING, DL_BOOL, DL_INT, DL_FLOAT, DL_TEXT, DL_LIST, DL_TABLE, DL_RANGE, DL_MIXED, DL_PIECE }; /* the last two only for a list's items */

/* A value is two machine words, so it travels in registers. Whatever it points to
 * begins with the count of those who hold it. */
typedef struct dl_text_object *dl_text;
typedef struct dl_list_object *dl_list;
typedef struct dl_table_object *dl_table;
typedef struct dl_span_object *dl_span; /* whole numbers to count through */
typedef struct { uint64_t tag; union { int64_t i; double f; size_t *count; dl_text text; dl_list list; dl_table table; dl_span range; } as; } dl_value;
struct dl_text_object { size_t count, length; const char *at; dl_text owner; uint64_t hash; char data[]; }; /* a part points into its owner */
typedef __typeof__(((dl_value *)0)->as) dl_payload;
/* While every item is of one kind, `kind` is that tag and only the payloads are kept;
 * otherwise `kind` is DL_MIXED and whole values are. A list of texts that are pieces of one
 * text, as `split by` makes, has `kind` DL_PIECE: it keeps that text in `whole` and each item
 * as where it starts in it and how long it is, `from << 32 | length`, with no object for
 * each piece. Something that borrows an item turns it into a list of texts first. */
struct dl_list_object { size_t count, length, room; uint64_t kind; union { dl_payload *same; dl_value *mixed; void *any; } items; dl_text whole; };
struct dl_table_object { size_t count, length, room, slot_count; dl_text *keys; dl_value *values; uint32_t *slots; size_t last; /* the place of the name found last */ };
struct dl_span_object { size_t count; int64_t first, last; };
typedef struct { const char *file; int line; const char *text; int library; const char *read; } dl_site; /* where an error happened; a library's own line says so; how the line was grouped */

int64_t dl_times(dl_value v, const dl_site *where); /* how many times `repeat` runs */
extern long dl_live; /* objects made and not yet freed */
extern long dl_depth;
extern const dl_site *dl_user; /* the line of the program that last called a word of a library */

_Noreturn void dl_error(const dl_site *where, const char *format, ...) __attribute__((format(printf, 2, 3)));
_Noreturn void dl_unfit(const dl_site *where, const char *phrase, int count, const dl_value *values);
void *dl_allocate(void *old, size_t count, size_t each);
const char *dl_kind(dl_value v);

static inline dl_value dl_unset(void) { return (dl_value){DL_UNSET, {0}}; }
static inline dl_value dl_nothing(void) { return (dl_value){DL_NOTHING, {0}}; }
static inline dl_value dl_bool(bool b) { return (dl_value){DL_BOOL, {.i = b}}; }
static inline dl_value dl_int(int64_t i) { return (dl_value){DL_INT, {.i = i}}; }
static inline dl_value dl_float(double f) { return (dl_value){DL_FLOAT, {.f = f}}; }
static inline dl_value dl_of_text(dl_text t) { return (dl_value){DL_TEXT, {.text = t}}; }
static inline dl_value dl_of_list(dl_list l) { return (dl_value){DL_LIST, {.list = l}}; }
static inline dl_value dl_of_table(dl_table t) { return (dl_value){DL_TABLE, {.table = t}}; }
dl_value dl_range(int64_t first, int64_t last);

void dl_free(dl_value v);
static inline dl_value dl_keep(dl_value v) { if (v.tag >= DL_TEXT) ++*v.as.count; return v; }
static inline void dl_drop(dl_value v) { if (v.tag >= DL_TEXT && !--*v.as.count) dl_free(v); }
/* where the compiler worked out a kind: a mistake there cannot go unnoticed */
static inline dl_value dl_sure(dl_value v, int tag) {
    if (__builtin_expect(v.tag != (uint64_t)tag, 0)) dl_error(NULL, "the compiler mistook a kind");
    return v;
}
static inline void dl_need(dl_value v, const dl_site *where, const char *name) { if (__builtin_expect(v.tag == DL_UNSET, 0)) dl_error(where, "%s is not set yet", name); }

/* ---- texts */
dl_text dl_text_new(const char *data, size_t length); /* a new reference */
dl_text dl_text_part(dl_text of, size_t from, size_t length);
dl_value dl_fixed(const char *data, size_t length);   /* a text written in the program */
dl_text dl_shown(dl_value v);                         /* as `say` prints it; a new reference */

/* ---- lists */
dl_list dl_list_new(void);
void dl_list_make_room(dl_list l, uint64_t tag); /* for one more item of that tag */
void dl_list_unpiece(dl_list l);                 /* each piece becomes a text of its own */
static inline void dl_list_add(dl_list l, dl_value item) { /* takes the item over */
    if (__builtin_expect(l->length == l->room || (l->kind != item.tag && l->kind != DL_MIXED), 0)) dl_list_make_room(l, item.tag);
    if (l->kind == DL_MIXED) l->items.mixed[l->length++] = item; else l->items.same[l->length++] = item.as;
}
/* adds the piece of OF from FROM, LENGTH bytes long: as a place in the text, while every item is */
void dl_list_add_piece(dl_list l, dl_text of, size_t from, size_t length);
static inline dl_value dl_list_at(dl_list l, size_t n) { /* borrowed; n is below the length */
    if (__builtin_expect(l->kind == DL_PIECE, 0)) dl_list_unpiece(l); /* something borrowed must exist */
    return l->kind == DL_MIXED ? l->items.mixed[n] : (dl_value){l->kind, l->items.same[n]};
}
/* the item, the caller's own: a piece is made only now */
static inline dl_value dl_list_get(dl_list l, size_t n) {
    if (__builtin_expect(l->kind >= DL_MIXED, 0)) { /* DL_MIXED or DL_PIECE, the last two */
        if (l->kind == DL_MIXED) return dl_keep(l->items.mixed[n]);
        uint64_t p = (uint64_t)l->items.same[n].i;
        return dl_of_text(dl_text_part(l->whole, p >> 32, p & 0xFFFFFFFFu));
    }
    return dl_keep((dl_value){l->kind, l->items.same[n]});
}
void dl_replace(dl_value list, size_t n, dl_value item); /* where `list` is a list */

/* ---- tables keep the order names were put in */
dl_table dl_table_new(void);
const dl_value *dl_table_find(dl_table t, dl_text name);
void dl_table_set(dl_table t, dl_text name, dl_value value); /* takes the value over */

/* ---- what compiled lines use */
dl_value dl_copied(dl_value v); /* takes v over */
/* what a name keeps: a list or table of its own; takes v over */
static inline dl_value dl_kept(dl_value v) { return v.tag == DL_LIST || v.tag == DL_TABLE || v.tag == DL_RANGE ? dl_copied(v) : v; }
static inline dl_value dl_listed(dl_value v) { return v.tag == DL_RANGE ? dl_copied(v) : v; }
static inline bool dl_truth(dl_value v) {
    switch (v.tag) {
    case DL_BOOL: case DL_INT: return v.as.i != 0;
    case DL_FLOAT: return v.as.f != 0;
    case DL_TEXT: return v.as.text->length != 0;
    case DL_LIST: return v.as.list->length != 0;
    case DL_TABLE: return v.as.table->length != 0;
    case DL_RANGE: return true;
    default: return false;
    }
}
bool dl_next_other(dl_value items, size_t *at, size_t *size, dl_value *item, const dl_site *where);
/* the next item of what is gone through; `item` is the receiver's */
static inline bool dl_next(dl_value items, size_t *at, size_t *size, dl_value *item, const dl_site *where) {
    if (items.tag == DL_LIST) { /* it may grow meanwhile */
        if (*at >= items.as.list->length) return false;
        *item = dl_list_get(items.as.list, (*at)++);
        return true;
    }
    if (items.tag == DL_RANGE) {
        int64_t first = items.as.range->first, last = items.as.range->last;
        uint64_t steps = last >= first ? (uint64_t)last - first : (uint64_t)first - last;
        if (*at > steps) return false;
        *item = dl_int(last >= first ? first + (int64_t)*at : first - (int64_t)*at);
        ++*at;
        return true;
    }
    return dl_next_other(items, at, size, item, where);
}
static inline void dl_enter(const dl_site *where) { if (__builtin_expect(++dl_depth > 100000, 0)) dl_error(where, "the word calls itself without end"); }
static inline void dl_leave(void) { dl_depth--; }
static inline void dl_answer(dl_value *result, dl_value v) { if (v.tag > DL_NOTHING) { dl_drop(*result); *result = v; } }
void dl_print(dl_value v);  /* a line of its own */
void dl_result(dl_value v); /* a line of the program had a value */
int dl_run(void (*program)(void));
#endif
