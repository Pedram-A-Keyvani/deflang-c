#define _GNU_SOURCE
#include "dl.h"
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/mman.h>

long dl_live, dl_depth;
const dl_site *dl_user;

static void flush(void) { if (fflush(stdout)) _exit(1); }
static bool unfit; /* a word was given what it does not take: how the line was grouped may be why */
_Noreturn void dl_error(const dl_site *where, const char *format, ...) {
    flush();
    /* a fault in a library's line is the fault of the line of the program that called it */
    if (where && where->library && dl_user) where = dl_user;
    if (where) fprintf(stderr, "%s, line %d: ", where->file, where->line);
    va_list rest; va_start(rest, format); vfprintf(stderr, format, rest); va_end(rest);
    if (where) fprintf(stderr, "\n    %s", where->text);
    if (unfit && where && where->read) fprintf(stderr, "\n    read as: %s", where->read);
    fputc('\n', stderr);
    _exit(1); /* what is still held is the system's to take back */
}
const char *dl_kind(dl_value v) {
    static const char *kinds[] = {"nothing", "nothing", "a truth", "a whole number", "a number", "a text", "a list", "a table", "a list"};
    return kinds[v.tag];
}
_Noreturn void dl_unfit(const dl_site *where, const char *phrase, int count, const dl_value *values) {
    char given[200] = "nothing";
    for (int i = 0, used = 0; i < count && used < 150; i++)
        used += snprintf(given + used, sizeof given - used, "%s%s", i ? " and " : "", dl_kind(values[i]));
    unfit = true;
    dl_error(where, "`%s` does not take %s", phrase, given);
}
void *dl_allocate(void *old, size_t count, size_t each) {
    size_t size;
    void *p = __builtin_mul_overflow(count, each, &size) ? NULL : realloc(old, size ? size : 1);
    if (!p) dl_error(NULL, "out of memory");
    return p;
}

/* ---- texts */
dl_text dl_text_new(const char *data, size_t length) {
    if (length > SIZE_MAX / 2) dl_error(NULL, "out of memory");
    dl_text t = dl_allocate(NULL, sizeof *t + length, 1);
    *t = (struct dl_text_object){1, length, t->data, NULL};
    dl_live++;
    if (length) memcpy(t->data, data, length);
    return t;
}
/* Parts are all one small size and come in great numbers, so they are cut from blocks
 * and handed out again. Memory checkers should see each one, so under them they are not.
 * (A program has one thread.) */
#ifdef __SANITIZE_ADDRESS__
static dl_text part_new(void) { return dl_allocate(NULL, sizeof(struct dl_text_object), 1); }
static void part_free(dl_text t) { free(t); }
#else
static dl_text spare; /* chained through `owner` */
static dl_text part_new(void) {
    if (!spare) {
        enum { MANY = 1 << 16 }; /* 2 MB, in the places huge pages make the splitting faster */
        struct dl_text_object *block = aligned_alloc((size_t)2 << 20, MANY * sizeof *block);
        if (!block) dl_error(NULL, "out of memory");
#ifdef MADV_HUGEPAGE
        madvise(block, MANY * sizeof *block, MADV_HUGEPAGE);
#endif
        for (int i = 0; i < MANY; i++) block[i].owner = spare, spare = &block[i];
    }
    dl_text t = spare;
    spare = t->owner;
    return t;
}
static void part_free(dl_text t) { t->owner = spare, spare = t; }
#endif
dl_text dl_text_part(dl_text of, size_t from, size_t length) {
    dl_text t = part_new();
    *t = (struct dl_text_object){1, length, of->at + from, of->owner ? of->owner : of};
    t->owner->count++;
    dl_live++;
    return t;
}
dl_value dl_fixed(const char *data, size_t length) { /* the program holds it to the end */
    dl_text t = dl_text_new(data, length);
    dl_live--;
    return dl_of_text(t);
}
dl_value dl_range(int64_t first, int64_t last) {
    dl_span s = dl_allocate(NULL, 1, sizeof *s);
    *s = (struct dl_span_object){1, first, last};
    dl_live++;
    return (dl_value){DL_RANGE, {.range = s}};
}

/* ---- lists */
dl_list dl_list_new(void) {
    dl_list l = dl_allocate(NULL, 1, sizeof *l);
    *l = (struct dl_list_object){.count = 1, .kind = DL_UNSET};
    dl_live++;
    return l;
}
/* A list of many items is one great buffer. Past a few megabytes it is mapped on its own,
 * so growing it moves no bytes and the system can back it with huge pages. */
#if defined(MADV_HUGEPAGE) && defined(MREMAP_MAYMOVE) && !defined(__SANITIZE_ADDRESS__)
enum { BIG = 4 << 20, HUGE = 2 << 20 };
static size_t whole_pages(size_t n) { return (n + HUGE - 1) & ~(size_t)(HUGE - 1); }
static void *dl_buffer_grow(void *old, size_t was, size_t now) {
    if (now < BIG) return dl_allocate(old, now, 1);
    void *p;
    if (was >= BIG) p = mremap(old, whole_pages(was), whole_pages(now), MREMAP_MAYMOVE);
    else {
        p = mmap(NULL, whole_pages(now), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) {
            if (was) memcpy(p, old, was);
            free(old);
        }
    }
    if (p == MAP_FAILED) dl_error(NULL, "out of memory");
    madvise(p, whole_pages(now), MADV_HUGEPAGE);
    return p;
}
static void dl_buffer_free(void *p, size_t bytes) {
    if (bytes >= BIG) munmap(p, whole_pages(bytes)); else free(p);
}
#else
static void *dl_buffer_grow(void *old, size_t was, size_t now) { return dl_allocate(old, now, 1); }
static void dl_buffer_free(void *p, size_t bytes) { free(p); }
#endif
void dl_list_unpiece(dl_list l) {
    dl_text whole = l->whole;
    if (l->kind != DL_PIECE) return;
    l->whole = NULL, l->kind = DL_TEXT;
    for (size_t i = 0; i < l->length; i++) {
        uint64_t p = (uint64_t)l->items.same[i].i;
        l->items.same[i].text = dl_text_part(whole, p >> 32, p & 0xFFFFFFFFu);
    }
    dl_drop(dl_of_text(whole));
}
void dl_list_add_piece(dl_list l, dl_text of, size_t from, size_t length) {
    dl_text whole = of->owner ? of->owner : of;
    size_t at = (size_t)(of->at - whole->at) + from;
    if (!l->length && l->kind == DL_UNSET && whole->length <= 0xFFFFFFFFu) {
        l->whole = whole, l->kind = DL_PIECE;
        whole->count++;
    }
    if (l->kind != DL_PIECE || l->whole != whole) { dl_list_add(l, dl_of_text(dl_text_part(of, from, length))); return; }
    if (l->length == l->room) {
        size_t was = l->room * sizeof(dl_payload);
        l->room = l->room ? l->room * 2 : 8;
        l->items.any = dl_buffer_grow(l->items.any, was, l->room * sizeof(dl_payload));
    }
    l->items.same[l->length++].i = (int64_t)((uint64_t)at << 32 | length);
}
void dl_list_make_room(dl_list l, uint64_t tag) {
    dl_list_unpiece(l);
    if (l->kind == DL_UNSET) l->kind = tag;
    if (l->kind != tag && l->kind != DL_MIXED) { /* from now on, whole values */
        size_t room = l->room ? l->room : 8;
        dl_value *mixed = dl_buffer_grow(NULL, 0, room * sizeof *mixed);
        for (size_t i = 0; i < l->length; i++) mixed[i] = dl_list_at(l, i);
        dl_buffer_free(l->items.any, l->room * sizeof(dl_payload));
        l->items.mixed = mixed, l->kind = DL_MIXED, l->room = room;
    }
    if (l->length == l->room) {
        size_t each = l->kind == DL_MIXED ? sizeof(dl_value) : sizeof(dl_payload), was = l->room * each;
        l->room = l->room ? l->room * 2 : 8;
        l->items.any = dl_buffer_grow(l->items.any, was, l->room * each);
    }
}
void dl_replace(dl_value list, size_t n, dl_value item) {
    if (list.tag != DL_LIST || n >= list.as.list->length) return;
    dl_list l = list.as.list;
    dl_value old = dl_list_at(l, n);
    item = dl_kept(dl_keep(item));
    if (l->kind != item.tag && l->kind != DL_MIXED) dl_list_make_room(l, item.tag);
    if (l->kind == DL_MIXED) l->items.mixed[n] = item; else l->items.same[n] = item.as;
    dl_drop(old);
}

/* ---- tables */
static uint64_t hash(dl_text t) { /* kept in the text: a word met again is not read again */
    if (t->hash) return t->hash;
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0; i < t->length; i++) h = (h ^ (unsigned char)t->at[i]) * 1099511628211u;
    return t->hash = h | 1;
}
dl_table dl_table_new(void) {
    dl_table t = dl_allocate(NULL, 1, sizeof *t);
    *t = (struct dl_table_object){.count = 1};
    dl_live++;
    return t;
}
static size_t slot(dl_table t, dl_text name) { /* where `name` is, or the empty slot it would take; a slot holds a place + 1 */
    size_t i = hash(name) & (t->slot_count - 1);
    for (;;) {
        uint32_t n = t->slots[i];
        if (!n) return i;
        dl_text key = t->keys[n - 1];
        if (key == name || (key->length == name->length && !memcmp(key->at, name->at, name->length))) return i;
        i = (i + 1) & (t->slot_count - 1);
    }
}
/* a name is often looked at and then set (`has`, `at`, `put`): the one found last needs no search */
static bool again(dl_table t, dl_text name) { return t->last < t->length && t->keys[t->last] == name; }
const dl_value *dl_table_find(dl_table t, dl_text name) {
    if (again(t, name)) return &t->values[t->last];
    if (!t->slot_count) return NULL;
    uint32_t n = t->slots[slot(t, name)];
    if (!n) return NULL;
    t->last = n - 1;
    return &t->values[t->last];
}
void dl_table_set(dl_table t, dl_text name, dl_value value) {
    if (again(t, name)) {
        dl_value old = t->values[t->last];
        t->values[t->last] = value;
        dl_drop(old);
        return;
    }
    if (t->length + 1 >= t->slot_count / 2) {
        if (t->length >= UINT32_MAX / 4) dl_error(NULL, "out of memory");
        t->slot_count = t->slot_count ? t->slot_count * 2 : 16;
        free(t->slots);
        t->slots = dl_allocate(NULL, t->slot_count, sizeof *t->slots);
        memset(t->slots, 0, t->slot_count * sizeof *t->slots);
        for (size_t n = 0; n < t->length; n++) t->slots[slot(t, t->keys[n])] = n + 1;
    }
    size_t i = slot(t, name);
    uint32_t n = t->slots[i];
    if (n) {
        dl_value old = t->values[n - 1];
        t->values[n - 1] = value;
        dl_drop(old);
        return;
    }
    if (t->length == t->room) {
        t->room = t->room ? t->room * 2 : 8;
        t->keys = dl_allocate(t->keys, t->room, sizeof *t->keys);
        t->values = dl_allocate(t->values, t->room, sizeof *t->values);
    }
    dl_keep(dl_of_text(name));
    t->keys[t->length] = name;
    t->values[t->length] = value;
    t->slots[i] = ++t->length;
}

void dl_free(dl_value v) {
    dl_live--;
    if (v.tag == DL_TEXT) {
        dl_text owner = v.as.text->owner;
        if (!owner) free(v.as.text);
        else {
            part_free(v.as.text);
            dl_drop(dl_of_text(owner));
        }
    } else if (v.tag == DL_RANGE) free(v.as.range);
    else if (v.tag == DL_LIST) {
        dl_list l = v.as.list;
        if (l->kind == DL_PIECE) dl_drop(dl_of_text(l->whole));
        else if (l->kind == DL_MIXED) for (size_t i = 0; i < l->length; i++) dl_drop(l->items.mixed[i]);
        else if (l->kind >= DL_TEXT) for (size_t i = 0; i < l->length; i++) dl_drop((dl_value){l->kind, l->items.same[i]});
        /* numbers, truths and nothing hold nothing to let go of */
        dl_buffer_free(v.as.list->items.any, v.as.list->room * (v.as.list->kind == DL_MIXED ? sizeof(dl_value) : sizeof(dl_payload)));
        free(v.as.list);
    } else {
        dl_table t = v.as.table;
        for (size_t i = 0; i < t->length; i++) { dl_drop(dl_of_text(t->keys[i])); dl_drop(t->values[i]); }
        free(t->keys); free(t->values); free(t->slots); free(t);
    }
}
dl_value dl_copied(dl_value v) {
    if (v.tag == DL_RANGE) {
        dl_list list = dl_list_new();
        dl_value item;
        for (size_t at = 0, size = 0; dl_next(v, &at, &size, &item, NULL);) dl_list_add(list, item);
        dl_drop(v);
        return dl_of_list(list);
    }
    if (v.tag == DL_LIST) {
        uint64_t kind = v.as.list->kind;
        if (v.as.list->count == 1 && kind != DL_LIST && kind != DL_TABLE && kind != DL_RANGE && kind != DL_MIXED) return v; /* nobody else holds it, or anything in it */
        dl_list list = dl_list_new();
        if (kind == DL_PIECE) { /* the same places in the same text */
            for (size_t i = 0; i < v.as.list->length; i++) {
                uint64_t p = (uint64_t)v.as.list->items.same[i].i;
                dl_list_add_piece(list, v.as.list->whole, p >> 32, p & 0xFFFFFFFFu);
            }
            dl_drop(v);
            return dl_of_list(list);
        }
        for (size_t i = 0; i < v.as.list->length; i++) dl_list_add(list, dl_kept(dl_keep(dl_list_at(v.as.list, i))));
        dl_drop(v);
        return dl_of_list(list);
    }
    if (v.tag == DL_TABLE) {
        dl_table table = dl_table_new();
        for (size_t i = 0; i < v.as.table->length; i++) dl_table_set(table, v.as.table->keys[i], dl_kept(dl_keep(v.as.table->values[i])));
        dl_drop(v);
        return dl_of_table(table);
    }
    return v;
}
bool dl_next_other(dl_value items, size_t *at, size_t *size, dl_value *item, const dl_site *where) {
    size_t n = *at;
    if (items.tag == DL_TEXT) { /* letter by letter */
        if (n >= items.as.text->length) return false;
        size_t end = n + 1;
        while (end < items.as.text->length && ((unsigned char)items.as.text->at[end] & 0xC0) == 0x80) end++;
        *item = dl_of_text(dl_text_new(items.as.text->at + n, end - n));
        *at = end;
    } else if (items.tag == DL_TABLE) { /* name by name */
        if (!n) *size = items.as.table->length;
        else if (items.as.table->length != *size) dl_error(where, "the table gained a name while being gone through");
        if (n >= items.as.table->length) return false;
        *item = dl_keep(dl_of_text(items.as.table->keys[n]));
        *at = n + 1;
    } else dl_error(where, "cannot go through %s", dl_kind(items));
    return true;
}

/* ---- printing */
#define NUMBER_ROOM 40
/* writes the shortest digits that read back the same into s; gives their length */
static size_t number_text(char s[NUMBER_ROOM], double f) {
    if (isfinite(f) && f == trunc(f) && fabs(f) < 1e16) return (size_t)snprintf(s, NUMBER_ROOM, "%.0f", f == 0 ? 0.0 : f);
    int length = 0;
    for (int digits = 1; digits <= 17; digits++) {
        length = snprintf(s, NUMBER_ROOM, "%.*g", digits, f);
        if (strtod(s, NULL) == f) break;
    }
    return (size_t)length;
}
static void write_number(FILE *out, double f) {
    char s[NUMBER_ROOM];
    fwrite(s, 1, number_text(s, f), out);
}
static void write_value(FILE *out, dl_value v, bool inside) {
    switch (v.tag) {
    case DL_BOOL: fputs(v.as.i ? "True" : "False", out); break;
    case DL_INT: fprintf(out, "%lld", (long long)v.as.i); break;
    case DL_FLOAT: write_number(out, v.as.f); break;
    case DL_TEXT:
        if (inside) fputc('"', out);
        fwrite(v.as.text->at, 1, v.as.text->length, out);
        if (inside) fputc('"', out);
        break;
    case DL_LIST:
        fputc('[', out);
        for (size_t i = 0; i < v.as.list->length; i++) { if (i) fputs(", ", out); write_value(out, dl_list_at(v.as.list, i), true); }
        fputc(']', out);
        break;
    case DL_TABLE:
        fputc('{', out);
        for (size_t i = 0; i < v.as.table->length; i++) {
            if (i) fputs(", ", out);
            write_value(out, dl_of_text(v.as.table->keys[i]), true);
            fputs(": ", out);
            write_value(out, v.as.table->values[i], true);
        }
        fputc('}', out);
        break;
    default: if (inside) fputs("nothing", out);
    }
}
dl_text dl_shown(dl_value v) {
    if (v.tag == DL_TEXT) { dl_keep(v); return v.as.text; }
    /* a number needs no stream */
    if (v.tag == DL_INT || v.tag == DL_FLOAT) {
        char s[NUMBER_ROOM];
        return dl_text_new(s, v.tag == DL_INT ? (size_t)snprintf(s, sizeof s, "%lld", (long long)v.as.i) : number_text(s, v.as.f));
    }
    char *data = NULL;
    size_t length = 0;
    FILE *out = open_memstream(&data, &length);
    if (!out) dl_error(NULL, "out of memory");
    write_value(out, v, false);
    if (fclose(out)) dl_error(NULL, "out of memory");
    dl_text t = dl_text_new(data, length);
    free(data);
    return t;
}
void dl_print(dl_value v) {
    write_value(stdout, v, false);
    if (putchar('\n') == EOF) exit(1);
}
void dl_result(dl_value v) { if (v.tag > DL_NOTHING) dl_print(v); }

static void *thread(void *program) { ((void (*)(void))program)(); return NULL; }
int dl_run(void (*program)(void)) {
    pthread_attr_t attributes;
    pthread_t t; /* a stack with room for the deepest calls allowed */
    if (pthread_attr_init(&attributes) || pthread_attr_setstacksize(&attributes, (size_t)1 << 28) || pthread_create(&t, &attributes, thread, (void *)program) || pthread_join(t, NULL))
        dl_error(NULL, "the program could not start");
    flush();
    if (getenv("DEFLANG_COUNT_OBJECTS")) fprintf(stderr, "objects left: %ld\n", dl_live);
    return 0;
}

int64_t dl_times(dl_value v, const dl_site *where) {
    if (v.tag == DL_FLOAT && v.as.f == (double)(int64_t)v.as.f) v = dl_int((int64_t)v.as.f);
    if (v.tag != DL_INT) dl_error(where, "repeat needs a whole number of times");
    return v.as.i;
}
