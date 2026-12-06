/* Loading: `use`, and the words libraries define. A word defined earlier is looser:
 * a line is split by it first. `beside` puts a word on the level of the one before. */
#include "deflang.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct { Program *program; const char *libraries; List loaded; int level; } Loading;

bool is_slot(const char *text, int *number) {
    if (text[0] != 'A' || text[1] < '0' || text[1] > '7' || text[2]) return false;
    if (number) *number = text[1] - '0';
    return true;
}
static bool starts(const char *text, const char *word, const char **rest) {
    size_t length = strlen(word);
    if (strncmp(text, word, length) || text[length] != ' ') return false;
    for (text += length; *text == ' ';) text++;
    *rest = text;
    return true;
}
static void add_pattern(Word *word, Line *line, const char *text) {
    Tokens *pattern = take(sizeof *pattern);
    *pattern = tokens_of(line, text);
    bool fixed = false, seen[8] = {0};
    for (int i = 0; i < pattern->length; i++) {
        Token *token = &pattern->at[i];
        int n;
        if (is_slot(token->text, &n)) {
            if (seen[n]) fail(line, "%s is there twice", token->text);
            seen[n] = true;
            if (n + 1 > word->takes) word->takes = n + 1;
            fixed |= token->kind == STRING; /* "A0" takes a written text only */
        } else fixed = true;
    }
    if (!fixed) fail(line, "a phrase needs a word of its own");
    for (int n = 0; n < word->takes; n++)
        if (!seen[n]) fail(line, "A%d is missing from the phrase", n);
    push(&word->patterns, pattern);
}

static void read_versions(Word *word) {
    static const char *kinds[] = {"value", "int", "float", "text", "list", "table", "range", "bool", "nothing"};
    for (size_t i = 0; i < word->line->below.length; i++) {
        Line *line = word->line->below.at[i];
        Tokens tokens = tokens_of(line, line->text);
        if (!tokens.length || strcmp(tokens.at[0].text, "given")) fail(line, "a C body is made of `given` lines");
        Version *version = take(sizeof *version);
        version->line = line;
        int t = 1, taken = 0;
        while (t < tokens.length && strcmp(tokens.at[t].text, "gives")) {
            const char *kind = tokens.at[t++].text;
            if (!strcmp(kind, ",")) continue;
            if (!strcmp(kind, "nothing") && !word->takes) continue;
            bool known = false;
            for (int k = 0; k < 6; k++) known |= !strcmp(kind, kinds[k]);
            if (!known || taken >= word->takes) fail(line, "`given` lists one kind for each of A0, A1, ...");
            version->given[taken++] = kind;
        }
        if (taken != word->takes) fail(line, "`given` lists one kind for each of A0, A1, ...");
        for (; t < tokens.length; t += 2) { /* gives KIND, or gives KIND or KIND ... */
            if (t + 1 >= tokens.length || (version->gives && strcmp(tokens.at[t].text, "or"))) fail(line, "`gives` names a kind, or kinds with `or` between");
            const char *found = NULL;
            for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++)
                if (!strcmp(tokens.at[t + 1].text, kinds[k])) found = kinds[k];
            if (!found) fail(line, "unknown kind %s", tokens.at[t + 1].text);
            push(&version->among, (void *)found);
            version->gives = version->among.length > 1 ? "value" : found;
        }
        if (version->gives && !strcmp(version->gives, "nothing")) version->gives = NULL;
        push(&word->versions, version);
    }
    if (!word->versions.length) fail(word->line, "a C body needs a `given` line");
}

static void load_file(Loading *loading, const char *path, bool is_program);
static void use(Loading *loading, Line *line, const char *name) {
    const char *slash = strrchr(line->file, '/');
    const char *here = slash ? copy(line->file, slash - line->file) : ".";
    const char *places[] = {here, loading->libraries};
    for (int i = 0; i < 2; i++) {
        const char *path = form("%s/%s.def", places[i], name);
        if (strcmp(path, line->file) && !access(path, R_OK)) {
            load_file(loading, path, false);
            return;
        }
    }
    fail(line, "there is no library %s", name);
}

static void load_file(Loading *loading, const char *path, bool is_program) {
    for (size_t i = 0; i < loading->loaded.length; i++)
        if (!strcmp(loading->loaded.at[i], path)) return;
    push(&loading->loaded, (void *)path);
    List lines = read_file(path);
    Word *open = NULL; /* phrases waiting for the body they share */
    for (size_t i = 0; i < lines.length; i++) {
        Line *line = lines.at[i];
        const char *text = line->text, *rest;
        bool beside = false, naming = false;
        for (;;) {
            if (starts(text, "beside", &rest)) beside = true;
            else if (starts(text, "naming", &rest)) naming = true;
            else break;
            text = rest;
        }
        Does does;
        if (starts(text, "def", &rest)) does = DEF;
        else if (starts(text, "ccode", &rest)) does = CCODE;
        else if (starts(text, "kernel", &rest)) {
            if (starts(rest, "set", &rest)) does = SET;
            else if (starts(rest, "choose", &rest)) does = CHOOSE;
            else if (starts(rest, "each", &rest)) does = EACH;
            else if (starts(rest, "repeat", &rest)) does = REPEAT;
            else if (starts(rest, "while", &rest)) does = WHILE;
            else fail(line, "the kernel does set, choose, each, repeat and while");
        } else {
            if (beside || naming || open) fail(line, "a word was expected here");
            if (!strcmp(text, "cshared")) push(&loading->program->shared, line);
            else if (starts(text, "use", &rest)) use(loading, line, rest);
            else if (is_program) push(&loading->program->main, line);
            else fail(line, "a library holds words only");
            continue;
        }
        if (open && open->does != does) fail(line, "these phrases cannot share a body");
        Word *word = open;
        if (!word) {
            word = take(sizeof *word);
            word->does = does;
            word->level = beside && loading->program->words.length ? loading->level : ++loading->level;
            word->naming = naming;
        }
        add_pattern(word, line, rest);
        word->line = line;
        bool body = does == DEF || does == CCODE;
        if (body && !line->below.length) { open = word; continue; }
        if (!body && line->below.length) fail(line, "a kernel word has no body");
        open = NULL;
        if (does == CCODE) read_versions(word);
        word->number = loading->program->words.length;
        push(&loading->program->words, word);
    }
    if (open) fail(open->line, "this word has no body");
}

Program *load(const char *file, const char *libraries) {
    Loading loading = {take(sizeof(Program)), libraries, {0}, 0};
    loading.program->libraries = libraries;
    load_file(&loading, file, true);
    return loading.program;
}
