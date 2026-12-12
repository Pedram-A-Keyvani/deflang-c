/* Loading: `use`, and the words libraries define. The kernel reads `use` and the four words that
 * declare an entry (`language`, `modifier`, `statement`, `flag`); every other word of a line is an
 * entry some library declared, and what it does is the C of its hooks. A word defined earlier is
 * looser: a line is split by it first. */
#include "deflang.h"
#include <stdio.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* One hook: C that is compiled when first needed, together with the others not yet compiled; or
 * def-lang, with `name` the table of the word being made (`hook define WORD`). */
typedef struct { Line *code; int id; HookFunction function; const char *name; const char **arguments; } Slot;
typedef struct {
    const char *kind, *name; /* `language`, `modifier`, `statement` or `flag`; one or more words */
    Tokens words;            /* how a statement or flag is written: its name, or its `words` */
    const char *arguments[8]; /* the names in capitals in its `words`, in order: what a hook calls each */
    Slot *define, *body, *line;
    Source *home;            /* the file that declared it: it reaches that file and those that use it */
} Entry;
typedef struct { Program *program; List loaded; List entries, pending; int slots; Word *last; /* the word defined last */ const char *app, *app_folder; } Loading;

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
#define LONGEST_PHRASE 64
static bool is_argument(Token token) {
    if ((token.kind != WORD && token.kind != STRING) || token.text[0] < 'A' || token.text[0] > 'Z') return false;
    for (const char *c = token.text; *c; c++)
        if (!(*c == '_' || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9'))) return false;
    return true;
}
static bool is_literal(const Word *word, const char *text) {
    for (size_t i = 0; i < word->literal.length; i++)
        if (!strcmp(word->literal.at[i], text)) return true;
    return false;
}
static void add_pattern(Word *word, Line *line, const char *text) {
    Tokens *pattern = take(sizeof *pattern);
    *pattern = tokens_of(line, text);
    /* `( X as written )` is the slot X, taken as written */
    bool written[LONGEST_PHRASE] = {0};
    int kept = 0;
    for (int i = 0; i < pattern->length; i++) {
        Token *at = &pattern->at[i];
        bool as_written = i + 4 < pattern->length && !strcmp(at[0].text, "(") && is_argument(at[1]) && !strcmp(at[2].text, "as") && !strcmp(at[3].text, "written") && !strcmp(at[4].text, ")");
        if (kept == LONGEST_PHRASE) fail(line, "the phrase is too long");
        written[kept] = as_written;
        if (as_written) i += 4;
        pattern->at[kept++] = at[as_written];
    }
    pattern->length = kept;
    /* Arguments are written in capitals. Where all are A0, A1, ..., the number says which is
     * which; with other names, they count from the left. */
    bool named = false;
    for (int i = 0; i < pattern->length; i++) named |= is_argument(pattern->at[i]) && !is_slot(pattern->at[i].text, NULL) && !is_literal(word, pattern->at[i].text);
    for (int i = 0; i < pattern->length; i++) {
        Token *token = &pattern->at[i];
        int n = 0;
        if (!is_argument(*token) || is_literal(word, token->text)) continue;
        if (!named) is_slot(token->text, &n), word->names[n] = token->text;
        else {
            while (n < 8 && word->names[n] && strcmp(word->names[n], token->text)) n++;
            if (n == 8) fail(line, "a phrase takes eight arguments at most");
            word->names[n] = token->text;
            token->text = form("A%d", n);
        }
        if (written[i]) word->written |= 1u << n;
    }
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
        if (!seen[n]) fail(line, "%s is missing from the phrase", word->names[n] ? word->names[n] : form("A%d", n));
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
static void run_def_hook(Loading *loading, Slot *slot, Hook *hook);
static void run(Loading *loading, Slot *slot, Hook *hook) {
    if (!slot) return;
    if (slot->name) { run_def_hook(loading, slot, hook); return; }
    if (!slot->function) build_pending(loading);
    slot->function(hook);
}

/* ---- the entries a library declares */
/* `hook MOMENT`, alone on its line, with its C below; or `hook define NAME`, with def-lang below */
static bool is_hook(Line *line, const char *moment, const char **name) {
    const char *rest, *hook = form("hook %s", moment);
    *name = NULL;
    if (!strcmp(line->text, hook)) return true;
    if (!starts(line->text, hook, &rest)) return false;
    Tokens said = tokens_of(line, rest);
    if (strcmp(moment, "body") && said.length == 1 && is_argument(said.at[0]) && !is_slot(rest, NULL)) { *name = rest; return true; }
    fail(line, "a hook line is `hook define`, `hook body` or `hook line` with its C below, or `hook define NAME` or `hook line NAME` with def-lang below");
}
static Slot *slot_of(Loading *loading, Line *line, const char *name, const char **arguments) {
    Slot *slot = take(sizeof *slot);
    slot->code = line, slot->name = name, slot->arguments = arguments;
    slot->id = loading->slots++;
    if (!line->below.length) fail(line, name ? "a hook needs its def-lang below it" : "a hook needs its C below it");
    if (!name) push(&loading->pending, slot);
    return slot;
}
static void declare(Loading *loading, Line *line, const char *kind, const char *name) {
    Entry *entry = take(sizeof *entry);
    entry->kind = kind, entry->name = name;
    entry->home = line->source;
    Line named = *line;
    entry->words = tokens_of(&named, name);
    for (size_t i = 0; i < line->below.length; i++) {
        Line *field = line->below.at[i];
        const char *rest, *name;
        bool word = !strcmp(kind, "statement") || !strcmp(kind, "flag");
        if (starts(field->text, "words", &rest)) {
            if (!word) fail(field, "only a statement or a flag is written with `words`");
            entry->words = tokens_of(field, rest);
            for (int t = 0, n = 0; t < entry->words.length; t++)
                if (is_argument(entry->words.at[t]) && entry->words.at[t].kind == WORD) {
                    if (n == 8) fail(field, "a pattern takes 8 names in capitals at most");
                    entry->arguments[n++] = entry->words.at[t].text;
                }
        } else if (is_hook(field, "define", &name)) {
            if (word && !strcmp(kind, "statement")) fail(field, "a statement has `hook line`");
            entry->define = slot_of(loading, field, name, entry->arguments);
        } else if (is_hook(field, "body", &name)) {
            if (strcmp(kind, "language")) fail(field, "only a language reads a body");
            entry->body = slot_of(loading, field, name, entry->arguments);
        } else if (is_hook(field, "line", &name)) {
            if (strcmp(kind, "statement")) fail(field, "only a statement has `hook line`");
            entry->line = slot_of(loading, field, name, entry->arguments);
        } else fail(field, "an entry has `words` and hooks: `hook define`, `hook body` or `hook line`");
    }
    if (!strcmp(kind, "statement") && !entry->line) fail(line, "a statement needs `hook line`");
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
static bool uses(const Source *from, const Source *home) {
    if (from == home) return true;
    for (size_t i = 0; from && i < from->uses.length; i++)
        if (from->uses.at[i] == home) return true;
    return false;
}
/* a NULL line asks among all entries, to say which file a line wants */
static bool reaches(const Entry *entry, const Line *line) {
    return !line || uses(line->source, entry->home) || (line->also && uses(line->also, entry->home));
}
/* what a file at `from` writes to `use` the file `path`: a file of its own package by its place in
 * the package (a folder gives its name), one of another package by that package's name first */
const char *use_name(const char *from, const char *path) {
    const Package *in = package_of(path), *where = package_of(from);
    const char *whole = realpath(path, NULL);
    if (!in || !whole) return copy(strrchr(path, '/') + 1, strlen(strrchr(path, '/') + 1) - 4);
    const char *inside = whole + strlen(in->folder) + 1, *slash = strchr(inside, '/');
    const char *name = slash ? copy(inside, slash - inside) : copy(inside, strlen(inside) - 4);
    if (in == where) return name;
    for (size_t i = 0; where && i < where->needs.length; i++)
        if (where->needs.at[i] == in) return form("%s/%s", (char *)where->names.at[i], name);
    return form("%s/%s", in->path, name);
}
static _Noreturn void unused(const Line *line, const Entry *entry) {
    fail(line, "cannot read this line without `use %s`", use_name(line->file, entry->home->path));
}

static Entry *entry_of(Loading *loading, const Line *line, const char *kind, const char *text, const char **rest) {
    Entry *found = NULL;
    for (size_t i = 0; i < loading->entries.length; i++) {
        Entry *entry = loading->entries.at[i];
        const char *after;
        size_t length = strlen(entry->name);
        bool flagged = !strcmp(kind, "language") && !strncmp(text, entry->name, length) && text[length] == '[';
        if (flagged) after = text + length;
        if (!strcmp(entry->kind, kind) && reaches(entry, line) && (flagged || starts(text, entry->name, &after)) && (!found || length > strlen(found->name))) found = entry, *rest = after;
    }
    return found;
}
/* the tokens are the words of a statement or flag, its slots taking the words in their places */
static bool is_named(Token token) { return token.kind == WORD && is_argument(token); }
static bool written_as(const Tokens *pattern, const Tokens *tokens, const char **args) {
    int t = 0;
    for (int p = 0, n = 0; p < pattern->length; p++) {
        if (is_named(pattern->at[p])) { /* a name in capitals takes the words up to the next word of the pattern */
            if (t >= tokens->length) return false;
            Text all = {0};
            const Token *until = p + 1 < pattern->length ? &pattern->at[p + 1] : NULL;
            do add(&all, "%s%s", all.length ? " " : "", tokens->at[t++].text);
            while (t < tokens->length && (!until || (!is_named(*until) && strcmp(tokens->at[t].text, until->text))));
            args[n++] = all.at;
        } else {
            if (t >= tokens->length || strcmp(tokens->at[t].text, pattern->at[p].text)) return false;
            t++;
        }
    }
    return t == tokens->length;
}
static Entry *written_by(Loading *loading, const Line *from, const char *kind, Line *line, Hook *hook) {
    Tokens tokens = tokens_of(line, line->text);
    for (size_t i = 0; i < loading->entries.length; i++) {
        Entry *entry = loading->entries.at[i];
        if (!strcmp(entry->kind, kind) && reaches(entry, from) && entry->words.length && written_as(&entry->words, &tokens, hook->args)) return entry;
        memset(hook->args, 0, sizeof hook->args);
    }
    return NULL;
}

bool sees(const Line *line, const Word *word) {
    const Source *here = line->source, *home = word->line->source;
    if (line->sees_all || here == home) return true;
    for (size_t i = 0; i < here->uses.length; i++)
        if (here->uses.at[i] == home) return true;
    return false;
}
static void set_source(List *lines, Source *source) {
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        line->source = source;
        set_source(&line->below, source);
    }
}

static Source *load_file(Loading *loading, const char *path, bool is_program);
const char *reaching(const char *text, const char *name) {
    size_t length = name ? strlen(name) : 0;
    for (const char *at = text; name && (at = strstr(at, name)); at += length)
        if (at[length] == '[' && (at == text || !is_name_char(at[-1]))) return at;
    return NULL;
}
static bool held(const List *list, const void *item) {
    for (size_t i = 0; i < list->length; i++)
        if (list->at[i] == item) return true;
    return false;
}
/* the .def files of a folder, in order; the file a package starts in is a program, so it is not one of them */
static List files_in(const char *folder) {
    List files = {0};
    struct dirent **found;
    int count = scandir(folder, &found, NULL, alphasort);
    const char *start = start_of(folder);
    for (int i = 0; i < count; i++) {
        const char *name = found[i]->d_name;
        size_t length = strlen(name);
        if (length > 4 && !strcmp(name + length - 4, ".def") && (!start || strcmp(name, start))) push(&files, (void *)form("%s/%s", folder, name));
    }
    return files;
}
/* The app a file belongs to: its folder, or the nearest above it that has a package.txt. */
const char *app_folder(const char *file) {
    const char *slash = strrchr(file, '/'), *here = slash ? copy(file, slash - file) : ".";
    char *folder = realpath(here, NULL);
    while (folder && *folder) {
        if (!access(form("%s/package.txt", folder), F_OK)) return folder;
        *strrchr(folder, '/') = 0;
    }
    return here;
}
/* The files `NAME` means for a line: NAME.def, or every file of the folder NAME, beside the line's
 * file or at the top of its package; or a library of a package the line's package needs, written
 * PACKAGE/NAME with PACKAGE the name its `needs ... as NAME` line gives (`lib/math`), and by
 * itself every file at the top of the package. Anything else that has a name twice is an error.
 * A file never means itself. */
typedef struct { const char *self, *name; const Line *line; const char *file, *folder; List files; } Search;
static void has_file(Search *search, const char *path) {
    const char *whole = realpath(path, NULL);
    if (!whole || !strcmp(whole, search->self)) return;
    if (search->file || search->folder) fail(search->line, "two libraries are called %s: %s and %s", search->name, search->file ? search->file : search->folder, path);
    search->file = path;
    push(&search->files, (void *)path);
}
static void has_folder(Search *search, const char *folder) {
    List found = files_in(folder);
    for (size_t f = 0; f < found.length; f++) {
        if (!strcmp(realpath(found.at[f], NULL), search->self)) continue;
        if (search->file) fail(search->line, "two libraries are called %s: %s and %s", search->name, search->file, folder);
        search->folder = folder;
        push(&search->files, found.at[f]);
    }
}
/* what follows `prefix` in `name`, when `name` is `prefix` or `prefix/...` */
static const char *after_package(const char *name, const char *prefix) {
    size_t length = strlen(prefix);
    if (strncmp(name, prefix, length) || (name[length] && name[length] != '/')) return NULL;
    return name[length] ? name + length + 1 : name + length;
}
static List named(const Line *line, const char *name) {
    const char *slash = strrchr(line->file, '/');
    const char *here = slash ? copy(line->file, slash - line->file) : ".";
    const Package *owner = package_of(line->file);
    const char *places[] = {here, owner->folder};
    List seen = {0};
    Search search = {realpath(line->file, NULL), name, line, NULL, NULL, {0}};
    for (int i = 0; i < 2; i++) {
        const char *place = realpath(places[i], NULL);
        bool again = !place;
        for (size_t s = 0; !again && s < seen.length; s++) again = !strcmp(seen.at[s], place);
        if (again) continue;
        push(&seen, (void *)place);
        has_file(&search, form("%s/%s.def", places[i], name));
        has_folder(&search, form("%s/%s", places[i], name));
    }
    for (size_t i = 0; i < owner->needs.length && !search.files.length; i++) {
        const Package *package = owner->needs.at[i];
        const char *rest = after_package(name, owner->names.at[i]);
        if (!rest) continue;
        if (*rest) has_file(&search, form("%s/%s.def", package->folder, rest));
        has_folder(&search, *rest ? form("%s/%s", package->folder, rest) : package->folder);
        if (!search.files.length) fail(line, "%s has no library %s", package->path, rest);
    }
    if (!search.files.length) fail(line, strchr(name, '/') ? "there is no library %s: is its package in package.txt? (`deflang add`)" : "there is no library %s", name);
    return search.files;
}
static void use(Loading *loading, Line *line, const char *name) {
    /* `use NAME from FILE`, `use NAME as OTHER from FILE`: one shared name of the file, no words */
    const char *from = strstr(name, " from ");
    if (from) {
        Tokens said = tokens_of(line, copy(name, from - name));
        bool renamed = said.length == 3 && !strcmp(said.at[1].text, "as");
        if (said.length != 1 && !renamed) fail(line, "write `use NAME from FILE` or `use NAME as OTHER from FILE`");
        const char *wanted = said.at[0].text, *as = said.at[renamed ? 2 : 0].text, *file = from + strlen(" from ");
        List files = named(line, file);
        Global *found = NULL;
        for (size_t f = 0; f < files.length; f++) {
            Source *source = load_file(loading, files.at[f], false);
            for (size_t g = 0; g < loading->program->globals.length; g++) {
                Global *global = loading->program->globals.at[g];
                if (global->home == source && !strcmp(global->name, wanted)) {
                    if (found && found != global) fail(line, "%s shares `%s` twice", file, wanted);
                    found = global;
                }
                if (global->home == line->source && !strcmp(global->name, as)) fail(line, "this file shares a `%s` already: write `use %s as OTHER from %s`", as, wanted, file);
            }
        }
        if (!found) fail(line, "%s shares no `%s`", file, wanted);
        for (size_t t = 0; t < line->source->takes.length; t++) {
            const Take *taken = line->source->takes.at[t];
            if (!strcmp(taken->name, as) && taken->global != found) fail(line, "`%s` is taken already: write `use %s as OTHER from %s`", as, wanted, file);
        }
        Take *made = take(sizeof *made);
        *made = (Take){as, found};
        push(&line->source->takes, made);
        return;
    }
    /* `use PACKAGE/kernel`, `use PACKAGE/kernel as NAME`: the file reaches the kernel by that name */
    const char *called = NULL, *target = name, *as_at = strstr(name, " as ");
    if (as_at) target = copy(name, as_at - name), called = as_at + 4;
    const char *last = strrchr(target, '/');
    if (!strcmp(last ? last + 1 : target, "kernel")) {
        const char *as = called ? called : "kernel";
        for (const char *c = as; *c; c++)
            if (!is_name_char(*c)) fail(line, "write `use .../kernel` or `use .../kernel as NAME`, with one word for NAME");
        line->source->kernel = as;
        List files = named(line, target);
        for (size_t f = 0; f < files.length; f++) push(&line->source->uses, load_file(loading, files.at[f], false));
        return;
    }
    List files = named(line, name), used = {0};
    for (size_t f = 0; f < files.length; f++) {
        Source *source = load_file(loading, files.at[f], false);
        push(&used, source);
        push(&line->source->uses, source);
    }
    /* what one file of a folder declares, another may not declare again */
    for (size_t i = 0; i < loading->entries.length; i++) {
        const Entry *first = loading->entries.at[i];
        if (!held(&used, first->home)) continue;
        for (size_t j = i + 1; j < loading->entries.length; j++) {
            const Entry *second = loading->entries.at[j];
            if (second->home != first->home && held(&used, second->home) && !strcmp(first->kind, second->kind) && !strcmp(first->name, second->name))
                fail(line, "`%s %s` is declared in %s and in %s", first->kind, first->name, first->home->path, second->home->path);
        }
    }
}

static bool mentioned(const List *lines, const char *name) {
    size_t length = strlen(name);
    for (size_t i = 0; i < lines->length; i++) {
        const Line *line = lines->at[i];
        for (const char *at = line->text; (at = strstr(at, name)); at += length) {
            bool starts_here = at == line->text || !is_name_char(at[-1]);
            if (starts_here && !is_name_char(at[length])) return true;
        }
        if (mentioned(&line->below, name)) return true;
    }
    return false;
}
/* A word in capitals is an argument; one the body never uses is more likely an abbreviation. */
static void all_used(const Word *word) {
    for (int n = 0, number; n < word->takes; n++) {
        const char *name = word->names[n];
        if (is_slot(name, &number) || word->written & 1u << n || mentioned(&word->line->below, name)) continue;
        fail(word->line, "%s is an argument, but the body never uses it. If it is part of the phrase, write [literal %s]", name, name);
    }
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
static Word *modifier_word(Program *program, const Line *line, const char *text, const char **rest) {
    for (size_t i = 0; i < program->words.length; i++) {
        Word *word = program->words.at[i];
        if (word->does != DEF || word->takes != 1 || word->written != 1 || !sees(line, word)) continue;
        Tokens *pattern = word->patterns.at[0];
        if (pattern->length < 2 || strcmp(pattern->at[pattern->length - 1].text, "A0")) continue;
        const char *at = text;
        int p = 0;
        while (p < pattern->length - 1 && starts(at, pattern->at[p].text, &at)) p++;
        if (p == pattern->length - 1) { *rest = at; return word; }
    }
    return NULL;
}

/* ---- `self`: the language as the kernel has it, written as records, and taken back */
static const char *escaped(const char *text) {
    Text out = {0};
    add(&out, "%s", "");
    for (; *text; text++)
        if (*text == '\\') add(&out, "\\\\");
        else if (*text == '\t') add(&out, "\\t");
        else add(&out, "%c", *text);
    return out.at;
}
const char *level_text(int level) { return level == LAST_LEVEL ? "" : form("%g", level / 1000.0); }
/* as the library's flags name it: `a question` for level 2, `level 4.5`, `a phrase` for none */
static const char *tier_text(int level) {
    static const char *const names[] = {"a line", "a step", "a question", "a sum", "a product"};
    return level == LAST_LEVEL ? "a phrase" : level % 1000 || level > 4000 ? form("level %g", level / 1000.0) : names[level / 1000];
}
static const char *phrase_of(const Word *word, const Tokens *pattern) {
    Text said = {0};
    for (int t = 0, n; t < pattern->length; t++) add(&said, "%s%s", t ? " " : "", pattern->at[t].kind == WORD && is_slot(pattern->at[t].text, &n) ? word->names[n] : pattern->at[t].text);
    return said.at;
}
/* what a word does, and how its body is read, as a hook in def-lang names them */
static const char *const DOES[] = {"def", "c", "set", "choose", "each", "repeat", "while", "rule"}, *const READS[] = {"nothing", "words", "versions"};
static void facts(Text *out, int depth, const Source *source, const Word *original, bool made) {
    const char *clash;
    Word as = as_seen(source, original, &clash), *word = &as;
    add(out, "%d\tlevel\t%s\t%.10g\n%d\tnaming\tb\t%d\n%d\tleftward\tb\t%d\n%d\tblocks\tb\t%d\n%d\tlanguage\ts\t%s\n",
        depth, word->level % 1000 ? "f" : "i", word->level / 1000.0, depth, word->naming, depth, word->leftward, depth, word->blocks, depth, word->language);
    if (!made) return; /* the word being made: what a hook may set */
    add(out, "%d\tdoes\ts\t%s\n%d\treads\ts\t%s\n%d\tliteral\tl\t\n", depth, DOES[word->does], depth, READS[word->reads], depth);
    for (size_t i = 0; i < word->literal.length; i++) add(out, "%d\t\ts\t%s\n", depth + 1, escaped(word->literal.at[i]));
}
static const char *const SECTIONS[][2] = {{"languages", "language"}, {"modifiers", "modifier"}, {"statements", "statement"}, {"flags", "flag"}};
static const char *state_of(Loading *loading, const Source *source, const Word *definition) {
    Text out = {0};
    add(&out, "0\twords\tt\t\n");
    for (size_t i = 0; i < loading->program->words.length; i++) {
        Word *word = loading->program->words.at[i];
        for (size_t k = 0; k < word->patterns.length; k++) {
            add(&out, "1\t%s\tt\t\n", escaped(phrase_of(word, word->patterns.at[k])));
            facts(&out, 2, source, word, false);
        }
    }
    for (size_t s = 0; s < 4; s++) {
        add(&out, "0\t%s\tt\t\n", SECTIONS[s][0]);
        for (size_t i = 0; i < loading->entries.length; i++) {
            Entry *entry = loading->entries.at[i];
            if (!strcmp(entry->kind, SECTIONS[s][1])) add(&out, "1\t%s\ts\t%s\n", entry->name, entry->name);
        }
    }
    if (loading->last) { add(&out, "0\tlast word\tt\t\n"); facts(&out, 1, source, loading->last, false); }
    if (definition) { add(&out, "0\tdefinition\tt\t\n"); facts(&out, 1, source, definition, true); }
    return out.at;
}
/* a level written as a number, in thousandths */
static int level_of(const char *value) {
    double said = atof(value) * 1000;
    return said >= LAST_LEVEL ? LAST_LEVEL : said <= 0 ? 0 : (int)(said + 0.5);
}
static int index_of(const char *const *names, int count, const char *value) {
    for (int i = 0; i < count; i++)
        if (!strcmp(names[i], value)) return i;
    return -1;
}
/* sets a fact of the word being made; false when there is no such fact or it cannot be so */
static bool set_fact(Word *word, const char *field, const char *value) {
    int n;
    if (!strcmp(field, "level")) word->level = level_of(value);
    else if (!strcmp(field, "naming")) word->naming = *value == '1';
    else if (!strcmp(field, "leftward")) word->leftward = *value == '1';
    else if (!strcmp(field, "blocks")) word->blocks = *value == '1';
    else if (!strcmp(field, "does") && (n = index_of(DOES, 8, value)) >= 0) word->does = (Does)n;
    else if (!strcmp(field, "reads") && (n = index_of(READS, 3, value)) >= 0) word->reads = (BodyKind)n;
    else if (!strcmp(field, "literal")) word->literal = (List){0}; /* its items follow */
    else return false;
    return true;
}
/* the line's file changed a fact of a word: kept with the file, for its lines and its users' */
static void change(Program *program, Source *source, Word *word, const char *field, const char *value) {
    static const char *names[] = {"level", "naming", "leftward", "blocks"};
    for (int f = 0; f < FACTS; f++) {
        const char *clash;
        Word as = as_seen(source, word, &clash);
        int said = f == FACT_LEVEL ? level_of(value) : atoi(value);
        if (strcmp(field, names[f]) || (said == fact_of(&as, f) && !clash)) continue;
        Change *made = take(sizeof *made);
        *made = (Change){word, f, said};
        push(&source->changes, made);
        program->version++;
    }
}
/* what the kernel does with a word's places: each must have them all */
/* Brackets and commas group a line, and `:` puts a loop's lines after it, so no phrase has them. */
static void marks_right(const Word *word, Line *line) {
    for (size_t k = 0; k < word->patterns.length; k++) {
        const Tokens *pattern = word->patterns.at[k];
        for (int t = 0; t < pattern->length; t++) {
            const Token *token = &pattern->at[t];
            if (token->kind == STRING) continue;
            if (strchr("()[],", token->text[0]) && !token->text[1]) fail(line, "`%s` is not part of a phrase: brackets and commas group a line", token->text);
            bool loop = word->does == EACH || word->does == REPEAT || word->does == WHILE;
            if (!strcmp(token->text, ":") && !loop) fail(line, "`:` is not part of a phrase: it puts a loop's lines after it");
        }
    }
}
static void takes_right(const Word *word, Line *line) {
    static const char *const SHAPE[] = {[SET] = "NAME is VALUE", [CHOOSE] = "VALUE if QUESTION otherwise OTHER", [EACH] = "for each ITEM in ITEMS, and BODY after a colon",
                                        [REPEAT] = "repeat COUNT times, and BODY after a colon", [WHILE] = "repeat while QUESTION, and BODY after a colon", [RULE] = "ACTION when QUESTION"};
    static const char *const NAME[] = {[SET] = "set", [CHOOSE] = "choose", [EACH] = "each", [REPEAT] = "repeat", [WHILE] = "while", [RULE] = "rule"};
    static const int UPTO[] = {[SET] = 2, [CHOOSE] = 3, [EACH] = 3, [REPEAT] = 2, [WHILE] = 2, [RULE] = 2}, LEAST[] = {[SET] = 2, [CHOOSE] = 3, [EACH] = 2, [REPEAT] = 1, [WHILE] = 1, [RULE] = 2};
    if (word->does < SET) return;
    if (word->takes < LEAST[word->does] || word->takes > UPTO[word->does])
        fail(line, "a `kernel %s` word has the places of %s", NAME[word->does], SHAPE[word->does]);
}

static void sort_words(Program *program) { /* lowest level first; those of one level keep their order */
    for (size_t i = 1; i < program->words.length; i++) {
        Word *word = program->words.at[i];
        size_t at = i;
        for (; at && ((Word *)program->words.at[at - 1])->level > word->level; at--) program->words.at[at] = program->words.at[at - 1];
        program->words.at[at] = word;
    }
}
static Entry *entry_named(Loading *loading, const char *kind, const char *name) {
    for (size_t i = 0; i < loading->entries.length; i++) {
        Entry *entry = loading->entries.at[i];
        if (!strcmp(entry->kind, kind) && !strcmp(entry->name, name)) return entry;
    }
    return NULL;
}
/* takes back what was told: the kernel's sections change the language, the rest is kept */
static void take_back(Loading *loading, const Line *where, const char *given, Word *definition) {
    Program *program = loading->program;
    Text data = {0};
    add(&data, "%s", "");
    const char *section = "", *name = "", *field = "";
    for (const char *at = program->told; *at;) {
        const char *end = strchr(at, '\n');
        if (!end) break;
        char *record = copy(at, end - at);
        at = end + 1;
        char *key = strchr(record, '\t'), *kind = key ? strchr(key + 1, '\t') : NULL, *value = kind ? strchr(kind + 1, '\t') : NULL;
        if (!value) continue;
        const char *whole = copy(record, strlen(record));
        *key++ = 0, *kind++ = 0, *value++ = 0;
        int depth = atoi(record);
        if (!depth) section = key;
        bool kernels = !strcmp(section, "words") || !strcmp(section, "last word") || !strcmp(section, "definition");
        int entries = -1;
        for (int s = 0; s < 4; s++)
            if (!strcmp(section, SECTIONS[s][0])) entries = s;
        if (!kernels && entries < 0) { add(&data, "%s\n", whole); continue; }
        if (!strcmp(section, "definition") && depth == 1 && definition) set_fact(definition, field = key, value);
        if (!strcmp(section, "definition") && depth == 2 && definition && !strcmp(field, "literal")) push(&definition->literal, copy(value, strlen(value)));
        if (!strcmp(section, "words") && depth == 1) name = key;
        if (!strcmp(section, "words") && depth == 2) {
            bool found = false;
            for (size_t i = 0; i < program->words.length; i++) {
                Word *word = program->words.at[i];
                for (size_t k = 0; k < word->patterns.length; k++)
                    if (!strcmp(phrase_of(word, word->patterns.at[k]), name)) change(program, where->source, word, key, value), found = true;
            }
            if (!found) fail(where, "there is no word `%s`", name);
        }
        if (entries >= 0 && depth == 1 && !entry_named(loading, SECTIONS[entries][1], key)) { /* another name for an entry */
            Entry *same = entry_named(loading, SECTIONS[entries][1], value);
            if (!same) fail(where, "there is no %s `%s`", SECTIONS[entries][1], value);
            Entry *entry = take(sizeof *entry);
            *entry = *same;
            entry->name = key;
            entry->home = where->source; /* the new name reaches as far as what this file defines */
            Line named = *where;
            if (!strcmp(entry->kind, "modifier")) entry->words = tokens_of(&named, key);
            push(&loading->entries, entry);
        }
    }
    self_wrote(where->source, given, data.at);
    sort_words(program);
}
static void run_self(Loading *loading, const Line *where, List lines, Word *definition) {
    /* a modifier's lines are its own file's, run for the file it is written in */
    const Source *home = lines.length ? ((Line *)lines.at[0])->source : NULL;
    const char *given = self_view(where, &lines, where->source, home);
    push(&lines, line_of(where, form("tell the compiler %s", home->kernel)));
    const char *said = compile_time(loading->program, where, lines, form("%s%s", state_of(loading, where->source, definition), given));
    fputs(said, stderr); /* what the lines said, while compiling */
    take_back(loading, where, given, definition);
}

/* `NAME["FACT"] is VALUE`, or `add VALUE to NAME["FACT"]`, with VALUE a number, a text, true or
 * false, or a name of the pattern: the fact and the value, with what `words` took written in for
 * the pattern's names (in a text too); NULL when the line is something else */
static const char *fact_said(const Line *line, const char *name, const char *const *names, const char *const *args, const char **fact, bool *adding) {
    Tokens t = tokens_of(line, line->text);
    int at = t.length == 6 && !strcmp(t.at[4].text, "is") ? 0 : t.length == 7 && !strcmp(t.at[0].text, "add") && !strcmp(t.at[2].text, "to") ? 3 : -1;
    if (at < 0 || line->below.length || strcmp(t.at[at].text, name) || strcmp(t.at[at + 1].text, "[") || t.at[at + 2].kind != STRING || strcmp(t.at[at + 3].text, "]")) return NULL;
    Token value = t.at[at ? 1 : 5];
    int n;
    *fact = t.at[at + 2].text, *adding = at != 0;
    for (n = 0; n < 8; n++)
        if (value.kind == WORD && names[n] && args[n] && !strcmp(value.text, names[n])) return args[n];
    if (value.kind == WORD && (!strcmp(value.text, "true") || !strcmp(value.text, "false"))) return value.text[0] == 't' ? "1" : "0";
    if (value.kind == STRING) {
        const char *text = value.text;
        for (n = 0; n < 8; n++)
            if (names[n] && args[n]) text = replaced(text, names[n], args[n]);
        return text;
    }
    return value.kind == NUMBER || !strcmp(*fact, "level") ? value.text : NULL;
}
/* `[for NAMES in [a b, c d]]`: the line once for each item, NAMES written as its words */
static void one_for_each(Hook *hook, const char *said) {
    const char *in = strstr(said, " in ");
    char *names = copy(said, in ? (size_t)(in - said) : strlen(said)), *list = in ? copy(in + 4, strlen(in + 4)) : "";
    size_t length = strlen(list);
    if (length < 3 || list[0] != '[' || list[length - 1] != ']') fail(hook->line, "write `for NAME in [a, b]`");
    list[length - 1] = 0;
    char *name[8], *rest, *items;
    int count = 0;
    for (char *one = strtok_r(names, " ", &rest); one && count < 8; one = strtok_r(NULL, " ", &rest)) name[count++] = one;
    for (char *item = strtok_r(list + 1, ",", &items); item; item = strtok_r(NULL, ",", &items)) {
        Line *made = hook->line;
        char *values, *value = strtok_r(item, " ", &values);
        for (int n = 0; n < count; n++, value = strtok_r(NULL, " ", &values)) {
            if (!value) fail(hook->line, "each item needs one word for each name");
            made = with_value(made, 0, name[n], value);
        }
        push(&hook->replace, made);
    }
}
/* `shared total is 0`: a name the words of the file share while the app runs. The line runs where
 * it is written in a program, and before the program in a library. */
static void shares(Hook *hook) {
    Tokens said = tokens_of(hook->line, hook->line->text);
    if (said.length < 4 || strcmp(said.at[2].text, "is")) { hook->declined = true; return; } /* `shared is 3` sets a name */
    Program *program = hook->program;
    for (size_t i = 0; i < program->globals.length; i++) {
        Global *global = program->globals.at[i];
        if (global->home == hook->line->source && !strcmp(global->name, said.at[1].text)) fail(hook->line, "`%s` is shared already", global->name);
    }
    Global *global = take(sizeof *global);
    *global = (Global){said.at[1].text, hook->line->source, 0, program->globals.length, false};
    push(&program->globals, global);
    Line *first = take(sizeof *first);
    *first = *hook->line;
    first->text = hook->line->text + said.at[1].at;
    push(&program->main, first);
}
/* what the kernel does for a fact that a hook in def-lang sets */
static void set_said(Hook *hook, const Line *line, const char *fact, const char *value, bool adding) {
    char *end;
    double level = strtod(value, &end);
    bool yes = !strcmp(value, "1");
    if (!hook->word) { /* a statement's line */
        if (!strcmp(fact, "shared c") && !adding) { if (yes) push(&hook->program->shared, hook->line); }
        else if (!strcmp(fact, "shares") && !adding) { if (yes) shares(hook); }
        else fail(line, "a statement's line has no fact `%s` that can be set to `%s`", fact, value);
        return;
    }
    if (!strcmp(fact, "level") && (end == value || *end || !(level >= 0 && level < 1000000))) fail(hook->line, "a level is a number, like `[level 4.5]`; or say what the word is read as: `[a line]`, `[a step]`, `[a question]`, `[a sum]` or `[a product]`");
    if (!strcmp(fact, "literal")) { /* words in capitals that are part of the phrase */
        if (!adding) hook->word->literal = (List){0};
        char *words = copy(value, strlen(value)), *rest;
        for (char *one = strtok_r(words, " ", &rest); one; one = strtok_r(NULL, " ", &rest)) push(&hook->word->literal, one);
    } else if (!strcmp(fact, "one for each") && !adding) one_for_each(hook, value);
    else if (adding || !set_fact(hook->word, fact, value)) fail(line, "a word has no fact `%s` that can be set to `%s`", fact, value);
}
/* A hook in def-lang: NAME is the table of the word being made, or of a statement's line, and
 * the names in capitals of `words` are what they took. Lines that only set facts the kernel does itself, so the words a
 * library is written with can be declared so; anything else runs while compiling, in a file that
 * uses the kernel. */
static void run_def_hook(Loading *loading, Slot *slot, Hook *hook) {
    const List *lines = &slot->code->below;
    const char *fact, *value;
    bool adding, plain = true;
    for (size_t i = 0; i < lines->length; i++) plain = plain && fact_said(lines->at[i], slot->name, slot->arguments, hook->args, &fact, &adding);
    if (plain) {
        for (size_t i = 0; i < lines->length; i++)
            value = fact_said(lines->at[i], slot->name, slot->arguments, hook->args, &fact, &adding), set_said(hook, lines->at[i], fact, value, adding);
        return;
    }
    const char *kernel = slot->code->source->kernel;
    if (!hook->word) fail(slot->code, "a statement's hook in def-lang only sets facts, like `%s[\"shared c\"] is true`", slot->name);
    if (!kernel) fail(slot->code, "a hook that does more than set facts runs while compiling: its file needs `use kernel`");
    List body = {0};
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        for (int n = 0; n < 8; n++)
            if (slot->arguments[n] && hook->args[n]) line = with_value(line, 0, slot->arguments[n], hook->args[n]);
        push(&body, with_value(line, 0, slot->name, form("%s[\"definition\"]", kernel)));
    }
    run_self(loading, hook->line, body, hook->word);
}

/* The lines below a word of C: a `given` line for each version, with the kinds of its arguments and
 * `gives` the kinds it makes, and an `answers` line for a question the compiler can answer. */
static void read_versions(Word *word) {
    static const char *kinds[] = {"value", "int", "float", "text", "list", "table", "range", "bool", "nothing"};
    for (size_t i = 0; i < word->line->below.length; i++) {
        Line *line = word->line->below.at[i];
        Tokens tokens = tokens_of(line, line->text);
        if (tokens.length > 1 && !strcmp(tokens.at[0].text, "answers")) {
            static const struct { const char *name; unsigned kind; } asked[] = {{"nothing", NOTHING}, {"bool", BOOL}, {"int", INT}, {"float", FLOAT}, {"text", TEXT}, {"list", LIST | RANGE}, {"table", TABLE}};
            const char *first = tokens.at[1].text;
            if ((!strcmp(first, "+") || !strcmp(first, "-")) && tokens.length == 2) {
                if (word->takes != 2) fail(line, "`answers %s` does not fit this phrase", first);
                word->adds = *first;
                continue;
            }
            word->answers = !strcmp(first, "and") ? ASKS_AND : !strcmp(first, "or") ? ASKS_OR : !strcmp(first, "not") ? ASKS_NOT : ASKS_KIND;
            if (word->takes != (word->answers == ASKS_AND || word->answers == ASKS_OR ? 2 : 1)) fail(line, "`answers %s` does not fit this phrase", first);
            for (int t = 1; word->answers == ASKS_KIND && t < tokens.length; t += 2) {
                unsigned kind = 0;
                for (size_t k = 0; k < sizeof asked / sizeof *asked; k++)
                    if (!strcmp(tokens.at[t].text, asked[k].name)) kind = asked[k].kind;
                if (!kind || (t + 1 < tokens.length && strcmp(tokens.at[t + 1].text, "or"))) fail(line, "`answers` names kinds with `or` between, or `and`, `or`, `not`, `+`, `-`");
                word->asks |= kind;
            }
            continue;
        }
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
            if (!known || taken >= word->takes) fail(line, "`given` lists one kind for each argument, in order");
            version->given[taken++] = kind;
        }
        if (taken != word->takes) fail(line, "`given` lists one kind for each argument, in order");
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

static Source *load_file(Loading *loading, const char *path, bool is_program) {
    const char *whole = realpath(path, NULL); /* one file, however it is reached */
    for (size_t i = 0; i < loading->loaded.length; i++)
        if (!strcmp(((Source *)loading->loaded.at[i])->path, whole ? whole : path)) return loading->loaded.at[i];
    Source *source = take(sizeof *source);
    source->path = whole ? whole : path;
    push(&loading->loaded, source);
    List lines = read_file(path);
    set_source(&lines, source);
    Word *open = NULL; /* phrases waiting for the body they share */
    Entry *open_language = NULL;
    Program *program = loading->program;
    List waiting = {0}; /* `self[...]` lines one after another run together */
    for (size_t i = 0; i < lines.length; i++) {
        Line *line = lines.at[i];
        const char *text = line->text, *rest;
        if (reaching(text, line->source->kernel) == text) { push(&waiting, line); continue; }
        if (waiting.length) run_self(loading, waiting.at[0], waiting, NULL), waiting = (List){0};
        if (declared(loading, line)) { if (open) fail(open->line, "this word has no body"); continue; }
        List modifiers = {0}, in_words = {0};
        for (;;) {
            Entry *modifier = entry_of(loading, line, "modifier", text, &rest);
            Word *spoken = modifier ? NULL : modifier_word(loading->program, line, text, &rest);
            const char *after;
            if (modifier) push(&modifiers, modifier);
            else if (spoken && entry_of(loading, line, "language", rest, &after)) push(&in_words, spoken);
            else break;
            text = rest;
        }
        Entry *language = entry_of(loading, line, "language", text, &rest);
        if (!language) { /* a definition of a file that does not use what it is written with */
            const char *at = line->text, *after;
            Entry *hidden = NULL, *modifier;
            while ((modifier = entry_of(loading, NULL, "modifier", at, &after))) {
                if (!hidden && !reaches(modifier, line)) hidden = modifier;
                at = after;
            }
            Entry *other = entry_of(loading, NULL, "language", at, &after);
            if (other && !reaches(other, line)) hidden = other;
            if (other && hidden) unused(line, hidden);
        }
        Hook hook = {program, line, NULL, loading->last, NULL, {0}, {0}, is_program, false};
        if (!language) {
            if (modifiers.length || in_words.length || open) fail(line, "a word was expected here");
            Entry *statement = written_by(loading, line, "statement", line, &hook);
            if (!statement && !is_program) {
                Entry *hidden = written_by(loading, NULL, "statement", line, &hook);
                if (hidden) unused(line, hidden);
            }
            if (statement) run(loading, statement->line, &hook);
            if (statement && !hook.declined) {
                for (size_t made = 0; made < hook.replace.length; made++) ((Line *)hook.replace.at[made])->also = statement->home;
                if (hook.replace.length) { lines = spliced(lines, i, hook.replace), i--; }
            } else if (starts(text, "use", &rest)) use(loading, line, rest);
            else if (is_program) push(&program->main, line);
            else if (!strncmp(text, "self[", 5) || !strncmp(text, "kernel[", 7)) fail(line, "to reach the kernel, write `use kernel as NAME` first");
            else fail(line, "a library holds words only");
            continue;
        }
        const char *flags = NULL, *opened = NULL;
        if (*rest == '[') {
            const char *end = rest;
            int depth = 0;
            do { if (!*end) fail(line, "a `[` without its `]`"); depth += *end == '[' ? 1 : *end == ']' ? -1 : 0; end++; } while (depth);
            opened = rest;
            flags = copy(rest + 1, end - rest - 2);
            while (*end == ' ') end++;
            rest = end;
        }
        Word *word = open;
        if (open) {
            if (flags) fail(line, "flags go with the first phrase of a body");
            if (open_language != language) fail(line, "these phrases cannot share a body");
        } else {
            word = take(sizeof *word);
            word->level = LAST_LEVEL;
            hook.word = word, hook.phrase = rest;
            run(loading, language->define, &hook);
            for (size_t m = 0; m < modifiers.length; m++) run(loading, ((Entry *)modifiers.at[m])->define, &hook);
            if (flags) {
                bool replaced_line = false;
                Text done = {0};
                for (const char *at = flags; *at && !replaced_line;) {
                    const char *end = at;
                    for (int depth = 0; *end && (depth || *end != ','); end++) depth += *end == '[' ? 1 : *end == ']' ? -1 : 0;
                    const char *one = copy(at, end - at);
                    while (*one == ' ') one++;
                    at = *end ? end + 1 : end;
                    while (*at == ' ') at++;
                    Line *written = line_of(line, one);
                    written->also = line->also;
                    Entry *flag = written_by(loading, written, "flag", written, &hook);
                    if (!flag) {
                        Entry *hidden = written_by(loading, NULL, "flag", written, &hook);
                        if (hidden) unused(line, hidden);
                        fail(line, "there is no flag `%s`", one);
                    }
                    /* the line without this flag, which a flag may repeat or change */
                    Line *without = take(sizeof *without);
                    *without = *line;
                    Text others = {0};
                    add(&others, "%s%s%s", done.length ? done.at : "", done.length && *at ? ", " : "", at);
                    without->text = *others.at ? form("%.*s[%s] %s", (int)(opened - line->text), line->text, others.at, rest) : form("%.*s %s", (int)(opened - line->text), line->text, rest);
                    add(&done, "%s%s", done.length ? ", " : "", one);
                    hook.line = without;
                    run(loading, flag->define, &hook);
                    hook.line = line;
                    memset(hook.args, 0, sizeof hook.args);
                    for (size_t made = 0; made < hook.replace.length; made++) ((Line *)hook.replace.at[made])->also = flag->home;
                    if (hook.replace.length) lines = spliced(lines, i, hook.replace), i--, replaced_line = true;
                }
                if (replaced_line) continue;
            }
            word->language = language->name;
            for (size_t m = 0; m < in_words.length; m++) {
                Word *modifier = in_words.at[m];
                List body = {0};
                const char *table = form("%s[\"definition\"]", modifier->line->source->kernel);
                for (size_t k = 0; k < modifier->line->below.length; k++) push(&body, hook_substitute(modifier->line->below.at[k], 0, modifier->names[0], table));
                run_self(loading, line, body, word);
            }
            rest = hook.phrase;
            open_language = language;
        }
        add_pattern(word, line, rest);
        takes_right(word, line);
        marks_right(word, line);
        push(&word->headers, line);
        word->line = line;
        bool body = word->reads != BODY_NONE;
        if (body && !line->below.length) { open = word; continue; }
        if (!body && line->below.length) fail(line, "a word of the kernel has no body");
        open = NULL;
        hook.word = word, hook.line = line;
        if (body) all_used(word), run(loading, language->body, &hook);
        if (word->reads == BODY_VERSIONS && !language->body) read_versions(word); /* the kernel reads C versions itself */
        word->number = program->words.length;
        push(&program->words, word);
        program->version++;
        /* the words are kept lowest level first */
        for (size_t at = program->words.length - 1; at && ((Word *)program->words.at[at - 1])->level > word->level; at--)
            program->words.at[at] = program->words.at[at - 1], program->words.at[at - 1] = word;
        loading->last = word;
    }
    if (waiting.length) run_self(loading, waiting.at[0], waiting, NULL);
    if (open) fail(open->line, "this word has no body");
    return source;
}

void list_words(Program *program, bool tabbed) {
    Line asking = {0};
    asking.source = program->top;
    for (size_t i = 0; i < program->words.length; i++) {
        Word *word = program->words.at[i];
        if (!sees(&asking, word)) continue;
        const char *clash;
        Word as = as_seen(program->top, word, &clash);
        const char *level = tabbed ? level_text(as.level) : tier_text(as.level);
        for (size_t k = 0; k < word->patterns.length; k++) {
            const Line *header = word->headers.at[k];
            const char *phrase = phrase_of(word, word->patterns.at[k]);
            if (tabbed) printf("%s\t%s\t%d\t%s\n", phrase, header->source->path, header->number, level);
            else {
                const char *slash = strrchr(header->source->path, '/');
                printf("%-44s %s:%d%s%s\n", phrase, slash ? slash + 1 : header->source->path, header->number, *level ? "  " : "", level);
            }
        }
    }
}

Program *load_all(void) {
    Loading loading = {take(sizeof(Program)), {0}, {0}, {0}, 0, NULL, "", ""};
    loading.program->state = loading.program->told = "";
    List packages = package_list();
    for (size_t p = 1; p < packages.length; p++) {
        const char *folder = ((Package *)packages.at[p])->folder;
        struct dirent **found;
        int count = scandir(folder, &found, NULL, alphasort);
        for (int i = -1; i < count; i++) { /* the folder itself, then each folder in it */
            if (i >= 0 && found[i]->d_name[0] == '.') continue;
            List files = files_in(i < 0 ? folder : form("%s/%s", folder, found[i]->d_name));
            for (size_t f = 0; f < files.length; f++) load_file(&loading, files.at[f], false);
        }
    }
    return loading.program;
}

Program *load(const char *file, const char *app) {
    use_packages(app_folder(file), app);
    Loading loading = {take(sizeof(Program)), {0}, {0}, {0}, 0, NULL, app, app_folder(file)};
    loading.program->app = app;
    loading.program->state = loading.program->told = "";
    loading.program->top = load_file(&loading, file, true);
    loading.program->state = state_of(&loading, ((Source *)loading.loaded.at[0]), NULL);
    return loading.program;
}
