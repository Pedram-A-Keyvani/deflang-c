/* `deflang find QUERY`, and the "did you mean" of a line nothing reads: look through every phrase
 * of the program and of the libraries for the ones that say what the words ask for. */
#include "deflang.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Word *word;
    const char *phrase, *path;
    int number;
    bool in_scope;
    bool literal; /* a word of the query is a word of the phrase itself, written the same or nearly */
    double score;
} Hit;

static bool is_letter(unsigned char c) { return c == '_' || c >= 0x80 || isalnum(c); }

/* the words of a text, in lower case; a word in capitals is a place of a phrase, and is kept apart in `places` */
static List words_of(const char *text, List *places) {
    List words = {0};
    for (const char *s = text; *s;) {
        if (!is_letter((unsigned char)*s)) { s++; continue; }
        const char *start = s;
        bool capitals = true, letters = false;
        while (is_letter((unsigned char)*s)) {
            if (islower((unsigned char)*s)) capitals = false;
            if (isalpha((unsigned char)*s)) letters = true;
            s++;
        }
        char *word = copy(start, s - start);
        for (char *c = word; *c; c++) *c = (char)tolower((unsigned char)*c);
        bool place = places && capitals && letters && s - start > 1;
        push(place ? places : &words, word);
    }
    return words;
}

static bool is_stop(const char *word) {
    static const char *stops[] = {"the", "a", "an", "of", "to", "in", "is", "for", "and", "with", "by", "from", "on", "at", "as", "it", "its", "or"};
    for (size_t i = 0; i < sizeof stops / sizeof *stops; i++)
        if (!strcmp(word, stops[i])) return true;
    return false;
}

/* whether two words differ by one letter more, less or other, or swapped */
static bool near(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if ((la > lb ? la : lb) < 4 || la > lb + 1 || lb > la + 1) return false;
    size_t i = 0;
    while (a[i] && a[i] == b[i]) i++;
    if (!a[i] && !b[i]) return true;
    if (la == lb) {
        if (!strcmp(a + i + 1, b + i + 1)) return true;
        return a[i + 1] && a[i] == b[i + 1] && a[i + 1] == b[i] && !strcmp(a + i + 2, b + i + 2);
    }
    return la > lb ? !strcmp(a + i + 1, b + i) : !strcmp(a + i, b + i + 1);
}

/* how well a word of the query is a word of a phrase: 1 the same, 0.7 the same but for a plural or a slip */
static double likeness(const char *query, const char *word) {
    if (!strcmp(query, word)) return 1;
    size_t lq = strlen(query), lw = strlen(word);
    if ((lq == lw + 1 && query[lq - 1] == 's' && !strncmp(query, word, lw)) || (lw == lq + 1 && word[lw - 1] == 's' && !strncmp(query, word, lq))) return 0.9;
    return near(query, word) ? 0.7 : 0;
}

/* the comment lines over a header, without their slashes */
typedef struct { const char *path; List lines; } Cached;
static List cached;
static const List *file_lines(const char *path) {
    for (size_t i = 0; i < cached.length; i++)
        if (!strcmp(((Cached *)cached.at[i])->path, path)) return &((Cached *)cached.at[i])->lines;
    Cached *file = take(sizeof *file);
    file->path = path;
    FILE *in = fopen(path, "rb");
    char *buffer = NULL;
    size_t room = 0;
    ssize_t got;
    while (in && (got = getline(&buffer, &room, in)) >= 0) {
        while (got && strchr("\r\n", buffer[got - 1])) got--;
        push(&file->lines, copy(buffer, got));
    }
    if (in) fclose(in);
    free(buffer);
    push(&cached, file);
    return &file->lines;
}
static List comment_over(const Line *header) {
    const List *lines = file_lines(header->source->path);
    List comment = {0};
    for (int n = header->number - 2; n >= 0 && (size_t)n < lines->length; n--) {
        const char *text = lines->at[n];
        while (*text == ' ') text++;
        if (strncmp(text, "//", 2)) break;
        text += 2;
        if (*text == ' ') text++;
        List shifted = {0};
        push(&shifted, (void *)text);
        for (size_t i = 0; i < comment.length; i++) push(&shifted, comment.at[i]);
        comment = shifted;
    }
    return comment;
}

static const char *real(const char *path) {
    char *whole = realpath(path, NULL);
    return whole ? whole : path;
}
static const char *key_of(const Word *word, size_t k) {
    const Line *header = word->headers.at[k];
    return form("%s:%d", real(header->source->path), header->number);
}
static bool has(const List *keys, const char *key) {
    for (size_t i = 0; i < keys->length; i++)
        if (!strcmp(keys->at[i], key)) return true;
    return false;
}

static void collect(List *hits, List *keys, Program *program, bool in_scope, const Line *asking) {
    for (size_t i = 0; i < program->words.length; i++) {
        const Word *word = program->words.at[i];
        if (asking && !sees(asking, word)) continue;
        for (size_t k = 0; k < word->patterns.length; k++) {
            const char *key = key_of(word, k);
            if (has(keys, key)) continue;
            push(keys, (void *)key);
            Hit *hit = take(sizeof *hit);
            const Line *header = word->headers.at[k];
            *hit = (Hit){word, phrase_text(word, k), header->source->path, header->number, in_scope, false, 0};
            push(hits, hit);
        }
    }
}

/* how many phrases have the word as one of their own words */
static int frequency(const List *hits, const char *word) {
    int count = 0;
    for (size_t i = 0; i < hits->length; i++) {
        List places = {0}, words = words_of(((Hit *)hits->at[i])->phrase, &places);
        for (size_t w = 0; w < words.length; w++)
            if (!strcmp(words.at[w], word)) { count++; break; }
    }
    return count;
}

static void score(List *hits, const List *query) {
    int *common = take((query->length + 1) * sizeof *common);
    for (size_t q = 0; q < query->length; q++) common[q] = frequency(hits, query->at[q]);
    for (size_t i = 0; i < hits->length; i++) {
        Hit *hit = hits->at[i];
        List places = {0}, words = words_of(hit->phrase, &places);
        List comment = comment_over(hit->word->headers.at[0]);
        List said = {0};
        for (size_t c = 0; c < comment.length; c++) {
            List more = words_of(comment.at[c], NULL);
            for (size_t m = 0; m < more.length; m++) push(&said, more.at[m]);
        }
        for (size_t q = 0; q < query->length; q++) {
            const char *wanted = query->at[q];
            double best = 0, rare = 1 / (1.0 + 0.25 * common[q]);
            for (size_t w = 0; w < words.length; w++) {
                double like = likeness(wanted, words.at[w]);
                if (like > 0) hit->literal = true;
                if (like > best) best = like;
            }
            if (best > 0) { hit->score += best * (0.4 + rare); continue; }
            for (size_t p = 0; p < places.length; p++)
                if (likeness(wanted, places.at[p]) > 0) best = 0.3;
            for (size_t c = 0; !best && c < said.length; c++)
                if (likeness(wanted, said.at[c]) >= 0.9) best = 0.25;
            hit->score += best;
        }
        if (hit->in_scope) hit->score *= 1.01; /* what the file can write already comes first */
    }
}

static int by_score(const void *a, const void *b) {
    const Hit *x = *(Hit *const *)a, *y = *(Hit *const *)b;
    if (x->score != y->score) return x->score < y->score ? 1 : -1;
    size_t lx = strlen(x->phrase), ly = strlen(y->phrase);
    return lx != ly ? (lx < ly ? -1 : 1) : strcmp(x->phrase, y->phrase);
}

static const char *file_of(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* the best hits of the program's own words and the libraries': at most `most`, those that say something */
static List best(Program *program, const Line *asking, const List *query, bool literal_only, size_t most) {
    List hits = {0}, keys = {0}, chosen = {0};
    collect(&hits, &keys, program, true, asking);
    collect(&hits, &keys, load_all(), false, NULL);
    score(&hits, query);
    qsort(hits.at, hits.length, sizeof *hits.at, by_score);
    for (size_t i = 0; i < hits.length && chosen.length < most; i++) {
        const Hit *hit = hits.at[i];
        if (hit->score > 0 && (!literal_only || hit->literal)) push(&chosen, hits.at[i]);
    }
    return chosen;
}

static void show_hit(Text *out, const Hit *hit, const char *from, bool details) {
    const char *home = hit->in_scope ? "" : form("  use %s", use_name(from, hit->path));
    add(out, "%-40s %s:%d%s\n", hit->phrase, file_of(hit->path), hit->number, home);
    if (!details) return;
    List comment = comment_over(hit->word->headers.at[0]);
    size_t example = comment.length;
    for (size_t i = 0; i < comment.length; i++)
        if (!strncmp(comment.at[i], "Example:", 8)) { example = i; break; }
    if (example) {
        add(out, "    ");
        for (size_t i = 0; i < example; i++) add(out, "%s%s", i ? " " : "", (char *)comment.at[i]);
        add(out, "\n");
    }
    for (size_t i = example; i < comment.length; i++) add(out, "    %s\n", (char *)comment.at[i]);
    if (hit->word->reads == BODY_VERSIONS)
        for (size_t v = 0; v < hit->word->versions.length && v < 3; v++) add(out, "    %s\n", ((Version *)hit->word->versions.at[v])->line->text);
}

void find_words(Program *program, const char *text) {
    List query = {0}, all = words_of(text, NULL);
    for (size_t i = 0; i < all.length; i++)
        if (!is_stop(all.at[i])) push(&query, all.at[i]);
    if (!query.length) query = all;
    if (!query.length) fail(NULL, "find needs words to look for: deflang find \"add to a list\"");
    Line asking = {0};
    asking.source = program->top;
    List chosen = best(program, &asking, &query, false, 8);
    if (!chosen.length) {
        printf("no phrase says anything like \"%s\"\n", text);
        return;
    }
    Text out = {0};
    for (size_t i = 0; i < chosen.length; i++) show_hit(&out, chosen.at[i], program->top->path, true);
    fputs(out.at, stdout);
}

const char *suggest(Program *program, const Line *line) {
    List query = {0}, all = words_of(line->text, NULL);
    Line asking = *line;
    for (size_t i = 0; i < all.length; i++) {
        bool known = is_stop(all.at[i]);
        for (size_t w = 0; w < program->words.length && !known; w++) {
            const Word *word = program->words.at[w];
            if (!sees(&asking, word)) continue;
            for (size_t k = 0; k < word->patterns.length && !known; k++) {
                List places = {0}, words = words_of(phrase_text(word, k), &places);
                for (size_t p = 0; p < words.length; p++) known |= !strcmp(words.at[p], all.at[i]); /* read already: not what is wrong */
            }
        }
        if (!known && !strchr(all.at[i], '_') && !isdigit((unsigned char)*(char *)all.at[i])) push(&query, all.at[i]);
    }
    if (!query.length) return "";
    List chosen = best(program, &asking, &query, true, 3);
    if (!chosen.length) return "";
    Text out = {0};
    add(&out, "    did you mean one of these? (`deflang find \"...\"` looks for more)\n");
    for (size_t i = 0; i < chosen.length; i++) {
        add(&out, "      ");
        show_hit(&out, chosen.at[i], line->file, false);
    }
    return out.at;
}

/* `deflang index`: every phrase of every library, a line each, grouped by the `use` that brings it */
void index_words(Program *program) {
    Program *all = load_all();
    const char *from = program->top->path, *group = NULL;
    Text out = {0};
    add(&out, "# Phrases\n\nEvery phrase the libraries give, by the `use` line that brings it. A place in capitals\n(`ITEM`) takes a value; `e.g.` shows a phrase at work and what it gives.\n");
    for (size_t i = 0; i < all->words.length; i++) {
        const Word *word = all->words.at[i];
        for (size_t k = 0; k < word->patterns.length; k++) {
            const Line *header = word->headers.at[k];
            const char *use = form("use %s", use_name(from, header->source->path));
            if (!group || strcmp(group, use)) add(&out, "\n## `%s`\n\n", use);
            group = use;
            List comment = comment_over(header);
            size_t example = comment.length;
            for (size_t c = 0; c < comment.length; c++)
                if (!strncmp(comment.at[c], "Example:", 8)) { example = c; break; }
            add(&out, "- `%s`", phrase_text(word, k));
            Text summary = {0};
            for (size_t c = 0; c < example; c++) add(&summary, "%s%s", c ? " " : "", (char *)comment.at[c]);
            if (summary.length) { /* its first sentence */
                char *stop = strstr(summary.at, ". ");
                if (stop) stop[1] = 0;
                add(&out, " — %s", summary.at);
            }
            if (example < comment.length) {
                const char *shown = (char *)comment.at[example] + 8;
                while (*shown == ' ') shown++;
                add(&out, "\n  e.g. `%s`", shown);
                if (example + 1 < comment.length) add(&out, " %s", (char *)comment.at[example + 1] + strspn(comment.at[example + 1], " "));
            }
            add(&out, "\n");
        }
    }
    fputs(out.at, stdout);
}
