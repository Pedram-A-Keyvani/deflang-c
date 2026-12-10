/* Reading a line: the word of the lowest level that fits splits it, and its arguments are
 * read the same way. On one level the line reads from the left, and a phrase that starts with
 * a word takes all that follows it. A name the body sets is that variable. */
#include "deflang.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct { Program *program; Scope *scope; Line *line; Tokens tokens; Node **memo; char *done; long steps; } Reading;

static int made; /* nodes, so far */
int node_count(void) { return made; }
static Node *node(What what, const char *text, int length) {
    Node *n = take(sizeof *n);
    n->what = what, n->text = text, n->length = length, n->id = ++made;
    n->at = take(length * sizeof *n->at);
    return n;
}
Global *global_of(const Scope *scope, size_t n) {
    return n < scope->globals.length ? scope->globals.at[n] : NULL;
}
/* the shared name the line's file declared, or took with `use NAME from FILE` */
static Global *shared_as(Program *program, const Line *line, const char *name) {
    for (size_t i = 0; i < program->globals.length; i++) {
        Global *global = program->globals.at[i];
        if (global->home == line->source && !strcmp(global->name, name)) return global;
    }
    for (size_t i = 0; i < line->source->takes.length; i++) {
        const Take *taken = line->source->takes.at[i];
        if (!strcmp(taken->name, name)) return taken->global;
    }
    return NULL;
}
static void name_it(Scope *scope, const char *name, Global *global) {
    while (scope->globals.length < scope->names.length) push(&scope->globals, NULL);
    push(&scope->names, (void *)name);
    push(&scope->globals, global);
}
/* the variable of that name: what was given, else the shared one or the body's own, whichever
 * the line's file means (the program's body also holds the first lines of libraries' shared names) */
static int find(Scope *scope, const char *name, const Global *global) {
    for (size_t i = 0; i < scope->names.length; i++)
        if (!strcmp(scope->names.at[i], name) && ((int)i < scope->parameters || global_of(scope, i) == global)) return i;
    return -1;
}
static bool is(Token token, const char *text) { return token.kind != STRING && !strcmp(token.text, text); }
static int step(Token token) { return is(token, "(") || is(token, "[") ? 1 : is(token, ")") || is(token, "]") ? -1 : 0; }
static bool balanced(Reading *r, int from, int to) {
    int depth = 0;
    for (int i = from; i < to; i++)
        if ((depth += step(r->tokens.at[i])) < 0) return false;
    return !depth;
}


static Node *expression(Reading *r, int from, int to);

static int variable_of(Reading *r, const char *name) {
    Global *global = shared_as(r->program, r->line, name);
    int n = find(r->scope, name, global);
    if (n < 0 && global) name_it(r->scope, name, global), n = r->scope->names.length - 1;
    return n;
}

/* ---- tables written with brackets, and words that take words as written */
static Word *word_like(Program *program, const Line *line, const char *phrase) {
    for (size_t i = 0; i < program->words.length; i++) {
        Word *word = program->words.at[i];
        if (!sees(line, word)) continue;
        for (size_t k = 0; k < word->patterns.length; k++) {
            Tokens *pattern = word->patterns.at[k];
            Text said = {0};
            for (int t = 0; t < pattern->length; t++) add(&said, "%s%s", t ? " " : "", pattern->at[t].text);
            if (!strcmp(said.at, phrase)) return word;
        }
    }
    return NULL;
}
/* the end of the `[...]` that starts at `from`, or -1 */
static int bracket(Reading *r, int from, int to) {
    if (from >= to || !is(r->tokens.at[from], "[")) return -1;
    for (int i = from, depth = 0; i < to; i++)
        if (!(depth += step(r->tokens.at[i]))) return i + 1;
    return -1;
}
/* NAME[K][K]... as far as `to`: what is under the keys */
static Node *indexed(Reading *r, int from, int to) {
    Token name = r->tokens.at[from];
    if (name.kind != WORD || variable_of(r, name.text) < 0) return NULL;
    Node *value = node(VARIABLE, name.text, 0);
    value->variable = variable_of(r, name.text);
    for (int at = from + 1, end; at < to; at = end) {
        if ((end = bracket(r, at, to)) < 0) return NULL;
        Word *under = word_like(r->program, r->line, "A0 at A1");
        Node *key = expression(r, at + 1, end - 1);
        if (!under || !key) return NULL;
        Node *call = node(CALL, NULL, 2);
        call->word = under, call->at[0] = value, call->at[1] = key;
        value = call;
    }
    return value;
}
/* NAME[K]... is VALUE: put the value in the table before the last key */
static Node *put_under(Reading *r, int to) {
    if (to < 6 || !is(r->tokens.at[1], "[")) return NULL;
    int last = 1, end = bracket(r, 1, to);
    while (end >= 0 && end < to && is(r->tokens.at[end], "[")) last = end, end = bracket(r, end, to);
    if (end < 0 || end + 1 >= to || !is(r->tokens.at[end], "is")) return NULL;
    Word *put = word_like(r->program, r->line, "put A0 in A1 at A2");
    Node *call = node(CALL, NULL, 3);
    call->word = put;
    call->at[0] = expression(r, end + 1, to);
    call->at[1] = indexed(r, 0, last);
    call->at[2] = expression(r, last + 1, end - 1);
    return put && call->at[0] && call->at[1] && call->at[2] ? call : NULL;
}

/* `NAME[...]`, where NAME is the kernel, is looked up now, and written into it */
static const char *looked_up(Reading *r, const Word *word, Node **arguments, const char *text) {
    const char *found;
    const char *name = word->line->source->kernel;
    while ((found = reaching(text, name))) {
        const char *end = found + strlen(name);
        while (*end == '[') {
            int depth = 0;
            do { if (!*end) fail(word->line, "a `[` without its `]`"); depth += *end == '[' ? 1 : *end == ']' ? -1 : 0; end++; } while (depth);
        }
        Line chain = *word->line;
        chain.text = copy(found, end - found);
        chain.below = (List){0};
        Line *asked = &chain;
        for (int n = 0; n < word->takes; n++)
            if (word->written & 1u << n) asked = hook_substitute(asked, 0, word->names[n], form("\"%s\"", arguments[n]->text));
        List lines = {0};
        Line *say = line_of(r->line, form("say (%s) as json", asked->text)); /* a number stays a number, a text is quoted */
        say->source = word->line->source; /* its name for the kernel is the one written here */
        push(&lines, say);
        List reads = {0};
        push(&reads, asked);
        const char *view = self_view(r->line, &reads, r->line->source, word->line->source);
        const char *said = compile_time(r->program, r->line, lines, form("%s%s", r->program->state, view));
        size_t length = strlen(said);
        while (length && said[length - 1] == '\n') length--;
        const char *value = copy(said, length);
        if (!strcmp(value, "null")) fail(r->line, "there is nothing at %s", asked->text);
        if (!*value || *value == '{' || *value == '[' || strchr(value, '\\')) fail(r->line, "%s is not one number or plain text", asked->text);
        const char *power = *value != '"' ? strchr(value, 'e') : NULL;
        if (power && (isdigit((unsigned char)*value) || *value == '-')) { /* 1e-08: written out, as a line writes it */
            int tens = atoi(power + 1);
            value = form("%.*f", tens < 0 ? 17 - tens : 1, strtod(value, NULL));
        }
        text = form("%.*s%s%s", (int)(found - text), text, value, end);
    }
    return text;
}
static Line *filled(Reading *r, const Word *word, Node **arguments, const Line *line) {
    Line *out = take(sizeof *out);
    *out = *line;
    out->text = looked_up(r, word, arguments, line->text);
    out->below = (List){0};
    for (size_t i = 0; i < line->below.length; i++) push(&out->below, filled(r, word, arguments, line->below.at[i]));
    return out;
}
/* one word for each set of written values it is used with */
static Word *made_for(Reading *r, Word *word, Node **arguments) {
    if (word->does != DEF || !is_template(word)) return word;
    Text values = {0};
    add(&values, "%d %s", word->number, r->line->source->path); /* each file has its own `self` */
    for (int n = 0; n < word->takes; n++)
        if (word->written & 1u << n) add(&values, " %s", arguments[n]->text);
    for (size_t i = 0; i < r->program->made.length; i++)
        if (!strcmp(((Word *)r->program->made.at[i])->values, values.at)) return r->program->made.at[i];
    Word *made = take(sizeof *made);
    *made = *word;
    made->values = values.at;
    made->body = NULL;
    made->line = take(sizeof(Line));
    *made->line = *word->line;
    made->line->below = (List){0};
    for (size_t i = 0; i < word->line->below.length; i++) push(&made->line->below, filled(r, word, arguments, word->line->below.at[i]));
    push(&r->program->made, made);
    return made;
}

/* matches pattern[p..] against tokens[t..to); `split` is where its first fixed word fell */
static bool match(Reading *r, Word *word, Tokens *pattern, int p, int t, int to, Node **arguments, int *split) {
    if (p == pattern->length) return t == to;
    if (t >= to) return false;
    if (++r->steps > 2000000) fail(r->line, "the line is too tangled to read; add parentheses");
    Token wanted = pattern->at[p], found = r->tokens.at[t];
    int n;
    if (!is_slot(wanted.text, &n)) {
        if (!is(found, wanted.text)) return false;
        if (*split < 0) *split = t;
        return match(r, word, pattern, p + 1, t + 1, to, arguments, split);
    }
    if (word->written & 1u << n) {
        if (found.kind != WORD) return false;
        arguments[n] = node(STRING_VALUE, found.text, 0);
        arguments[n]->from = t, arguments[n]->to = t + 1;
        return match(r, word, pattern, p + 1, t + 1, to, arguments, split);
    }
    if (wanted.kind == STRING) {
        if (found.kind != STRING) return false;
        arguments[n] = node(STRING_VALUE, found.text, 0);
        arguments[n]->from = t, arguments[n]->to = t + 1;
        if (*split < 0) *split = t;
        return match(r, word, pattern, p + 1, t + 1, to, arguments, split);
    }
    bool name = n == 0 && word->naming;
    if (name) {
        if (found.kind != WORD) return false;
        int variable = variable_of(r, found.text);
        if (variable < 0) return false;
        arguments[n] = node(VARIABLE, found.text, 0);
        arguments[n]->variable = variable;
        arguments[n]->from = t, arguments[n]->to = t + 1;
        return match(r, word, pattern, p + 1, t + 1, to, arguments, split);
    }
    if (p + 1 == pattern->length) return (arguments[n] = expression(r, t, to)) != NULL;
    Token next = pattern->at[p + 1];
    /* a phrase that begins with an argument groups from the left: a - b - c */
    bool from_right = p == 0 && word->leftward;
    for (int k = 1; k < to - t; k++) {
        int at = from_right ? to - k : t + k;
        bool fits = next.kind == STRING && is_slot(next.text, NULL) ? r->tokens.at[at].kind == STRING
                    : is_slot(next.text, NULL) || is(r->tokens.at[at], next.text);
        if (!fits || !balanced(r, t, at)) continue;
        int before = *split;
        if ((arguments[n] = expression(r, t, at)) && match(r, word, pattern, p + 1, at, to, arguments, split)) return true;
        *split = before;
    }
    return false;
}

/* the lowest level with a word that fits; `without` words are left off the pattern's end */
static Node *phrase(Reading *r, int from, int to, bool block) {
    const List *words = &r->program->words, *seen = words_seen(r->program, r->line->source);
    if (seen) words = seen;
#define AS(i) (seen ? &((Seen *)seen->at[i])->as : (Word *)words->at[i])
    for (size_t i = 0; i < words->length;) {
        int level = AS(i)->level;
        long best = -1;
        Node *chosen = NULL;
        Word *winner = NULL, *rival = NULL; /* another file's word that fits just as well */
        for (; i < words->length && AS(i)->level == level; i++) {
            Word *as = AS(i), *word = seen ? ((Seen *)seen->at[i])->word : as;
            if ((block && !as->blocks) || !sees(r->line, word)) continue;
            for (size_t k = 0; k < word->patterns.length; k++) {
                Tokens pattern = *(Tokens *)word->patterns.at[k];
                if (block) pattern.length -= 2; /* for each x in y : body, with the body below */
                if (pattern.length <= 0) continue;
                Node *arguments[8] = {0};
                int split = -1;
                if (!match(r, as, &pattern, 0, from, to, arguments, &split)) continue;
                /* a phrase that starts here takes all that follows; else the last word splits,
                 * so the line reads from the left. At one place, the longer phrase. */
                int fixed = 0;
                for (int t = 0, n; t < pattern.length; t++) fixed += !is_slot(pattern.at[t].text, &n);
                long rank = (split < 0 ? 0 : split == from ? 1000000 : split + 1) * 100L + fixed;
                if (rank < best) continue;
                if (rank == best) {
                    if (winner && strcmp(word->line->file, winner->line->file)) rival = word;
                    continue;
                }
                if (seen && ((Seen *)seen->at[i])->clash)
                    fail(r->line, "%s change a word of this line differently (%s:%d): change it in this file to choose", ((Seen *)seen->at[i])->clash, strrchr(word->line->file, '/') ? strrchr(word->line->file, '/') + 1 : word->line->file, word->line->number);
                winner = word, rival = NULL;
                What what = word->does == SET ? ASSIGN : word->does == CHOOSE ? PICK : word->does == EACH ? LOOP : word->does == REPEAT ? TIMES : word->does == WHILE ? WHILE_LOOP : word->does == RULE ? RULE_LINE : CALL;
                chosen = node(what, NULL, word->takes);
                chosen->word = word->written ? made_for(r, word, arguments) : word;
                chosen->naming = as->naming;
                memcpy(chosen->at, arguments, word->takes * sizeof *arguments);
                best = rank;
            }
        }
        if (rival) fail(r->line, "two words read this equally well: %s:%d and %s:%d", winner->line->file, winner->line->number, rival->line->file, rival->line->number);
        if (chosen) return chosen;
    }
    return NULL;
}
#undef AS

static Node *simple(Reading *r, int from, int to) {
    Token *token = &r->tokens.at[from];
    if (to - from == 1) {
        if (token->kind == NUMBER) return node(strchr(token->text, '.') ? REAL : INTEGER, token->text, 0);
        if (token->kind == STRING) return node(STRING_VALUE, token->text, 0);
        if (token->kind == WORD && variable_of(r, token->text) >= 0) {
            Node *n = node(VARIABLE, token->text, 0);
            n->variable = variable_of(r, token->text);
            return n;
        }
    }
    if (to - from >= 4 && is(r->tokens.at[from + 1], "[") && is(r->tokens.at[to - 1], "]")) {
        Node *n = indexed(r, from, to);
        if (n) return n;
    }
    if (to - from >= 2 && is(*token, "(") && is(r->tokens.at[to - 1], ")") && balanced(r, from + 1, to - 1))
        return expression(r, from + 1, to - 1);
    if (to - from >= 2 && is(*token, "[") && is(r->tokens.at[to - 1], "]") && balanced(r, from + 1, to - 1)) {
        List items = {0};
        for (int start = from + 1, at = start, depth = 0; to - from > 2 && at < to; at++) {
            depth += step(r->tokens.at[at]);
            if (at < to - 1 && (depth || !is(r->tokens.at[at], ","))) continue;
            Node *item = at > start ? expression(r, start, at) : NULL;
            if (!item) return NULL;
            push(&items, item);
            start = at + 1;
        }
        Node *n = node(LIST_VALUE, NULL, items.length);
        if (items.length) memcpy(n->at, items.at, items.length * sizeof *n->at);
        return n;
    }
    return NULL;
}

static Node *expression(Reading *r, int from, int to) {
    if (from >= to) return NULL;
    size_t key = (size_t)from * (r->tokens.length + 1) + to;
    if (!r->done[key]) {
        r->done[key] = 1;
        Node *n = simple(r, from, to);
        r->memo[key] = n ? n : phrase(r, from, to, false);
        if (r->memo[key] && !r->memo[key]->to) r->memo[key]->from = from, r->memo[key]->to = to;
    }
    return r->memo[key];
}

/* the names a body sets: wherever a line, or what follows a `:`, starts like a word that sets one */
static void names(Program *program, List *lines, Scope *scope) {
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        Tokens tokens = tokens_of(line, line->text);
        bool question = tokens.length && is(tokens.at[tokens.length - 1], "?");
        for (int start = 0; start < tokens.length && !question; start++) {
            if (start && !is(tokens.at[start - 1], ":")) continue;
            for (size_t w = 0; w < program->words.length; w++) {
                const char *clash;
                Word *word = program->words.at[w];
                if (!as_seen(line->source, word, &clash).naming) continue;
                for (size_t k = 0; k < word->patterns.length; k++) {
                    Tokens *pattern = word->patterns.at[k];
                    int t = start, p = 0, n;
                    while (p < pattern->length && t < tokens.length && !is_slot(pattern->at[p].text, &n) && is(tokens.at[t], pattern->at[p].text)) p++, t++;
                    if (p == pattern->length || t >= tokens.length || !is_slot(pattern->at[p].text, &n) || n || tokens.at[t].kind != WORD) continue;
                    const char *name = tokens.at[t].text;
                    bool followed = p + 1 == pattern->length ? t + 1 == tokens.length : t + 1 < tokens.length && is(tokens.at[t + 1], pattern->at[p + 1].text);
                    if (!followed) continue;
                    Global *global = shared_as(program, line, name);
                    if (find(scope, name, global) < 0) name_it(scope, name, global);
                }
            }
        }
        names(program, &line->below, scope);
    }
}

/* Setting a name is a line's own work, or the work of a loop: in the middle of a line
 * it could free a value the line is still using. */
static void in_place(Line *line, Node *node, bool alone) {
    bool loop = node->what == LOOP || node->what == TIMES || node->what == WHILE_LOOP;
    bool sets = node->what == ASSIGN || loop || (node->what == CALL && node->naming);
    if (sets && !alone) fail(line, "a name cannot be set in the middle of a line");
    if (node->what == RULE_LINE && !alone) fail(line, "a rule is a line of its own: ACTION when QUESTION");
    for (int i = 0; i < node->length; i++)
        if (node->at[i]) in_place(line, node->at[i], loop && i == node->length - 1);
}

static Reading read_whole(Program *program, Scope *scope, Line *line, Statement *statement) {
    Reading r = {program, scope, line, tokens_of(line, line->text), NULL, NULL, 0};
    size_t cells = (size_t)(r.tokens.length + 1) * (r.tokens.length + 1);
    r.memo = take(cells * sizeof *r.memo);
    r.done = take(cells);
    int to = r.tokens.length, from = 0;
    if (to && is(r.tokens.at[to - 1], "?")) {
        statement->question = true;
        to--;
        if (to > 1 && is(r.tokens.at[0], "is")) from = 1;
        statement->node = expression(&r, from, to);
    } else if (line->below.length) {
        statement->node = phrase(&r, 0, to, true);
        if (statement->node) statement->node->to = to;
    } else if (!(statement->node = put_under(&r, to))) statement->node = expression(&r, 0, to);
    return r;
}
/* adds `use X` for each file whose words the reading takes and the line's file does not use */
static void missing(const Line *line, const Node *node, Text *needed) {
    if (!node) return;
    const char *path = node->word ? node->word->line->source->path : NULL;
    bool used = path && !strcmp(path, line->source->path);
    for (size_t i = 0; path && i < line->source->uses.length; i++) used |= !strcmp(((Source *)line->source->uses.at[i])->path, path);
    if (path && !used) {
        const char *use = form("`use %s`", use_name(line->file, path));
        if (!needed->length || !strstr(needed->at, use)) add(needed, "%s%s", needed->length ? " and " : "", use);
    }
    for (int i = 0; i < node->length; i++) missing(line, node->at[i], needed);
}

/* reads the line again with every word of `program`, and says which files it took */
static void wanted(Program *program, const Scope *scope, Line *line, Text *needed) {
    Scope more = {{0}, scope->parameters, {0}};
    for (size_t i = 0; i < scope->names.length; i++) name_it(&more, scope->names.at[i], global_of(scope, i));
    Line alone = *line;
    alone.below = (List){0};
    List one = {0};
    push(&one, &alone);
    names(program, &one, &more);
    Statement tried = {0};
    line->sees_all = true;
    read_whole(program, &more, line, &tried);
    line->sees_all = false;
    if (tried.node) missing(line, tried.node, needed);
}

static List statements(Program *program, List *lines, Scope *scope) {
    List read = {0};
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        Statement *statement = take(sizeof *statement);
        statement->line = line;
        Reading r = read_whole(program, scope, line, statement);
        if (!statement->node && !line->sees_all) { /* would words of a file not used here read it? */
            Text needed = {0};
            wanted(program, scope, line, &needed);
            if (!needed.length) wanted(load_all(), scope, line, &needed);
            if (needed.length) fail(line, "cannot read this line without %s", needed.at);
            for (int t = 0; t < r.tokens.length; t++) /* a name a used file shares, not taken here */
                for (size_t g = 0; g < program->globals.length; g++) {
                    const Global *global = program->globals.at[g];
                    if (strcmp(global->name, r.tokens.at[t].text) || find(scope, global->name, NULL) >= 0) continue;
                    for (size_t u = 0; u < line->source->uses.length; u++) {
                        if (line->source->uses.at[u] != global->home) continue;
                        const char *file = strrchr(global->home->path, '/') + 1;
                        fail(line, "cannot read this line without `use %s from %.*s`", global->name, (int)(strlen(file) - 4), file);
                    }
                }
            bool meant = reaching(line->text, "self") || reaching(line->text, "kernel");
            for (size_t u = 0; u < line->source->uses.length; u++) meant |= reaching(line->text, ((Source *)line->source->uses.at[u])->kernel) != NULL;
            if (!line->source->kernel && meant)
                fail(line, "to reach the kernel, write `use kernel as NAME` first");
        }
        int to = r.tokens.length - statement->question;
        if (!statement->node && !statement->question && line->below.length && expression(&r, 0, to)) fail(line, "only a loop or a question has lines under it");
        if (!statement->node) fail(line, "cannot read this line: no word fits it, or it uses a name that is never set");
        in_place(line, statement->node, !statement->question);
        if (line->below.length) {
            List below = statements(program, &line->below, scope);
            if (statement->question) statement->block = below;
            else statement->node->block = below;
        } else if (statement->question) fail(line, "a question needs lines indented under it");
        push(&read, statement);
    }
    return read;
}

List read_body(Program *program, List *lines, Scope *scope) {
    names(program, lines, scope);
    return statements(program, lines, scope);
}
