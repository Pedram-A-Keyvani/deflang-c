/* Files become lines, indented lines go under the line above them, and a line
 * becomes tokens when someone reads it as def-lang. */
#include "deflang.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEEPEST 40
#define LONGEST 200 /* tokens in a line */

static const char *after; /* set by `note` */
void note(const char *text) { after = text; }

_Noreturn void fail(const Line *line, const char *format, ...) {
    if (line) fprintf(stderr, "%s, line %d: ", line->file, line->number);
    va_list rest; va_start(rest, format); vfprintf(stderr, format, rest); va_end(rest);
    if (line) fprintf(stderr, "\n    %s", line->text);
    if (after) fprintf(stderr, "\n%s", after);
    fputc('\n', stderr);
    exit(1);
}

List read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) fail(NULL, errno == ENOENT ? "there is no file or folder called %s here" : "cannot open %s: %s", path, strerror(errno));
    List top = {0};
    Line *open[DEEPEST];
    int depth = 0, number = 0;
    char *buffer = NULL;
    size_t room = 0;
    ssize_t got;
    while ((got = getline(&buffer, &room, file)) >= 0) {
        number++;
        while (got && strchr("\r\n \t", buffer[got - 1])) got--;
        if (memchr(buffer, 0, got)) fail(NULL, "%s, line %d: a zero byte", path, number);
        int indent = 0;
        while (indent < got && buffer[indent] == ' ') indent++;
        if (indent == got || !strncmp(buffer + indent, "//", 2)) continue;
        Line *line = take(sizeof *line);
        *line = (Line){path, copy(buffer + indent, got - indent), number, indent, {0}, NULL, false, NULL};
        if (buffer[indent] == '\t') fail(line, "indent with spaces");
        while (depth && open[depth - 1]->indent >= indent) depth--;
        List *beside = depth ? &open[depth - 1]->below : &top;
        if (beside->length ? ((Line *)beside->at[0])->indent != indent : !depth && indent) fail(line, "this indentation matches no line above");
        push(beside, line);
        if (depth == DEEPEST) fail(line, "indented too deeply");
        open[depth++] = line;
    }
    if (ferror(file)) fail(NULL, "cannot read %s", path);
    fclose(file);
    free(buffer);
    return top;
}

static bool in_word(unsigned char c) { return c == '_' || c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
static bool digit(char c) { return c >= '0' && c <= '9'; }

Tokens tokens_of(const Line *line, const char *text) {
    Tokens tokens = {take(LONGEST * sizeof(Token)), 0};
    for (const char *s = text; *s;) {
        if (*s == ' ' || *s == '\t') { s++; continue; }
        if (!strncmp(s, "//", 2)) break;
        const char *start = s;
        Kind kind = MARK;
        Token *last = tokens.length ? &tokens.at[tokens.length - 1] : NULL;
        bool value_before = last && (last->kind != MARK || !strcmp(last->text, ")") || !strcmp(last->text, "]"));
        if (*s == '"') {
            s = strchr(s + 1, '"');
            if (!s) fail(line, "a text without its closing quote");
            kind = STRING, s++;
        } else if (digit(*s) || (*s == '-' && digit(s[1]) && (!value_before || s[-1] == ' '))) {
            kind = NUMBER, s++;
            while (digit(*s) || (*s == '.' && digit(s[1]))) s++;
        } else if (in_word(*s)) {
            kind = WORD;
            while (in_word(*s) || ((*s == '\'' || *s == '-') && in_word(s[1]) && !digit(s[1]))) s++;
        } else if (strchr("<>=!+-*/%&|^~", *s)) {
            while (*s && strchr("<>=!+-*/%&|^~", *s) && strncmp(s, "//", 2)) s++;
        } else s++;
        if (tokens.length == LONGEST) fail(line, "the line is too long");
        const char *word = kind == STRING ? copy(start + 1, s - start - 2) : copy(start, s - start);
        tokens.at[tokens.length++] = (Token){kind, word, (int)(start - text), (int)(s - start)};
    }
    return tokens;
}
