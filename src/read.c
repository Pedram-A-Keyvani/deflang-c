/* Reading a line: every way the words could group it is listed, and the one way that gives each
 * word what it takes, in the shape its words have, is the reading. A name the body sets is that variable. */
#include "deflang.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct Reading { Program *program; Scope *scope; Line *line; Tokens tokens; List **memo; char *done; long steps; } Reading;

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

/* ---- Reading a part of a line: every grouping of it is listed, and the one that fits is kept.
 * A grouping fits when each place gets what it takes and the words keep their shape:
 *  - a truth goes where a question is asked or to a step, unless it is one word or in brackets;
 *  - a choice (`if ... otherwise`) takes whole sides, and `both`, `either` and `not` whole questions;
 *  - a sign (`+ - * /`, or a comparison) joins whole phrases: `* /` before `+ -`, from the left;
 *  - a phrase that starts with a word takes all that follows it; one with places at both ends
 *    reads from the left; a word said to go `inside` others goes inside them;
 *  - a comma closes all that came before it, as far as it can.
 * One grouping left is the reading; two are an error that shows both. */
typedef struct Alt Alt;
struct Alt {
    What what;
    const char *text;   /* a literal or a name, as written */
    Word *word;         /* the word, for a phrase */
    bool naming;
    Alt *at[8];
    List items;         /* of Alt: a list's */
    Node *made;         /* NAME[K]..., read as it stands */
    int from, to, split;
    const char *canon, *pretty;
    Kinds gives;
    bool step, paren, join, open_left, open_right;
    char role, sign;    /* role: 'c' a choice, 'l' both/either/not, 's' a sign or comparison, 'q' a question, 'p' another phrase, 'o' a step or the kernel's */
};
#define MOST_READINGS 96
static List *readings(Reading *r, int from, int to);
static Node *built(Reading *r, Alt *alt);

static const char *span_text(const Reading *r, int from, int to) {
    Text out = {0};
    for (int i = from; i < to; i++) add(&out, "%s%s", i > from ? " " : "", r->tokens.at[i].kind == STRING ? form("\"%s\"", r->tokens.at[i].text) : r->tokens.at[i].text);
    return out.at ? out.at : "";
}
static void keep(Reading *r, List *list, Alt *alt) {
    for (size_t i = 0; i < list->length; i++) {
        Alt *had = list->at[i];
        if (strcmp(had->canon, alt->canon)) continue;
        /* the same grouping but for how text next to text nests: as before, a phrase that starts
         * here takes all that follows, else the last word splits */
        long a = alt->split == alt->from ? 1L << 40 : alt->split, b = had->split == had->from ? 1L << 40 : had->split;
        if (a > b) list->at[i] = alt;
        return;
    }
    if (list->length == MOST_READINGS) fail(r->line, "the line is too tangled to read: add brackets or a comma");
    push(list, alt);
}
static char sign_of(const Word *word) {
    const Tokens *p = word->patterns.at[0];
    int n;
    if (word->does != CCODE || p->length != 3 || !is_slot(p->at[0].text, &n) || !is_slot(p->at[2].text, &n)) return 0;
    const char *s = p->at[1].text;
    return !strcmp(s, "+") || !strcmp(s, "-") ? '+' : !strcmp(s, "*") || !strcmp(s, "/") ? '*' : 0;
}
static bool symbol(const Word *word) {
    for (size_t k = 0; k < word->patterns.length; k++) {
        const Tokens *p = word->patterns.at[k];
        int n;
        if (p->length == 3 && is_slot(p->at[0].text, &n) && is_slot(p->at[2].text, &n) && !isalpha((unsigned char)p->at[1].text[0])) return true;
    }
    return false;
}
static bool joins(const Word *word) {
    for (size_t k = 0; k < word->patterns.length; k++) {
        const Tokens *p = word->patterns.at[k];
        for (int t = 0; t < p->length; t++)
            if (p->at[t].kind == STRING) return true;
    }
    return false;
}
static bool logic(const Word *word) { return word->answers == ASKS_AND || word->answers == ASKS_OR || word->answers == ASKS_NOT; }
/* what a C word's place takes: a sign's numbers, and a truth only where a question is asked */
static Kinds place_takes(const Word *word, const char *given, bool step) {
    Kinds k = takes(given);
    if (k & LIST) k |= RANGE;
    if (strcmp(given, "value")) return k;
    k |= RANGE;
    if (logic(word)) return BOOL;
    if (sign_of(word)) return INT | FLOAT;
    return step || word->answers == ASKS_KIND ? k : k & ~BOOL;
}
/* a truth fills a place that does not ask for one when it is one word, or in brackets */
static bool plain_truth(const Alt *alt) { return alt->paren || alt->to - alt->from == 1; }
/* when no reading fits a line, it is read again: 1 lets any kind into a place, and running checks it
 * with its own message; 2 lets a step into a place, and the line fails saying where steps go */
static int loose;
static bool given_fits(Kinds given, Kinds wanted, const Alt *alt) {
    if (loose == 1 || (loose == 2 && alt->step) || (given & wanted)) return true;
    return (given & BOOL) && plain_truth(alt) && (wanted & ~BOOL & ANY);
}
/* what the word gives with these, or false when they do not fit it */
static bool fits(Word *word, Alt **args, const bool *special, Alt *out) {
    int n = word->takes;
    bool loop = word->does == EACH || word->does == REPEAT || word->does == WHILE;
    for (int i = 0; i < n; i++)
        if (loose != 2 && args[i] && args[i]->step && !(word->does == RULE && i == 0) && !(loop && i == n - 1)) return false;
    switch (word->does) {
    case SET: case EACH: out->step = true; return special[0];
    case REPEAT: out->step = true; return true;
    case WHILE: out->step = true; return (args[0]->gives & BOOL) != 0;
    case RULE: out->step = true; return (args[1]->gives & BOOL) != 0;
    case CHOOSE: out->gives = args[0]->gives | args[2]->gives; return (args[1]->gives & BOOL) != 0;
    case DEF:
        for (int i = 0; i < n; i++)
            if (args[i] && !special[i] && !given_fits(args[i]->gives, (ANY | RANGE) & ~BOOL, args[i])) return false;
        out->gives = ANY;
        return true;
    case CCODE: {
        bool step = false, any = false;
        for (size_t v = 0; v < word->versions.length; v++) step |= ((Version *)word->versions.at[v])->gives == NULL;
        for (size_t v = 0; v < word->versions.length; v++) {
            const Version *version = word->versions.at[v];
            bool can = true;
            for (int i = 0; i < n && can; i++)
                if (args[i] && !special[i] && !given_fits(args[i]->gives, place_takes(word, version->given[i], step), args[i])) can = false;
            if (!can) continue;
            any = true;
            if (version->gives) out->gives |= gives(version);
        }
        if (word->answers != ASKS_NOTHING && !word->adds) out->gives |= BOOL;
        out->step = any && !out->gives;
        return any;
    }
    }
    return false;
}
static char role_of(const Word *word, const Alt *made) {
    if (word->does == CHOOSE) return 'c';
    if (logic(word)) return 'l';
    if (symbol(word)) return 's';
    if (made->step || (word->does != DEF && word->does != CCODE) || joins(word)) return 'o';
    return word->does == CCODE && made->gives == BOOL ? 'q' : 'p';
}
/* whether `word`'s phrase has the fixed word `name` */
static bool has_word(const Word *word, const char *name) {
    int n;
    for (size_t k = 0; k < word->patterns.length; k++) {
        const Tokens *p = word->patterns.at[k];
        for (int t = 0; t < p->length; t++)
            if (!is_slot(p->at[t].text, &n) && !strcmp(p->at[t].text, name)) return true;
    }
    return false;
}
/* whether `word` is said to go inside phrases with a word of `host` */
static bool goes_inside(const Word *word, const Word *host) {
    for (size_t k = 0; k < word->inside.length; k++)
        if (has_word(host, word->inside.at[k])) return true;
    return false;
}
/* the shape of the words: see the top of this part */
static bool shaped(const Reading *r, const Word *word, const Tokens *pattern, Alt **args, char role) {
    int first = -1, last = -1, n;
    if (pattern->at[0].kind != STRING && is_slot(pattern->at[0].text, &n)) first = n;
    if (pattern->at[pattern->length - 1].kind != STRING && is_slot(pattern->at[pattern->length - 1].text, &n)) last = n;
    bool phrase = role == 'p' || role == 'q';
    char sign = sign_of(word);
    for (int i = 0; i < word->takes; i++) {
        const Alt *a = args[i];
        if (!a || a->paren || !a->word) continue;
        if (a->role == 'c' && !(word->does == SET || word->does == RULE || (word->does == CHOOSE && i == 2) || role == 'o' || role == 'l')) return false;
        if (a->role == 'l' && (phrase || role == 's')) return false;
        if (role == 'p' && a->role == 's' && (i == first || i == last)) return false;
        if (sign && ((sign == '*' && i == 0 && a->sign == '+') || (i == 1 && a->sign && (sign == '*' || a->sign == '+')))) return false;
        if (goes_inside(a->word, word)) continue;
        if (phrase && i == first && a->role == 'p' && a->open_right && !a->open_left) return false;
        if (phrase && first >= 0 && last >= 0 && first != last && i == last && (a->role == 'p' || a->role == 'q') && a->open_left && a->open_right) return false;
        for (int t = a->from, depth = 0; t < a->to; t++) { /* the words it goes inside stay out of its places */
            depth += step(r->tokens.at[t]);
            for (size_t k = 0; !depth && r->tokens.at[t].kind == WORD && k < word->inside.length; k++)
                if (!strcmp(r->tokens.at[t].text, word->inside.at[k])) return false;
        }
    }
    return true;
}

/* every way pattern[p..] covers tokens[t..to): where each place is; `group` ends a first place that a comma closed */
typedef struct { int from[8], to[8]; bool special[8]; int split; } Places;
static void places_of(Reading *r, Word *word, const Tokens *pattern, int p, int t, int to, int group, Places *s, List *found) {
    if (++r->steps > 4000000) fail(r->line, "the line is too tangled to read: add brackets or a comma");
    if (p == pattern->length) {
        if (t == to) { Places *copy = take(sizeof *copy); *copy = *s; push(found, copy); }
        return;
    }
    if (t >= to) return;
    Token wanted = pattern->at[p], here = r->tokens.at[t];
    int n;
    if (!is_slot(wanted.text, &n)) {
        if (!is(here, wanted.text)) return;
        int split = s->split;
        if (split < 0) s->split = t;
        places_of(r, word, pattern, p + 1, t + 1, to, -1, s, found);
        s->split = split;
        return;
    }
    if (p == 0 && group >= 0) { /* NAME, ...: the place before the comma */
        s->from[n] = t, s->to[n] = group, s->special[n] = false;
        places_of(r, word, pattern, p + 1, group + 1, to, -1, s, found);
        return;
    }
    bool one = (word->written & 1u << n) || wanted.kind == STRING || (n == 0 && (word->naming || word->does == SET || word->does == EACH));
    if (one) {
        if (wanted.kind == STRING ? here.kind != STRING : here.kind != WORD) return;
        if (n == 0 && (word->naming || word->does == SET || word->does == EACH) && variable_of(r, here.text) < 0) return;
        s->from[n] = t, s->to[n] = t + 1, s->special[n] = wanted.kind != STRING;
        int split = s->split;
        if (wanted.kind == STRING && split < 0) s->split = t;
        places_of(r, word, pattern, p + 1, t + 1, to, -1, s, found);
        s->split = split;
        return;
    }
    s->special[n] = false;
    if (p + 1 == pattern->length) {
        if (balanced(r, t, to)) s->from[n] = t, s->to[n] = to, places_of(r, word, pattern, p + 1, to, to, -1, s, found);
        return;
    }
    for (int k = t + 1; k < to; k++) {
        if (!balanced(r, t, k)) continue;
        s->from[n] = t, s->to[n] = k;
        places_of(r, word, pattern, p + 1, k, to, -1, s, found);
    }
}
static Alt *simple_alt(Reading *r, int from, int to, What what, Kinds gives) {
    Alt *alt = take(sizeof *alt);
    alt->what = what, alt->from = from, alt->to = to, alt->split = -1, alt->gives = gives;
    alt->text = r->tokens.at[from].text;
    alt->canon = alt->pretty = span_text(r, from, to);
    return alt;
}
/* the groupings of tokens[from..to) by the words of the line (only those with lines below, for `block`) */
static void phrases(Reading *r, int from, int to, bool block, int group, List *out) {
    const List *words = &r->program->words;
    for (size_t i = 0; i < words->length; i++) {
        Word *word = words->at[i];
        const char *clash;
        Word as = as_seen(r->line->source, word, &clash);
        if ((block && !as.blocks) || !sees(r->line, word)) continue;
        Word shape = *word;
        shape.naming = as.naming;
        for (size_t k = 0; k < word->patterns.length; k++) {
            Tokens pattern = *(Tokens *)word->patterns.at[k];
            if (block) pattern.length -= 2; /* for each x in y : body, with the body below */
            if (pattern.length <= 0) continue;
            int n0;
            if (group >= 0 && !(pattern.at[0].kind != STRING && is_slot(pattern.at[0].text, &n0))) continue;
            List found = {0};
            Places s = {.split = -1};
            places_of(r, &shape, &pattern, 0, from, to, group, &s, &found);
            for (size_t f = 0; f < found.length; f++) {
                Places *at = found.at[f];
                int n = word->takes;
                List *each[8] = {0};
                bool empty = false;
                for (int a = 0; a < n && !empty; a++) {
                    if (block && a == n - 1) continue; /* the lines below */
                    if (at->special[a]) { /* a name, or a word taken as written */
                        Alt *one = simple_alt(r, at->from[a], at->to[a], word->written & 1u << a ? STRING_VALUE : VARIABLE, word->written & 1u << a ? TEXT : ANY);
                        each[a] = take(sizeof(List));
                        push(each[a], one);
                        continue;
                    }
                    if (a == 0 && group >= 0) { /* closed by the comma: as in brackets */
                        List *inner = readings(r, at->from[a], at->to[a]);
                        each[a] = take(sizeof(List));
                        for (size_t q = 0; q < inner->length; q++) {
                            Alt *closed = take(sizeof *closed);
                            *closed = *(Alt *)inner->at[q];
                            closed->paren = true;
                            closed->pretty = form("(%s)", closed->pretty);
                            push(each[a], closed);
                        }
                    } else each[a] = readings(r, at->from[a], at->to[a]);
                    empty = !each[a]->length;
                }
                if (empty) continue;
                int pick[8] = {0};
                for (long combos = 0;; combos++) {
                    if (combos > 100000) fail(r->line, "the line is too tangled to read: add brackets or a comma");
                    Alt *args[8] = {0};
                    for (int a = 0; a < n; a++) args[a] = each[a] ? each[a]->at[pick[a]] : NULL;
                    Alt made = {0};
                    if (fits(&shape, args, at->special, &made)) {
                        char role = role_of(word, &made);
                        if (shaped(r, word, &pattern, args, role)) {
                            Text canon = {0}, pretty = {0};
                            bool join = joins(word);
                            add(&canon, join ? "J{" : "w%d{", word->number);
                            int slot, written = 0;
                            for (int t = 0; t < pattern.length; t++) {
                                if (!is_slot(pattern.at[t].text, &slot)) { add(&pretty, "%s%s", pretty.length ? " " : "", pattern.at[t].text); continue; }
                                Alt *arg = args[slot];
                                if (!arg) continue;
                                const char *c = arg->canon;
                                if (join && arg->join && !arg->paren) c = form("%.*s", (int)strlen(c) - 3, c + 2);
                                add(&canon, "%s%s", written++ ? "," : "", c);
                                add(&pretty, "%s%s", pretty.length ? " " : "", arg->word && !arg->paren ? form("(%s)", arg->pretty) : arg->pretty);
                            }
                            add(&canon, "}");
                            Alt *alt = take(sizeof *alt);
                            *alt = made;
                            alt->what = word->does == SET ? ASSIGN : word->does == CHOOSE ? PICK : word->does == EACH ? LOOP : word->does == REPEAT ? TIMES : word->does == WHILE ? WHILE_LOOP : word->does == RULE ? RULE_LINE : CALL;
                            alt->word = word, alt->naming = as.naming, alt->from = from, alt->to = to, alt->split = at->split;
                            memcpy(alt->at, args, sizeof args);
                            alt->canon = canon.at, alt->pretty = pretty.at, alt->join = join, alt->role = role, alt->sign = sign_of(word);
                            alt->open_left = pattern.at[0].kind != STRING && is_slot(pattern.at[0].text, &slot);
                            alt->open_right = pattern.at[pattern.length - 1].kind != STRING && is_slot(pattern.at[pattern.length - 1].text, &slot);
                            keep(r, out, alt);
                        }
                    }
                    int a = 0;
                    while (a < n && (!each[a] || ++pick[a] == (int)each[a]->length)) { if (each[a]) pick[a] = 0; a++; }
                    if (a == n) break;
                }
            }
        }
    }
}
/* a literal, a name, NAME[K]..., (...) or [...]: or nothing */
static void simple(Reading *r, int from, int to, List *out) {
    Token *token = &r->tokens.at[from];
    if (to - from == 1) {
        if (token->kind == NUMBER) push(out, simple_alt(r, from, to, strchr(token->text, '.') ? REAL : INTEGER, strchr(token->text, '.') ? FLOAT : INT));
        if (token->kind == STRING) push(out, simple_alt(r, from, to, STRING_VALUE, TEXT));
        if (token->kind == WORD && variable_of(r, token->text) >= 0) push(out, simple_alt(r, from, to, VARIABLE, ANY));
        if (out->length) return;
    }
    if (to - from >= 4 && is(r->tokens.at[from + 1], "[") && is(r->tokens.at[to - 1], "]")) {
        Node *n = indexed(r, from, to);
        if (n) {
            Alt *alt = simple_alt(r, from, to, CALL, ANY);
            alt->made = n;
            push(out, alt);
            return;
        }
    }
    if (to - from >= 2 && is(*token, "(") && is(r->tokens.at[to - 1], ")") && balanced(r, from + 1, to - 1)) {
        List *inner = readings(r, from + 1, to - 1);
        for (size_t i = 0; i < inner->length; i++) {
            Alt *alt = take(sizeof *alt);
            *alt = *(Alt *)inner->at[i];
            alt->paren = true;
            alt->pretty = form("(%s)", alt->pretty);
            push(out, alt);
        }
        return;
    }
    if (to - from >= 2 && is(*token, "[") && is(r->tokens.at[to - 1], "]") && balanced(r, from + 1, to - 1)) {
        Alt *list = simple_alt(r, from, to, LIST_VALUE, LIST);
        Text canon = {0}, pretty = {0};
        add(&canon, "["), add(&pretty, "[");
        for (int start = from + 1, at = start, depth = 0; to - from > 2 && at < to; at++) {
            depth += step(r->tokens.at[at]);
            if (at < to - 1 && (depth || !is(r->tokens.at[at], ","))) continue;
            Node *item = at > start ? expression(r, start, at) : NULL; /* each item is read alone */
            if (!item) return;
            Alt *one = simple_alt(r, start, at, CALL, ANY);
            one->made = item;
            push(&list->items, one);
            add(&canon, "%s%s", start > from + 1 ? "," : "", span_text(r, start, at));
            add(&pretty, "%s%s", start > from + 1 ? ", " : "", span_text(r, start, at));
            start = at + 1;
        }
        add(&canon, "]"), add(&pretty, "]");
        list->canon = canon.at, list->pretty = pretty.at;
        push(out, list);
    }
}
static List *readings(Reading *r, int from, int to) {
    size_t key = (size_t)from * (r->tokens.length + 1) + to;
    if (r->done[key]) return r->memo[key];
    r->done[key] = 1;
    List *out = r->memo[key] = take(sizeof(List));
    if (from >= to) return out;
    simple(r, from, to, out);
    if (out->length) return out;
    /* a comma closes all that came before it, as far as it can: the last one at the top of this part */
    int comma = -1;
    for (int i = from, depth = 0; i < to; i++) {
        depth += step(r->tokens.at[i]);
        if (!depth && is(r->tokens.at[i], ",")) comma = i;
    }
    if (comma > from) phrases(r, from, to, false, comma, out);
    if (!out->length) phrases(r, from, to, false, -1, out);
    return out;
}
static Node *built(Reading *r, Alt *alt) {
    if (alt->made) {
        if (!alt->made->to) alt->made->from = alt->from, alt->made->to = alt->to;
        return alt->made;
    }
    Node *n;
    if (!alt->word) {
        if (alt->what == LIST_VALUE) {
            n = node(LIST_VALUE, NULL, alt->items.length);
            for (size_t i = 0; i < alt->items.length; i++) n->at[i] = built(r, alt->items.at[i]);
        } else {
            n = node(alt->what, alt->text, 0);
            if (alt->what == VARIABLE) n->variable = variable_of(r, alt->text);
        }
    } else {
        n = node(alt->what, NULL, alt->word->takes);
        for (int i = 0; i < alt->word->takes; i++) n->at[i] = alt->at[i] ? built(r, alt->at[i]) : NULL;
        const char *clash;
        as_seen(r->line->source, alt->word, &clash);
        if (clash) fail(r->line, "%s change a word of this line differently (%s:%d): change it in this file to choose", clash, strrchr(alt->word->line->file, '/') ? strrchr(alt->word->line->file, '/') + 1 : alt->word->line->file, alt->word->line->number);
        n->word = alt->word->written ? made_for(r, alt->word, n->at) : alt->word;
        n->naming = alt->naming;
    }
    n->from = alt->from, n->to = alt->to;
    return n;
}
/* the first words where two readings of the same grouping differ */
static bool unlike(Alt **a, Alt **b) {
    if ((*a)->word != (*b)->word) return true;
    if (!(*a)->word) return false;
    for (int i = 0; i < (*a)->word->takes; i++) {
        Alt *x = (*a)->at[i], *y = (*b)->at[i];
        if (x && y && unlike(&x, &y)) { *a = x, *b = y; return true; }
    }
    return false;
}
/* the one reading among these; NULL for none; an error for two */
static Node *chosen(Reading *r, List *found) {
    if (!found->length) return NULL;
    if (found->length > 1 && loose != 2) {
        Alt *a = found->at[0], *b = found->at[1];
        if (!strcmp(a->pretty, b->pretty)) unlike(&a, &b);
        if (!strcmp(a->pretty, b->pretty) && a->word && b->word && a->word != b->word)
            fail(r->line, "two words read this equally well: %s:%d and %s:%d", a->word->line->file, a->word->line->number, b->word->line->file, b->word->line->number);
        fail(r->line, "this line reads two ways: %s, and %s. Say which with brackets, a comma, or a name for a part", a->pretty, b->pretty);
    }
    return built(r, found->at[0]);
}
static Node *expression(Reading *r, int from, int to) { return chosen(r, readings(r, from, to)); }
/* the lines below a line that is not a question: a word that runs them */
static Node *phrase(Reading *r, int from, int to, bool block) {
    List found = {0};
    phrases(r, from, to, block, -1, &found);
    return chosen(r, &found);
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
        for (loose = 1; !statement->node && loose <= 2; loose++) r = read_whole(program, scope, line, statement);
        if (loose == 3 && statement->node) in_place(line, statement->node, !statement->question), statement->node = NULL; /* says where steps go */
        loose = 0;
        if (!statement->node) {
            const char *close = suggest(program, line);
            if (*close) note(copy(close, strlen(close) - 1));
            fail(line, "cannot read this line: no word fits it, or it uses a name that is never set");
        }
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
