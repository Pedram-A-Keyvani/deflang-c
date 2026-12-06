#include "deflang.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Noreturn void out_of_memory(void) { fputs("out of memory\n", stderr); exit(1); }
void *take(size_t size) {
    void *p = calloc(1, size ? size : 1);
    if (!p) out_of_memory();
    return p;
}
static void *grown(void *old, size_t length, size_t room, size_t each) {
    if (room > (size_t)-1 / each) out_of_memory();
    void *new = take(room * each);
    if (length) memcpy(new, old, length * each);
    return new; /* the old one stays: someone may still be reading it */
}
void push(List *list, void *item) {
    if (list->length == list->room) {
        list->room = list->room ? list->room * 2 : 8;
        list->at = grown(list->at, list->length, list->room, sizeof *list->at);
    }
    list->at[list->length++] = item;
}
static void add_list(Text *text, const char *format, va_list rest) {
    va_list again;
    va_copy(again, rest);
    int needed = vsnprintf(NULL, 0, format, again);
    va_end(again);
    if (needed < 0) out_of_memory();
    if (text->length + needed + 1 > text->room) {
        size_t room = text->room ? text->room : 64;
        while (room < text->length + needed + 1) room *= 2;
        text->at = grown(text->at, text->length, room, 1);
        text->room = room;
    }
    vsnprintf(text->at + text->length, needed + 1, format, rest);
    text->length += needed;
}
void add(Text *text, const char *format, ...) { va_list rest; va_start(rest, format); add_list(text, format, rest); va_end(rest); }
char *form(const char *format, ...) {
    Text text = {0};
    va_list rest; va_start(rest, format); add_list(&text, format, rest); va_end(rest);
    return text.at;
}
char *copy(const char *from, size_t length) {
    char *new = take(length + 1);
    memcpy(new, from, length);
    return new;
}
