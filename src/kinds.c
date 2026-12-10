/* Working out kinds. It knows nothing about particular words: a C word says what it
 * takes and gives in its `given` lines, and a def-lang word is followed into its body,
 * once for each combination of kinds it is given. It repeats until nothing is new. */
#include "deflang.h"
#include <string.h>

Kinds takes(const char *kind) {
    static const struct { const char *name; Kinds kinds; } known[] = {{"value", ANY}, {"int", INT}, {"float", FLOAT}, {"bool", BOOL}, {"text", TEXT}, {"list", LIST}, {"table", TABLE}, {"range", RANGE}};
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (!strcmp(kind, known[i].name)) return known[i].kinds;
    return NOTHING;
}
Kinds gives(const Version *version) {
    if (!version->gives) return NOTHING;
    Kinds kinds = 0;
    for (size_t i = 0; i < version->among.length; i++) kinds |= takes(version->among.at[i]);
    return kinds;
}

int version_for(const Word *word, const Kinds *given, bool *certain) {
    for (size_t k = 0; k < word->versions.length; k++) {
        const Version *version = word->versions.at[k];
        bool can = true, sure = true;
        for (int n = 0; n < word->takes; n++) {
            Kinds accepted = takes(version->given[n]);
            can &= (given[n] & accepted) != 0;
            sure &= (given[n] & ~accepted) == 0;
        }
        if (can) {
            if (certain) *certain = sure;
            return k;
        }
    }
    return -1;
}
/* every version a call can reach gives what it gives */
/* what a variable can hold: a shared one, whatever any body puts in it */
static Kinds *variable(Instance *instance, size_t n) {
    Global *global = global_of(&instance->body->scope, n);
    return global ? &global->kinds : &instance->variables[n];
}

/* the body of a word, or of the program when `word` is NULL */
static void read_one(Program *program, Word *word, Body *body) {
    for (int n = 0; word && n < word->takes; n++) push(&body->scope.names, (void *)word->names[n]);
    body->scope.parameters = word ? word->takes : 0;
    body->first = node_count() + 1;
    body->lines = read_body(program, word ? &word->line->below : &program->main, &body->scope);
    body->last = node_count();
}

static Kinds given_back(const Word *word, const Kinds *given) {
    Kinds result = 0;
    for (size_t k = 0; k < word->versions.length; k++) {
        const Version *version = word->versions.at[k];
        bool can = true, sure = true;
        for (int n = 0; n < word->takes; n++) {
            Kinds accepted = takes(version->given[n]);
            can &= (given[n] & accepted) != 0;
            sure &= (given[n] & ~accepted) == 0;
        }
        if (can) result |= gives(version);
        if (can && sure) break;
    }
    return result;
}

static bool node_reaches_def(const Node *node) {
    if (!node) return false;
    if (node->what == CALL && node->word->does == DEF) return true;
    for (int i = 0; i < node->length; i++)
        if (node_reaches_def(node->at[i])) return true;
    return reaches_def(&node->block);
}
bool reaches_def(const List *statements) {
    for (size_t i = 0; i < statements->length; i++) {
        const Statement *s = statements->at[i];
        if (node_reaches_def(s->node) || reaches_def(&s->block)) return true;
    }
    return false;
}
/* Such a word cannot call itself, and its C words pick a version as they run, as a C word that
 * takes any value does: one function for all the kinds it is given costs no more than one for
 * each, and saves the caller a choice by the tags. */
bool thin(Program *program, Word *word) {
    if (word->does != DEF) return false;
    if (!word->body) read_one(program, word, word->body = take(sizeof(Body)));
    return !reaches_def(&word->body->lines);
}

int combinations(const Kinds *given, int count) {
    int total = 1;
    for (int n = 0; n < count && total <= MOST; n++) total *= __builtin_popcount(given[n]);
    return total;
}
void combination(const Kinds *given, int count, int n, Kinds *one) {
    for (int a = 0; a < count; a++) {
        int choices = __builtin_popcount(given[a]), pick = n % choices;
        n /= choices;
        Kinds left = given[a];
        while (pick--) left &= left - 1;
        one[a] = left & -left;
    }
}

Instance *instance_for(Types *types, Word *word, const Kinds *given) {
    for (size_t i = 1; i < types->instances.length; i++) {
        Instance *instance = types->instances.at[i];
        if (instance->word == word && !memcmp(instance->given, given, word->takes * sizeof *given)) return instance;
    }
    Instance *instance = take(sizeof *instance);
    if (!word->body) read_one(types->program, word, word->body = take(sizeof(Body)));
    instance->word = word, instance->body = word->body, instance->number = types->instances.length;
    instance->given = take(word->takes * sizeof *given);
    memcpy(instance->given, given, word->takes * sizeof *given);
    instance->variables = take(word->body->scope.names.length * sizeof(Kinds));
    memcpy(instance->variables, given, word->takes * sizeof *given);
    instance->nodes = take((word->body->last - word->body->first + 1) * sizeof(Kinds));
    push(&types->instances, instance);
    types->changed = true;
    return instance;
}

Kinds kinds_of(const Instance *instance, const Node *node) {
    int n = node->id - instance->body->first;
    return n >= 0 && node->id <= instance->body->last ? instance->nodes[n] : 0;
}
static void more(Types *types, Kinds *into, Kinds kinds) {
    if (kinds & ~*into) *into |= kinds, types->changed = true;
}
static Kinds listed(Kinds kinds) { return kinds & RANGE ? (kinds & ~RANGE) | LIST : kinds; }

static Kinds statements(Types *types, Instance *instance, List *lines, Kinds result);
/* Only questions made of questions about names and written values are answered: they do
 * nothing but answer, so leaving them out of the app changes nothing. */
Answer answered(const Instance *instance, const Node *node) {
    if (node->what != CALL || node->word->answers == ASKS_NOTHING) return NOT_ASKED;
    const Word *word = node->word;
    if (word->answers == ASKS_KIND) {
        const Node *about = node->at[0];
        if (about->what != VARIABLE && about->what != INTEGER && about->what != REAL && about->what != STRING_VALUE) return NOT_ASKED;
        Kinds kinds = instance->nodes[about->id - instance->body->first];
        return !kinds ? NOT_YET : !(kinds & ~word->asks) ? YES : !(kinds & word->asks) ? NO : AT_RUN;
    }
    Answer a = answered(instance, node->at[0]);
    if (word->answers == ASKS_NOT) return a == YES ? NO : a == NO ? YES : a;
    Answer b = answered(instance, node->at[1]), settles = word->answers == ASKS_AND ? NO : YES;
    if (a == NOT_ASKED || b == NOT_ASKED) return NOT_ASKED;
    if (a == settles || b == settles) return settles;
    if (a == NOT_YET || b == NOT_YET) return NOT_YET;
    return a == AT_RUN || b == AT_RUN ? AT_RUN : a;
}

static Kinds expression(Types *types, Instance *instance, Node *node, bool ranges) {
    Kinds kinds = 0, given[8];
    switch (node->what) {
    case INTEGER: kinds = INT; break;
    case REAL: kinds = FLOAT; break;
    case STRING_VALUE: kinds = TEXT; break;
    case VARIABLE: kinds = *variable(instance, node->variable); break;
    case LIST_VALUE:
        for (int i = 0; i < node->length; i++) expression(types, instance, node->at[i], false);
        kinds = LIST;
        break;
    case ASSIGN:
        more(types, variable(instance, node->at[0]->variable), expression(types, instance, node->at[1], false));
        kinds = NOTHING;
        break;
    case PICK: { /* a part that can never be chosen gives nothing, and is not written */
        expression(types, instance, node->at[1], false);
        Answer answer = answered(instance, node->at[1]);
        if (answer != NO && answer != NOT_YET) kinds |= expression(types, instance, node->at[0], false);
        if (answer != YES && answer != NOT_YET) kinds |= expression(types, instance, node->at[2], false);
        break;
    }
    case RULE_LINE: { /* ACTION when QUESTION: the action's value is what the word gives */
        kinds = NOTHING;
        expression(types, instance, node->at[1], false);
        Answer answer = answered(instance, node->at[1]);
        if (answer == NO || answer == NOT_YET) break;
        Kinds action = expression(types, instance, node->at[0], false);
        if (action && instance != types->instances.at[0]) more(types, &instance->result, listed(action));
        break;
    }
    case LOOP: {
        Kinds items = expression(types, instance, node->at[1], true), item = 0;
        if (items & RANGE) item |= INT;
        if (items & (TEXT | TABLE)) item |= TEXT;
        if (items & LIST) item |= ANY; /* what lists hold is not followed */
        more(types, variable(instance, node->at[0]->variable), item);
        if (node->length > 2 && node->at[2]) expression(types, instance, node->at[2], false);
        statements(types, instance, &node->block, 0);
        kinds = NOTHING;
        break;
    }
    case TIMES:
    case WHILE_LOOP:
        expression(types, instance, node->at[0], false);
        if (node->length > 1 && node->at[1]) expression(types, instance, node->at[1], false);
        statements(types, instance, &node->block, 0);
        kinds = NOTHING;
        break;
    case CALL: {
        Word *word = node->word;
        bool reached = true;
        for (int n = 0; n < word->takes; n++) {
            given[n] = node->naming && !n ? TEXT : expression(types, instance, node->at[n], false);
            reached &= given[n] != 0;
        }
        if (!reached) break;
        if (word->does == CCODE) kinds = given_back(word, given);
        else if (thin(types->program, word)) kinds = instance_for(types, word, given)->result;
        else if (combinations(given, word->takes) <= MOST)
            for (int c = 0, all = combinations(given, word->takes); c < all; c++) {
                Kinds one[8];
                combination(given, word->takes, c, one);
                kinds |= instance_for(types, word, one)->result;
            }
        else {
            for (int n = 0; n < word->takes; n++) given[n] = ANY;
            kinds = instance_for(types, word, given)->result;
        }
        if (!ranges) kinds = listed(kinds);
        if (node->naming) {
            more(types, variable(instance, node->at[0]->variable), listed(kinds));
            kinds = NOTHING;
        }
        break;
    }
    }
    int n = node->id - instance->body->first;
    more(types, &instance->nodes[n], kinds);
    return instance->nodes[n];
}

/* what a body can give, going in with `result`: the value of the last line that has one */
static Kinds statements(Types *types, Instance *instance, List *lines, Kinds result) {
    for (size_t i = 0; i < lines->length; i++) {
        Statement *s = lines->at[i];
        Kinds kinds = expression(types, instance, s->node, false);
        if (s->question) result |= statements(types, instance, &s->block, result);
        else if (!(kinds & NOTHING) && kinds) result = kinds;
        else result |= kinds & ~NOTHING;
    }
    return result;
}

static bool speaks_of_the_kernel(const List *lines, const char *name) {
    for (size_t i = 0; i < lines->length; i++) {
        const Line *line = lines->at[i];
        if (reaching(line->text, name) || speaks_of_the_kernel(&line->below, name)) return true;
    }
    return false;
}
bool is_template(const Word *word) { return word->written && speaks_of_the_kernel(&word->line->below, word->line->source->kernel); }

Body *read_all(Program *program) {
    Body *main = take(sizeof(Body));
    /* every body is read first: the words', the program's, then those made while reading */
    for (size_t i = 0; i <= program->words.length + program->made.length; i++) {
        Word *word = i < program->words.length ? program->words.at[i] : i > program->words.length ? program->made.at[i - program->words.length - 1] : NULL;
        if (word && word->does != DEF) continue;
        if (word && i < program->words.length && is_template(word)) continue; /* only what is made of it is read */
        if (word && program->reached_only) continue; /* read when first called */
        read_one(program, word, word ? (word->body = take(sizeof(Body))) : main);
    }
    return main;
}
Types *work_out(Program *program) {
    Types *types = take(sizeof *types);
    types->program = program;
    Instance *main = take(sizeof *main);
    main->body = read_all(program);
    main->variables = take(main->body->scope.names.length * sizeof(Kinds));
    main->nodes = take((main->body->last - main->body->first + 1) * sizeof(Kinds));
    push(&types->instances, main);
    do {
        types->changed = false;
        for (size_t i = 0; i < types->instances.length; i++) { /* it grows as calls are found */
            Instance *instance = types->instances.at[i];
            Kinds result = statements(types, instance, &instance->body->lines, i ? NOTHING : 0);
            if (i) more(types, &instance->result, result);
        }
    } while (types->changed);
    return types;
}

static const char *named(Kinds kinds) {
    static const char *names[] = {"nothing", "bool", "int", "float", "text", "list", "table", "range"};
    Text out = {0};
    if (!kinds) return "never reached";
    if (kinds == ANY) return "any value";
    for (int k = 0; k < 8; k++)
        if (kinds & (NOTHING << k)) add(&out, "%s%s", out.length ? " or " : "", names[k]);
    return out.at;
}
char *report(const Types *types) {
    Text out = {0};
    for (size_t i = 0; i < types->instances.length; i++) {
        Instance *instance = types->instances.at[i];
        Scope *scope = &instance->body->scope;
        if (!i) add(&out, "the program\n");
        else { /* its phrase, with the kinds it is for */
            Tokens *pattern = instance->word->patterns.at[0];
            for (int t = 0, n; t < pattern->length; t++)
                if (is_slot(pattern->at[t].text, &n)) add(&out, "%s(%s)", t ? " " : "", named(instance->given[n]));
                else add(&out, "%s%s", t ? " " : "", pattern->at[t].text);
            add(&out, "  gives %s\n", instance->result ? named(instance->result) : "never");
        }
        for (size_t n = scope->parameters; n < scope->names.length; n++)
            add(&out, "    %s: %s\n", (char *)scope->names.at[n], named(*variable(instance, n)));
    }
    return out.at;
}
