/* `deflang check PROGRAM`: what could be cleaner in the words the program defines itself (not
 * those of its packages). A word is either vocabulary, said again and again, or a step of the job,
 * said once to name what happens; each is short. It reports
 *   - a word nothing uses (lines run while compiling count too);
 *   - a word used once that takes many things: a step carrying the state of the job around;
 *   - a phrase of many words;
 *   - lines that come again, in the same order, in two places: a word not written yet.
 * Each finding is a line `FILE:LINE: what`; the exit status is 1 when there is one. */
#include "deflang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MOST_PLACES_ONCE = 2, /* a word used once that takes more than this carries state around */
    MOST_WORDS = 6,       /* a phrase of more words than this is hard to say */
    FEWEST_LINES = 2,     /* lines that come again this many in a row or more */
};

typedef struct { const char *file; int line; const char *what; } Finding;
static List findings; /* of Finding */
static void found(const Line *line, const char *what) {
    Finding *f = take(sizeof *f);
    *f = (Finding){line->file, line->number, what};
    push(&findings, f);
}
static int by_place(const void *a, const void *b) {
    const Finding *x = *(Finding *const *)a, *y = *(Finding *const *)b;
    int c = strcmp(x->file, y->file);
    return c ? c : x->line - y->line;
}

static bool own(const Line *line) { return line && line->source && !in_package(line->source->path); }
static const char *phrase(const Word *word, const Tokens *pattern) {
    Text said = {0};
    for (int t = 0, n; t < pattern->length; t++)
        add(&said, "%s%s", t ? " " : "", is_slot(pattern->at[t].text, &n) && word->names[n] ? word->names[n] : pattern->at[t].text);
    return said.at;
}

/* ---- how often each word is used, by its number; a word made for one use counts for its own */
static int *uses;
static void count_node(const Program *program, const Node *node) {
    if (!node) return;
    if (node->word && node->word->number >= 0 && (size_t)node->word->number < program->words.length) uses[node->word->number]++;
    for (int i = 0; i < node->length; i++) count_node(program, node->at[i]);
}
static void count_lines(const Program *program, const List *statements) {
    for (size_t i = 0; i < statements->length; i++) {
        const Statement *statement = statements->at[i];
        count_node(program, statement->node);
        count_lines(program, &statement->block);
        if (statement->node) count_lines(program, &statement->node->block);
    }
}
/* the uses in MAIN and in every body that has been read: all of them here, and while compiling
 * only those the lines came to */
void count_uses(const Program *program, const Body *main, int *counts) {
    uses = counts;
    count_lines(program, &main->lines);
    for (size_t i = 0; i < program->words.length + program->made.length; i++) {
        const Word *word = i < program->words.length ? program->words.at[i] : program->made.at[i - program->words.length];
        if (word->does == DEF && word->body) count_lines(program, &word->body->lines);
    }
}

/* ---- lines that come again: each block of def-lang lines is a run of texts */
typedef struct { List lines; } Run; /* of Line */
static List runs; /* of Run */
static void runs_of(const List *lines) {
    Run *run = take(sizeof *run);
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        push(&run->lines, line);
        if (line->below.length) runs_of(&line->below);
    }
    if (run->lines.length >= FEWEST_LINES) push(&runs, run);
}
static const char *text_at(const Run *run, size_t i) { return ((Line *)run->lines.at[i])->text; }
/* how many lines from a[i] and b[j] are the same */
static size_t same(const Run *a, size_t i, const Run *b, size_t j) {
    size_t n = 0;
    while (i + n < a->lines.length && j + n < b->lines.length && (a != b || i + n < j) && !strcmp(text_at(a, i + n), text_at(b, j + n))) n++;
    return n;
}
static void repeated(void) {
    for (size_t r = 0; r < runs.length; r++) {
        const Run *a = runs.at[r];
        for (size_t i = 0; i < a->lines.length; i++) {
            for (size_t s = r; s < runs.length; s++) {
                const Run *b = runs.at[s];
                for (size_t j = s == r ? i + 1 : 0; j < b->lines.length; j++) {
                    size_t n = same(a, i, b, j);
                    if (n < FEWEST_LINES) continue;
                    /* only the longest: not the same lines one further on */
                    if (i > 0 && j > 0 && !strcmp(text_at(a, i - 1), text_at(b, j - 1)) && (a != b || i - 1 < j - 1)) continue;
                    const Line *first = a->lines.at[i], *again = b->lines.at[j];
                    const char *slash = strrchr(again->file, '/');
                    found(first, form("these %zu lines come again at %s:%d (`%s` ...): a word could say them once",
                                      n, slash ? slash + 1 : again->file, again->number, first->text));
                }
            }
        }
    }
}

int check_program(Program *program) {
    Body *main = read_all(program);
    count_uses(program, main, take((program->words.length + 1) * sizeof *uses));
    for (size_t i = 0; i < program->words.length; i++)
        if (((Word *)program->words.at[i])->used_while_compiling) uses[i]++;
    for (size_t i = 0; i < program->words.length; i++) {
        const Word *word = program->words.at[i];
        if ((word->does != DEF && word->does != CCODE) || !own(word->line)) continue;
        for (size_t k = 0; k < word->patterns.length; k++) {
            const Line *header = word->headers.at[k];
            const Tokens *pattern = word->patterns.at[k];
            const char *said = phrase(word, pattern);
            if (pattern->length > MOST_WORDS)
                found(header, form("`%s` has %d words: a shorter phrase is easier to say", said, pattern->length));
        }
        const char *said = phrase(word, word->patterns.at[0]);
        if (!uses[i]) found(word->line, form("`%s` is not used", said));
        else if (uses[i] == 1 && word->takes > MOST_PLACES_ONCE)
            found(word->line, form("`%s` is used once and takes %d things: give it one table of them, or let it do less", said, word->takes));
        if (word->does == DEF) runs_of(&word->line->below);
    }
    List top = {0};
    for (size_t i = 0; i < program->main.length; i++)
        if (own(program->main.at[i])) push(&top, program->main.at[i]);
    runs_of(&top);
    repeated();
    if (findings.length) qsort(findings.at, findings.length, sizeof *findings.at, by_place);
    for (size_t i = 0; i < findings.length; i++) {
        const Finding *f = findings.at[i];
        printf("%s:%d: %s\n", f->file, f->line, f->what);
    }
    printf("%zu finding%s\n", findings.length, findings.length == 1 ? "" : "s");
    return findings.length ? 1 : 0;
}
