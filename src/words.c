/* Loading: `use`, and the words libraries define. The kernel reads `use` and the four words that
 * declare an entry (`language`, `modifier`, `statement`, `flag`); every other word of a line is an
 * entry some library declared, and what it does is the C of its hooks. A word defined earlier is
 * looser: a line is split by it first. */
#include "deflang.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* One hook: C that is compiled when first needed, together with the others not yet compiled. */
typedef struct { Line *code; int id; HookFunction function; } Slot;
typedef struct {
    const char *kind, *name; /* `language`, `modifier`, `statement` or `flag`; one or more words */
    Tokens words;            /* how a statement or flag is written: its name, or its `words` */
    Slot *define, *body, *line;
} Entry;
#define LEVELS 1000
typedef struct { Program *program; const char *libraries; List loaded; int level; List entries, pending; int slots; Word *last; /* the word defined last */ } Loading;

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
    int kept = 0; /* `( A1 as written )` is the slot A1, taken as written */
    for (int i = 0; i < pattern->length; i++) {
        Token *at = &pattern->at[i];
        int n;
        if (i + 4 < pattern->length && !strcmp(at[0].text, "(") && is_slot(at[1].text, &n) && !strcmp(at[2].text, "as") && !strcmp(at[3].text, "written") && !strcmp(at[4].text, ")")) {
            word->written |= 1u << n;
            pattern->at[kept++] = at[1];
            i += 4;
        } else pattern->at[kept++] = *at;
    }
    pattern->length = kept;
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


/* ---- copies of a line with a name written as a value (for the hooks of flags) */
static bool is_name_char(char c) { return c == '_' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static const char *replaced(const char *text, const char *name, const char *value) {
    Text out = {0};
    size_t n = strlen(name);
    for (const char *s = text; *s;) {
        bool whole = !strncmp(s, name, n) && (s == text || !is_name_char(s[-1])) && !is_name_char(s[n]);
        if (whole) add(&out, "%s", value), s += n;
        else add(&out, "%c", *s++);
    }
    return out.at ? out.at : "";
}
static Line *with_value(const Line *line, size_t skip, const char *name, const char *value) {
    Line *copy = take(sizeof *copy);
    *copy = *line;
    copy->text = replaced(line->text, name, value);
    copy->below = (List){0};
    for (size_t i = skip; i < line->below.length; i++) push(&copy->below, with_value(line->below.at[i], 0, name, value));
    return copy;
}
Line *hook_substitute(const Line *line, size_t skip, const char *name, const char *value) { return with_value(line, skip, name, value); }

/* ---- hooks: their C is written out, compiled together, and found by name */
static void flatten(Text *out, const List *lines) {
    for (size_t i = 0; i < lines->length; i++) {
        const Line *line = lines->at[i];
        add(out, "#line %d \"%s\"\n%*s%s\n", line->number, line->file, line->indent, "", line->text);
        flatten(out, &line->below);
    }
}
static void build_pending(Loading *loading) {
    Text source = {0};
    add(&source, "#include \"deflang.h\"\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n");
    for (size_t i = 0; i < loading->pending.length; i++) {
        Slot *slot = loading->pending.at[i];
        add(&source, "void hook_%d(Hook *self) {\n", slot->id);
        flatten(&source, &slot->code->below);
        add(&source, "}\n");
    }
    void *plugin = plugin_open(source.at);
    for (size_t i = 0; i < loading->pending.length; i++) {
        Slot *slot = loading->pending.at[i];
        slot->function = plugin_function(plugin, form("hook_%d", slot->id));
        if (!slot->function) fail(slot->code, "the hook did not compile");
    }
    loading->pending = (List){0};
}
static void run(Loading *loading, Slot *slot, Hook *hook) {
    if (!slot) return;
    if (!slot->function) build_pending(loading);
    slot->function(hook);
}

/* ---- the entries a library declares */
static bool is_in_c(Line *line, const char *rest) {
    if (strcmp(rest, "c")) fail(line, "a hook is written in c");
    return true;
}
static Slot *slot_of(Loading *loading, Line *line) {
    Slot *slot = take(sizeof *slot);
    slot->code = line;
    slot->id = loading->slots++;
    if (!line->below.length) fail(line, "a hook needs its C below it");
    push(&loading->pending, slot);
    return slot;
}
static void declare(Loading *loading, Line *line, const char *kind, const char *name) {
    Entry *entry = take(sizeof *entry);
    entry->kind = kind, entry->name = name;
    Line named = *line;
    entry->words = tokens_of(&named, name);
    for (size_t i = 0; i < line->below.length; i++) {
        Line *field = line->below.at[i];
        const char *rest;
        bool word = !strcmp(kind, "statement") || !strcmp(kind, "flag");
        if (starts(field->text, "words", &rest)) {
            if (!word) fail(field, "only a statement or a flag is written with `words`");
            entry->words = tokens_of(field, rest);
        } else if (starts(field->text, "on define in", &rest) && is_in_c(field, rest)) {
            if (word && !strcmp(kind, "statement")) fail(field, "a statement has `on line`");
            entry->define = slot_of(loading, field);
        } else if (starts(field->text, "on body in", &rest) && is_in_c(field, rest)) {
            if (strcmp(kind, "language")) fail(field, "only a language reads a body");
            entry->body = slot_of(loading, field);
        } else if (starts(field->text, "on line in", &rest) && is_in_c(field, rest)) {
            if (strcmp(kind, "statement")) fail(field, "only a statement has `on line`");
            entry->line = slot_of(loading, field);
        } else fail(field, "an entry has `words` and hooks: `on define in c`, `on body in c` or `on line in c`");
    }
    if (!strcmp(kind, "statement") && !entry->line) fail(line, "a statement needs `on line in c`");
    push(&loading->entries, entry);
}
static bool declared(Loading *loading, Line *line) {
    static const char *kinds[] = {"language", "modifier", "statement", "flag"};
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        const char *rest;
        if (!starts(line->text, kinds[k], &rest)) continue;
        declare(loading, line, kinds[k], rest);
        return true;
    }
    return false;
}

/* the entry of a kind that the text starts with, the longest name first; `rest` is what follows */
static Entry *entry_of(Loading *loading, const char *kind, const char *text, const char **rest) {
    Entry *found = NULL;
    for (size_t i = 0; i < loading->entries.length; i++) {
        Entry *entry = loading->entries.at[i];
        const char *after;
        if (!strcmp(entry->kind, kind) && starts(text, entry->name, &after) && (!found || strlen(entry->name) > strlen(found->name))) found = entry, *rest = after;
    }
    return found;
}
/* the tokens are the words of a statement or flag, its slots taking the words in their places */
static bool written_as(const Tokens *pattern, const Tokens *tokens, const char **args) {
    int t = 0;
    for (int p = 0; p < pattern->length; p++) {
        int n;
        if (is_slot(pattern->at[p].text, &n)) {
            if (t >= tokens->length) return false;
            if (p + 1 < pattern->length) args[n] = tokens->at[t++].text;
            else {
                Text all = {0};
                for (; t < tokens->length; t++) add(&all, "%s%s", all.length ? " " : "", tokens->at[t].text);
                args[n] = all.at;
            }
        } else {
            if (t >= tokens->length || strcmp(tokens->at[t].text, pattern->at[p].text)) return false;
            t++;
        }
    }
    return t == tokens->length;
}
static Entry *written_by(Loading *loading, const char *kind, Line *line, Hook *hook) {
    Tokens tokens = tokens_of(line, line->text);
    for (size_t i = 0; i < loading->entries.length; i++) {
        Entry *entry = loading->entries.at[i];
        if (!strcmp(entry->kind, kind) && entry->words.length && written_as(&entry->words, &tokens, hook->args)) return entry;
        memset(hook->args, 0, sizeof hook->args);
    }
    return NULL;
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

static List spliced(List lines, size_t at, List with) {
    List out = {0};
    for (size_t i = 0; i < at; i++) push(&out, lines.at[i]);
    for (size_t i = 0; i < with.length; i++) push(&out, with.at[i]);
    for (size_t i = at + 1; i < lines.length; i++) push(&out, lines.at[i]);
    return out;
}

/* A def-lang word `W... (A0 as written)` that speaks of `self` is a modifier: in front of a
 * definition, it runs while compiling, with A0 the table of what is being made. */
static Word *modifier_word(Program *program, const char *text, const char **rest) {
    for (size_t i = 0; i < program->words.length; i++) {
        Word *word = program->words.at[i];
        if (word->does != DEF || word->takes != 1 || word->written != 1) continue;
        Tokens *pattern = word->patterns.at[0];
        if (pattern->length < 2 || strcmp(pattern->at[pattern->length - 1].text, "A0")) continue;
        const char *at = text;
        int p = 0;
        while (p < pattern->length - 1 && starts(at, pattern->at[p].text, &at)) p++;
        if (p == pattern->length - 1) { *rest = at; return word; }
    }
    return NULL;
}
static void run_modifier(Program *program, Word *modifier, Word *word, Word *before, Line *where) {
    List lines = {0};
    push(&lines, line_of(where, "self[\"last word\"] is a new table"));
    push(&lines, line_of(where, form("self[\"last word\"][\"level\"] is %d", before ? before->level : word->level)));
    push(&lines, line_of(where, "definition is a new table"));
    push(&lines, line_of(where, form("definition[\"level\"] is %d", word->level)));
    push(&lines, line_of(where, form("definition[\"naming\"] is %s", word->naming ? "true" : "false")));
    for (size_t i = 0; i < modifier->line->below.length; i++) push(&lines, hook_substitute(modifier->line->below.at[i], 0, "A0", "definition"));
    push(&lines, line_of(where, "say definition[\"level\"]"));
    push(&lines, line_of(where, "say definition[\"naming\"]"));
    const char *said = compile_time(program, where, lines);
    /* the last two lines said: what the body said itself is before them */
    const char *end = said + strlen(said), *second = end, *first;
    for (int newlines = 0; second > said && !(second[-1] == '\n' && ++newlines == 2);) second--;
    first = second > said ? second - 1 : said;
    while (first > said && first[-1] != '\n') first--;
    if (sscanf(first, "%d", &word->level) != 1) fail(where, "a modifier left no level");
    word->naming = !strncmp(second, "True", 4);
}

static void load_file(Loading *loading, const char *path, bool is_program) {
    for (size_t i = 0; i < loading->loaded.length; i++)
        if (!strcmp(loading->loaded.at[i], path)) return;
    push(&loading->loaded, (void *)path);
    List lines = read_file(path);
    Word *open = NULL; /* phrases waiting for the body they share */
    Entry *open_language = NULL;
    Program *program = loading->program;
    for (size_t i = 0; i < lines.length; i++) {
        Line *line = lines.at[i];
        const char *text = line->text, *rest;
        if (declared(loading, line)) { if (open) fail(open->line, "this word has no body"); continue; }
        if (!strncmp(line->text, "self[", 5)) { push(&loading->program->self_lines, line); continue; }
        List modifiers = {0}, in_words = {0};
        for (;;) {
            Entry *modifier = entry_of(loading, "modifier", text, &rest);
            Word *spoken = modifier ? NULL : modifier_word(loading->program, text, &rest);
            const char *after;
            if (modifier) push(&modifiers, modifier);
            else if (spoken && entry_of(loading, "language", rest, &after)) push(&in_words, spoken);
            else break;
            text = rest;
        }
        Entry *language = entry_of(loading, "language", text, &rest);
        Hook hook = {program, line, NULL, loading->last, NULL, {0}, {0}, is_program};
        if (!language) {
            if (modifiers.length || in_words.length || open) fail(line, "a word was expected here");
            Entry *statement = written_by(loading, "statement", line, &hook);
            if (statement) {
                run(loading, statement->line, &hook);
                if (hook.replace.length) { lines = spliced(lines, i, hook.replace), i--; }
            } else if (starts(text, "use", &rest)) use(loading, line, rest);
            else if (is_program) push(&program->main, line);
            else fail(line, "a library holds words only");
            continue;
        }
        Word *word = open;
        if (open) {
            if (open_language != language) fail(line, "these phrases cannot share a body");
        } else {
            word = take(sizeof *word);
            word->level = loading->level + LEVELS; /* room below it for looser ones */
            hook.word = word, hook.phrase = rest;
            run(loading, language->define, &hook);
            for (size_t m = 0; m < modifiers.length; m++) run(loading, ((Entry *)modifiers.at[m])->define, &hook);
            Line *first = line->below.length ? line->below.at[0] : NULL;
            Hook flagged = hook;
            Entry *flag = first ? written_by(loading, "flag", first, &flagged) : NULL;
            if (flag) {
                hook = flagged;
                hook.line = line;
                run(loading, flag->define, &hook);
                for (size_t k = 1; k < line->below.length; k++) line->below.at[k - 1] = line->below.at[k];
                line->below.length--; /* the flag's line is used up */
                if (hook.replace.length) { lines = spliced(lines, i, hook.replace), i--; continue; }
            }
            for (size_t m = 0; m < in_words.length; m++) run_modifier(program, in_words.at[m], word, hook.before, line);
            if (word->level > loading->level) loading->level = word->level;
            rest = hook.phrase;
            open_language = language;
        }
        add_pattern(word, line, rest);
        word->line = line;
        bool body = word->reads != BODY_NONE;
        if (body && !line->below.length) { open = word; continue; }
        if (!body && line->below.length) fail(line, "a word of the kernel has no body");
        open = NULL;
        hook.word = word, hook.line = line;
        if (body) run(loading, language->body, &hook);
        word->number = program->words.length;
        push(&program->words, word);
        /* the words are kept loosest first: a looser one goes before those tighter than it */
        for (size_t at = program->words.length - 1; at && ((Word *)program->words.at[at - 1])->level > word->level; at--)
            program->words.at[at] = program->words.at[at - 1], program->words.at[at - 1] = word;
        loading->last = word;
    }
    if (open) fail(open->line, "this word has no body");
}

Program *load(const char *file, const char *libraries) {
    Loading loading = {take(sizeof(Program)), libraries, {0}, 0, {0}, {0}, 0, NULL};
    loading.program->libraries = libraries;
    load_file(&loading, file, true);
    return loading.program;
}
