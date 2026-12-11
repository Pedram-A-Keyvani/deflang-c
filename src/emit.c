/* Writing C. Where a value can only be a whole number, a number or a truth, it is a
 * plain C one; anything else is a dl_value. A function borrows what it is given, and
 * what it gives is the caller's. */
#include "deflang.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>

typedef struct { Program *program; Types *types; Instance *instance; Text out, fixed, setup; Line *line; int next, site, texts; bool through; bool calls; /* the line being written calls a def-lang word */
                 List open; /* the lists that the loops being written hold */ const Node *root; /* the line's */ bool ends; /* a rule ends the word */ } Writer;
typedef struct { const char *name; bool owned; Kinds kinds; } Value;

static bool plain(Kinds kinds) { return kinds == INT || kinds == FLOAT || kinds == BOOL; }
static const char *held(Kinds kinds) { return kinds == INT ? "int64_t" : kinds == FLOAT ? "double" : kinds == BOOL ? "bool" : "dl_value"; }
static const char *empty(Kinds kinds) { return plain(kinds) ? "0" : "dl_nothing()"; }
static const char *tag_of(Kinds kind) {
    static const char *tags[] = {"DL_UNSET", "DL_NOTHING", "DL_BOOL", "DL_INT", "DL_FLOAT", "DL_TEXT", "DL_LIST", "DL_TABLE", "DL_RANGE"};
    return tags[__builtin_ctz(kind)];
}
static const char *field(Kinds kind) { return kind == FLOAT ? "f" : kind == TEXT ? "text" : kind == LIST ? "list" : kind == TABLE ? "table" : "i"; }
static const char *box(const char *name, Kinds kinds) { return plain(kinds) ? form("dl_%s(%s)", kinds == INT ? "int" : kinds == FLOAT ? "float" : "bool", name) : name; }
/* `value` as a name of kinds `to` holds it; a kind worked out wrongly stops the program */
static const char *as(Value value, Kinds to) {
    if (plain(to)) return value.kinds == to ? value.name : form("dl_sure(%s, %s).as.%s", box(value.name, value.kinds), tag_of(to), field(to));
    return box(value.name, value.kinds);
}

static const char *quoted(const char *text) {
    Text out = {0};
    add(&out, "\"");
    for (const unsigned char *s = (const unsigned char *)text; *s; s++) {
        if (*s == '"' || *s == '\\') add(&out, "\\%c", *s);
        else if (*s < 32 || *s >= 127 || *s == '?') add(&out, "\\%03o", *s);
        else add(&out, "%c", *s);
    }
    add(&out, "\"");
    return out.at;
}
static bool in_library(Writer *w, const char *file) { (void)w; return in_package(file); }
static const char *site(Writer *w) {
    if (w->through) return "where"; /* an error is reported where this word is used */
    int n = w->site++;
    bool library = in_library(w, w->line->file);
    const char *read = library ? NULL : read_as(w->program, w->line, w->root);
    add(&w->fixed, "static const dl_site site%d = {%s, %d, %s, %d, %s};\n", n, quoted(w->line->file), w->line->number, quoted(w->line->text), library, read ? quoted(read) : "0");
    return form("&site%d", n);
}
static Value fresh(Writer *w, Kinds kinds, const char *value) {
    const char *name = form("t%d", w->next++);
    add(&w->out, "%s %s = %s;\n", held(kinds), name, value);
    return (Value){name, !plain(kinds), kinds};
}
static void release(Writer *w, Value v) { if (v.owned && !plain(v.kinds)) add(&w->out, "dl_drop(%s);\n", v.name); }
/* a value of the caller's own, held as `to` is */
static const char *owned(Writer *w, Value v, Kinds to) {
    const char *converted = as(v, to);
    if (plain(to) || plain(v.kinds) || v.owned) return converted;
    return fresh(w, to, form("dl_keep(%s)", converted)).name;
}
static Value text(Writer *w, const char *written) {
    int n = w->texts++;
    add(&w->fixed, "__attribute__((used)) static dl_value text%d;\n", n);
    add(&w->setup, "text%d = dl_fixed(%s, %zu);\n", n, quoted(written), strlen(written));
    return (Value){form("text%d", n), false, TEXT};
}

/* marks the shared names that a word's lines can set: a line that calls one must hold what it reads */
static void set_by(const Scope *scope, List *statements);
static void set_in(const Scope *scope, Node *node) {
    if (!node) return;
    if (node->what == ASSIGN || node->what == LOOP || (node->what == CALL && node->naming)) {
        Global *global = global_of(scope, node->at[0]->variable);
        if (global) global->set_by_words = true;
    }
    for (int i = 0; i < node->length; i++) set_in(scope, node->at[i]);
    set_by(scope, &node->block);
}
static void set_by(const Scope *scope, List *statements) {
    for (size_t i = 0; i < statements->length; i++) {
        Statement *s = statements->at[i];
        set_in(scope, s->node);
        set_by(scope, &s->block);
    }
}

static Kinds variable_kinds(Writer *w, int n) {
    Global *global = global_of(&w->instance->body->scope, n);
    return global ? global->kinds : w->instance->variables[n];
}
static Value emit(Writer *w, Node *node, bool ranges);
static void block(Writer *w, List *statements, Kinds result);

static void set(Writer *w, int n, Value value) { /* takes `value` over */
    Kinds kinds = variable_kinds(w, n);
    const char *new = as(value, kinds);
    if (plain(kinds)) add(&w->out, "v%d = %s; has%d = true;\n", n, new, n);
    else add(&w->out, "{ dl_value old = v%d; v%d = %s; dl_drop(old); }\n", n, n, new);
}
static bool sets(List *statements, int number);
static bool node_sets(Node *node, int number) {
    if (!node) return false;
    if ((node->what == ASSIGN || (node->what == CALL && node->naming)) && node->at[0]->variable == number) return true;
    for (int i = 0; i < node->length; i++)
        if (node_sets(node->at[i], number)) return true;
    return sets(&node->block, number);
}
static bool sets(List *statements, int number) {
    for (size_t i = 0; i < statements->length; i++) {
        Statement *s = statements->at[i];
        if (node_sets(s->node, number) || sets(&s->block, number)) return true;
    }
    return false;
}
static const char *truth(Value v) { return plain(v.kinds) ? form("(%s != 0)", v.name) : form("dl_truth(%s)", v.name); }

static void loop(Writer *w, Node *node) {
    int item = node->at[0]->variable;
    const char *where = site(w);
    Value found = emit(w, node->at[1], true);
    const char *items = owned(w, found, plain(found.kinds) ? ANY : found.kinds); /* kept: the body may set the name it came from */
    int n = w->next++;
    if (found.kinds == RANGE) { /* only counting: no values to make */
        add(&w->out, "for (int64_t first%d = %s.as.range->first, last%d = %s.as.range->last, item%d = first%d;; item%d += last%d >= first%d ? 1 : -1) {\n", n, items, n, items, n, n, n, n, n);
        set(w, item, (Value){form("item%d", n), false, INT});
    } else {
        add(&w->out, "for (size_t at%d = 0, size%d = 0;;) {\ndl_value item%d;\nif (!dl_next(%s, &at%d, &size%d, &item%d, %s)) break;\n", n, n, n, items, n, n, n, where);
        set(w, item, (Value){form("item%d", n), true, ANY});
    }
    Node *after = node->length > 2 ? node->at[2] : NULL; /* what follows the colon */
    push(&w->open, (void *)items);
    if (after) release(w, emit(w, after, false));
    else block(w, &node->block, 0);
    w->open.length--;
    /* the name is each item of a list: setting it replaces the item */
    if (found.kinds != RANGE && (node_sets(after, item) || sets(&node->block, item)))
        add(&w->out, "dl_replace(%s, at%d - 1, %s);\n", items, n, box(form("v%d", item), variable_kinds(w, item)));
    if (found.kinds == RANGE) add(&w->out, "if (item%d == last%d) break;\n", n, n);
    add(&w->out, "}\ndl_drop(%s);\n", items);
}

/* repeat A0 times, and repeat while A0: what follows the colon, or the lines below, runs each time */
static void body_of(Writer *w, Node *node) {
    Node *after = node->length > 1 ? node->at[1] : NULL;
    if (after) release(w, emit(w, after, false));
    else block(w, &node->block, 0);
}
static void times(Writer *w, Node *node) {
    const char *where = site(w);
    Value count = emit(w, node->at[0], false);
    int n = w->next++;
    add(&w->out, "int64_t count%d = %s;\n", n, count.kinds == INT ? count.name : form("dl_times(%s, %s)", box(count.name, count.kinds), where));
    release(w, count);
    add(&w->out, "for (int64_t again%d = 0; again%d < count%d; again%d++) {\n", n, n, n, n);
    body_of(w, node);
    add(&w->out, "}\n");
}
static void repeat_while(Writer *w, Node *node) {
    int n = w->next++;
    add(&w->out, "for (;;) {\n");
    Value question = emit(w, node->at[0], false);
    add(&w->out, "bool go%d = %s;\n", n, truth(question));
    release(w, question);
    add(&w->out, "if (!go%d) break;\n", n);
    body_of(w, node);
    add(&w->out, "}\n");
}

/* A library word that calls no def-lang word cannot call itself, so its calls need no
 * count of depth, and it is handed the place that uses it: no cost while running. */
static bool calls_def(const Node *node) {
    if (!node) return false;
    if (node->what == CALL && node->word->does == DEF) return true;
    for (int i = 0; i < node->length; i++)
        if (calls_def(node->at[i])) return true;
    for (size_t i = 0; i < node->block.length; i++)
        if (calls_def(((Statement *)node->block.at[i])->node) || ((Statement *)node->block.at[i])->block.length) return true;
    return false;
}
static bool through(Writer *w, const Instance *instance) {
    if (!in_library(w, instance->word->line->file)) return false;
    return !reaches_def(&instance->body->lines);
}

/* a def-lang word: straight to the function for the kinds, or a choice by the tags */
static Value call(Writer *w, Node *node, Value *values, Kinds result) {
    Word *word = node->word;
    Kinds given[8];
    for (int n = 0; n < word->takes; n++) given[n] = values[n].kinds;
    int all = thin(w->program, word) ? 1 : combinations(given, word->takes);
    bool one_for_all = all == 1 && combinations(given, word->takes) > 1;
    const char *where = site(w);
    Value out = fresh(w, result, empty(result));
    Kinds any[8];
    for (int n = 0; n < word->takes; n++) any[n] = all <= MOST ? 0 : ANY;
    if (one_for_all) memcpy(any, given, sizeof any);
    else if (all <= MOST) combination(given, word->takes, 0, any);
    bool handed = through(w, instance_for(w->types, word, any));
    if (!handed && in_library(w, word->line->file) && !in_library(w, w->line->file)) add(&w->out, "dl_user = %s;\n", where);
    if (!handed) add(&w->out, "dl_enter(%s);\n", where);
    for (int c = 0; c < (all <= MOST ? all : 1); c++) {
        Kinds one[8];
        if (one_for_all) memcpy(one, given, sizeof one);
        else if (all <= MOST) combination(given, word->takes, c, one);
        else for (int n = 0; n < word->takes; n++) one[n] = ANY;
        Instance *to = instance_for(w->types, word, one);
        Text test = {0}, passed = {0};
        for (int n = 0; n < word->takes; n++) {
            if (all <= MOST && one[n] != given[n]) add(&test, "%s%s.tag == %s", test.length ? " && " : "", values[n].name, tag_of(one[n]));
            add(&passed, "%s%s", n || handed ? ", " : "", as(values[n], one[n]));
        }
        if (all > 1 && all <= MOST) add(&w->out, "%sif (%s) ", c ? "else " : "", test.at);
        Value got = {form("f%d(%s%s)", to->number, handed ? where : "", passed.length ? passed.at : ""), true, to->result};
        add(&w->out, "{ %s got = %s; %s = %s; }\n", held(to->result), got.name, out.name, as((Value){"got", true, to->result}, result));
    }
    if (all > 1 && all <= MOST) add(&w->out, "else dl_error(%s, \"the compiler mistook a kind\");\n", where);
    if (!handed) add(&w->out, "dl_leave();\n");
    return out;
}

/* Whole numbers that cannot reach 2^61 either way: a sum or difference of two of them fits in
 * 64 bits, so a word that `answers +` or `answers -` is C's own + or - for them, with no check,
 * and GCC can count a loop's turns ahead and run it several items at a time.
 * A name of a word's own is such a number when every line that sets it gives a number written
 * as text of at most 2^32 either way, itself, or itself plus or minus 1, as `count is count + 1`.
 * From 2^32 it takes 2^61 - 2^32 steps of one to reach 2^61: more than 70 years at a billion a
 * second, which no app runs. */
#define SMALL_START (INT64_C(1) << 32)
#define SMALL (INT64_C(1) << 61)
static bool literal_within(const Node *node, int64_t most) {
    if (node->what != INTEGER) return false;
    errno = 0;
    long long n = strtoll(node->text, NULL, 10);
    return !errno && n <= most && n >= -most;
}
static bool is_name(const Node *node, int n) { return node->what == VARIABLE && node->variable == n; }
static bool a_step(const Node *node, int n) { /* what a line may set the name n to */
    if (literal_within(node, SMALL_START) || is_name(node, n)) return true;
    if (node->what == PICK) return a_step(node->at[0], n) && a_step(node->at[2], n);
    if (node->what != CALL || !node->word->adds || node->naming) return false;
    const Node *one = node->at[1], *other = node->at[0];
    if (is_name(other, n) && one->what == INTEGER && !strcmp(one->text, "1")) return true;
    return node->word->adds == '+' && is_name(one, n) && other->what == INTEGER && !strcmp(other->text, "1");
}
static bool lines_only_step(const List *statements, int n);
static bool only_steps(const Node *node, int n) { /* whether the lines under it set n only by steps */
    if (!node) return true;
    if (node->what == ASSIGN && node->at[0]->variable == n && !a_step(node->at[1], n)) return false;
    if (node->what == LOOP && node->at[0]->variable == n) return false;
    if (node->what == CALL && node->naming && node->at[0]->variable == n) return false;
    for (int i = node->what == ASSIGN || node->what == LOOP || node->naming ? 1 : 0; i < node->length; i++)
        if (!only_steps(node->at[i], n)) return false;
    return lines_only_step(&node->block, n);
}
static bool lines_only_step(const List *statements, int n) {
    for (size_t i = 0; i < statements->length; i++) {
        const Statement *s = statements->at[i];
        if (!only_steps(s->node, n) || !lines_only_step(&s->block, n)) return false;
    }
    return true;
}
static bool small(Writer *w, const Node *node) {
    if (literal_within(node, SMALL)) return true;
    if (node->what != VARIABLE) return false;
    int n = node->variable;
    const Scope *scope = &w->instance->body->scope;
    return n >= scope->parameters && !global_of(scope, n) && variable_kinds(w, n) == INT && lines_only_step(&w->instance->body->lines, n);
}

/* a C word: the version the kinds are sure to get, or the function that picks while running */
static Value native_call(Writer *w, Node *node, Value *values, Kinds result) {
    Word *word = node->word;
    Kinds given[8];
    for (int n = 0; n < word->takes; n++) given[n] = values[n].kinds;
    bool certain = false;
    int k = version_for(word, given, &certain);
    Text passed = {0};
    add(&passed, "%s", site(w));
    if (k < 0 || !certain) {
        for (int n = 0; n < word->takes; n++) add(&passed, ", %s", box(values[n].name, values[n].kinds));
        Value got = fresh(w, ANY, form("word%d(%s)", word->number, passed.at));
        if (!plain(result)) return (Value){got.name, true, result};
        return fresh(w, result, as(got, result));
    }
    if (word->adds && values[0].kinds == INT && values[1].kinds == INT && small(w, node->at[0]) && small(w, node->at[1]))
        return fresh(w, INT, form("(%s %c %s)", as(values[0], INT), word->adds, as(values[1], INT)));
    Version *version = word->versions.at[k];
    for (int n = 0; n < word->takes; n++) {
        Kinds wanted = takes(version->given[n]);
        if (wanted == ANY || wanted == RANGE) add(&passed, ", %s", box(values[n].name, values[n].kinds));
        else if (plain(wanted)) add(&passed, ", %s", as(values[n], wanted));
        else add(&passed, ", %s.as.%s", values[n].kinds == wanted ? values[n].name : form("dl_sure(%s, %s)", values[n].name, tag_of(wanted)), field(wanted));
    }
    const char *made = form("word%d_%d(%s)", word->number, k, passed.at);
    if (!version->gives) {
        add(&w->out, "%s;\n", made);
        return (Value){"dl_nothing()", false, NOTHING};
    }
    Kinds back = takes(version->gives); /* how C holds it */
    if (back == TEXT || back == LIST || back == TABLE) made = form("dl_of_%s(%s)", back == TEXT ? "text" : back == LIST ? "list" : "table", made);
    Value got = fresh(w, back == RANGE ? ANY : back, made);
    got.kinds = back == RANGE ? RANGE : gives(version);
    return got;
}

static Value emit(Writer *w, Node *node, bool ranges) {
    Kinds kinds = kinds_of(w->instance, node);
    switch (node->what) {
    case INTEGER: {
        errno = 0;
        long long n = strtoll(node->text, NULL, 10);
        if (errno) fail(w->line, "%s does not fit in 64 bits", node->text);
        return (Value){n == (-9223372036854775807LL - 1) ? "INT64_MIN" : form("INT64_C(%lld)", n), false, INT};
    }
    case REAL: return (Value){form("((double)%s)", node->text), false, FLOAT};
    case STRING_VALUE: return text(w, node->text);
    case VARIABLE: {
        int n = node->variable;
        Kinds held_as = variable_kinds(w, n);
        if (n >= w->instance->body->scope.parameters) {
            if (plain(held_as)) add(&w->out, "if (!has%d) dl_error(%s, \"%%s is not set yet\", %s);\n", n, site(w), quoted(node->text));
            else add(&w->out, "dl_need(v%d, %s, %s);\n", n, site(w), quoted(node->text));
        }
        /* a word the line calls may set a shared name: the line holds on to what it read */
        const Global *global = global_of(&w->instance->body->scope, n);
        if (global && global->set_by_words && w->calls && !plain(held_as)) return fresh(w, held_as, form("dl_keep(v%d)", n));
        return (Value){form("v%d", n), false, held_as};
    }
    case LIST_VALUE: {
        Value list = fresh(w, LIST, "dl_of_list(dl_list_new())");
        for (int i = 0; i < node->length; i++) {
            Value item = emit(w, node->at[i], false);
            add(&w->out, "dl_list_add(%s.as.list, dl_kept(%s));\n", list.name, owned(w, item, ANY));
        }
        return list;
    }
    case ASSIGN: {
        Value value = emit(w, node->at[1], false);
        int n = node->at[0]->variable;
        Kinds to = variable_kinds(w, n);
        const char *new = owned(w, value, to);
        set(w, n, (Value){plain(to) ? new : form("dl_kept(%s)", new), true, to});
        return (Value){"dl_nothing()", false, NOTHING};
    }
    case PICK: { /* A0 if A1 otherwise A2: only the part chosen runs */
        Value result = fresh(w, kinds, empty(kinds));
        Answer answer = answered(w->instance, node->at[1]);
        if (answer == NOT_YET) return result; /* nothing ever gets here */
        if (answer == YES || answer == NO) {
            Value part = emit(w, node->at[answer == YES ? 0 : 2], false);
            add(&w->out, "%s = %s;\n", result.name, owned(w, part, kinds));
            return result;
        }
        Value test = emit(w, node->at[1], false);
        add(&w->out, "bool b%s = %s;\n", result.name, truth(test));
        release(w, test);
        for (int i = 0; i < 2; i++) {
            add(&w->out, i ? "else {\n" : "if (b%s) {\n", result.name);
            Value part = emit(w, node->at[i ? 2 : 0], false);
            add(&w->out, "%s = %s;\n}\n", result.name, owned(w, part, kinds));
        }
        return result;
    }
    case RULE_LINE: { /* ACTION when QUESTION: the action's value is what the word gives, and it ends */
        if (w->instance == w->types->instances.at[0]) fail(w->line, "a rule ends a word: write it in one");
        Answer answer = answered(w->instance, node->at[1]);
        if (answer == NO || answer == NOT_YET) return (Value){"dl_nothing()", false, NOTHING};
        if (answer != YES) {
            Value test = emit(w, node->at[1], false);
            int n = w->next++;
            add(&w->out, "bool rule%d = %s;\n", n, truth(test));
            release(w, test);
            add(&w->out, "if (rule%d) {\n", n);
        }
        Value action = emit(w, node->at[0], false);
        Kinds result = w->instance->result;
        if (!action.kinds) ;
        else if (plain(result)) add(&w->out, "result = %s;\n", as(action, result));
        else add(&w->out, "dl_drop(result);\nresult = %s;\n", owned(w, action, ANY));
        for (size_t i = w->open.length; i-- > 0;) add(&w->out, "dl_drop(%s);\n", (const char *)w->open.at[i]);
        add(&w->out, "goto end;\n");
        if (answer != YES) add(&w->out, "}\n");
        w->ends = true;
        return (Value){"dl_nothing()", false, NOTHING};
    }
    case LOOP:
        loop(w, node);
        return (Value){"dl_nothing()", false, NOTHING};
    case TIMES:
        times(w, node);
        return (Value){"dl_nothing()", false, NOTHING};
    case WHILE_LOOP:
        repeat_while(w, node);
        return (Value){"dl_nothing()", false, NOTHING};
    case CALL: break;
    }
    Word *word = node->word;
    Value values[8];
    bool reached = true;
    for (int i = 0; i < word->takes; i++) {
        values[i] = node->naming && !i ? text(w, node->at[0]->text) : emit(w, node->at[i], false);
        reached &= values[i].kinds != 0;
    }
    if (!reached) { /* no value ever gets here */
        add(&w->out, "dl_error(%s, \"the compiler mistook a kind\");\n", site(w));
        return (Value){"dl_nothing()", false, 0};
    }
    /* what the call gives, which for a word that names is what the name gets */
    Kinds back = node->naming ? variable_kinds(w, node->at[0]->variable) : kinds;
    Value result = word->does == DEF ? call(w, node, values, back) : native_call(w, node, values, node->naming ? ANY : back);
    for (int i = 0; i < word->takes; i++) release(w, values[i]);
    if (!ranges && (result.kinds & RANGE)) /* only `for each` sees a range */
        result = fresh(w, LIST, form("dl_listed(%s)", result.name));
    if (node->naming) {
        set(w, node->at[0]->variable, result);
        return (Value){"dl_nothing()", false, NOTHING};
    }
    return result;
}

/* A body's value is that of the last line that has one; `result` is how it is held. */
static void block(Writer *w, List *statements, Kinds result) {
    for (size_t i = 0; i < statements->length; i++) {
        Statement *s = statements->at[i];
        w->line = s->line, w->root = s->node;
        w->calls = calls_def(s->node);
        add(&w->out, "{\n");
        Value value = emit(w, s->node, false);
        if (s->question) {
            add(&w->out, "bool asked = %s;\n", truth(value));
            release(w, value);
            add(&w->out, "if (asked) {\n");
            block(w, &s->block, result);
            add(&w->out, "}\n");
        } else if (!result || value.kinds == NOTHING || !value.kinds) release(w, value);
        else if (!plain(result)) add(&w->out, "dl_answer(&result, %s);\n", owned(w, value, ANY));
        else if (!(value.kinds & NOTHING)) add(&w->out, "result = %s;\n", as(value, result));
        else {
            add(&w->out, "if (%s.tag != DL_NOTHING) result = %s;\n", value.name, as(value, result));
            release(w, value);
        }
        add(&w->out, "}\n");
    }
}

static void declare(Writer *w) {
    Scope *scope = &w->instance->body->scope;
    for (size_t n = scope->parameters; n < scope->names.length; n++) {
        Kinds kinds = variable_kinds(w, n);
        Global *global = global_of(scope, n);
        if (global) { /* the body's variable is the shared one */
            add(&w->out, "#define v%zu g%d\n#define has%zu has_g%d\n", n, global->number, n, global->number);
            continue;
        }
        if (plain(kinds)) add(&w->out, "%s v%zu = 0; bool has%zu = false;\n", held(kinds), n, n);
        else add(&w->out, "dl_value v%zu = dl_unset();\n", n);
    }
}
static void drop_all(Writer *w) {
    Scope *scope = &w->instance->body->scope;
    for (size_t n = scope->parameters; n < scope->names.length; n++)
        if (!global_of(scope, n) && !plain(variable_kinds(w, n))) add(&w->out, "dl_drop(v%zu);\n", n);
}
static void undeclare(Writer *w) {
    Scope *scope = &w->instance->body->scope;
    for (size_t n = scope->parameters; n < scope->names.length; n++)
        if (global_of(scope, n)) add(&w->out, "#undef v%zu\n#undef has%zu\n", n, n);
}
static const char *signature(Writer *w, Instance *instance) {
    Text out = {0};
    bool handed = through(w, instance);
    /* a word that calls no def-lang word is small and cannot recurse: the caller takes it in */
    add(&out, "static %s%s f%d(%s", thin(w->program, instance->word) ? "inline " : "", held(instance->result), instance->number, handed ? "const dl_site *where" : "");
    for (int n = 0; n < instance->word->takes; n++) add(&out, "%s%s v%d", n || handed ? ", " : "", held(instance->given[n]), n);
    add(&out, "%s)", instance->word->takes || handed ? "" : "void");
    return out.at;
}
static void define(Writer *w, Instance *instance) {
    for (size_t i = 0; i < instance->body->lines.length; i++)
        for (int n = 0; n < instance->word->takes; n++) {
            Statement *s = instance->body->lines.at[i];
            if (node_sets(s->node, n) || sets(&s->block, n)) fail(s->line, "a word cannot set what it was given: %s", instance->word->names[n]);
        }
    w->instance = instance, w->next = 0, w->through = through(w, instance), w->ends = false;
    Kinds result = instance->result ? instance->result : NOTHING;
    add(&w->out, "%s {\n%s result = %s;\n", signature(w, instance), held(result), empty(result));
    declare(w);
    block(w, &instance->body->lines, result);
    if (w->ends) add(&w->out, "end:;\n");
    drop_all(w);
    add(&w->out, "return result;\n}\n");
    undeclare(w);
    w->through = false;
}

static void raw(Text *out, List *lines) { /* C as it was written */
    for (size_t i = 0; i < lines->length; i++) {
        Line *line = lines->at[i];
        add(out, "%*s%s\n", line->indent, "", line->text);
        raw(out, &line->below);
    }
}

static const char *tag(const char *kind) {
    static const char *tags[][2] = {{"int", "DL_INT"}, {"float", "DL_FLOAT"}, {"text", "DL_TEXT"}, {"list", "DL_LIST"}, {"table", "DL_TABLE"}, {"bool", "DL_BOOL"}};
    for (size_t i = 0; i < sizeof tags / sizeof *tags; i++)
        if (!strcmp(kind, tags[i][0])) return tags[i][1];
    return NULL;
}
static const char *type(const char *kind) {
    static const char *types[][2] = {{"int", "int64_t"}, {"bool", "bool"}, {"float", "double"}, {"text", "dl_text"},
                                     {"list", "dl_list"}, {"table", "dl_table"}, {"range", "dl_value"}, {"value", "dl_value"}};
    for (size_t i = 0; i < sizeof types / sizeof *types; i++)
        if (!strcmp(kind, types[i][0])) return types[i][1];
    return "void";
}
static const char *unboxed(const char *kind, int n) {
    const char *name = form("a%d", n);
    if (!strcmp(kind, "int") || !strcmp(kind, "bool")) return form("%s.as.i", name);
    if (!strcmp(kind, "float")) return form("%s.as.f", name);
    if (!strcmp(kind, "text")) return form("%s.as.text", name);
    if (!strcmp(kind, "list")) return form("%s.as.list", name);
    if (!strcmp(kind, "table")) return form("%s.as.table", name);
    return name;
}
static const char *boxed(const char *kind, const char *call) {
    if (!strcmp(kind, "value") || !strcmp(kind, "range")) return call;
    return form("dl_%s(%s)", !strcmp(kind, "text") ? "of_text" : !strcmp(kind, "list") ? "of_list" : !strcmp(kind, "table") ? "of_table" : kind, call);
}

/* a word with a C body: a function for each version, and one that picks by the values */
static void native(Writer *w, Word *word) {
    for (size_t k = 0; k < word->versions.length; k++) {
        Version *v = word->versions.at[k];
        add(&w->out, "static inline %s word%d_%zu(const dl_site *where", v->gives ? type(v->gives) : "void", word->number, k);
        for (int n = 0; n < word->takes; n++) add(&w->out, ", %s %s", type(v->given[n]), word->names[n]);
        add(&w->out, ") {\n(void)where;\n#line %d %s\n", v->line->number + 1, quoted(v->line->file));
        raw(&w->out, &v->line->below);
        add(&w->out, "}\n");
    }
    add(&w->out, "static inline dl_value word%d(const dl_site *where", word->number);
    for (int n = 0; n < word->takes; n++) add(&w->out, ", dl_value a%d", n);
    add(&w->out, ") {\n(void)where;\n");
    bool open = true;
    for (size_t k = 0; k < word->versions.length && open; k++) {
        Version *v = word->versions.at[k];
        Text test = {0}, passed = {0};
        add(&passed, "where");
        for (int n = 0; n < word->takes; n++) {
            if (tag(v->given[n])) add(&test, "%sa%d.tag == %s", test.length ? " && " : "", n, tag(v->given[n]));
            add(&passed, ", %s", unboxed(v->given[n], n));
        }
        open = test.length != 0;
        if (open) add(&w->out, "if (%s) ", test.at);
        const char *call = form("word%d_%zu(%s)", word->number, k, passed.at);
        if (v->gives) add(&w->out, "return %s;\n", boxed(v->gives, call));
        else add(&w->out, "{ %s; return dl_nothing(); }\n", call);
    }
    if (open) {
        Tokens *pattern = word->patterns.at[0];
        Text said = {0}, values = {0};
        for (int i = 0, n; i < pattern->length; i++) add(&said, "%s%s", i ? " " : "", is_slot(pattern->at[i].text, &n) ? word->names[n] : pattern->at[i].text);
        for (int n = 0; n < word->takes; n++) add(&values, "%sa%d", n ? ", " : "", n);
        add(&w->out, "dl_unfit(where, %s, %d, (dl_value[]){%s});\n", quoted(said.at), word->takes, word->takes ? values.at : "dl_nothing()");
    }
    add(&w->out, "}\n");
}

char *translate(Program *program) {
    Writer w = {.program = program, .types = work_out(program)};
    Text head = {0};
    add(&head, "#include \"dl.h\"\n");
    for (size_t i = 0; i < program->shared.length; i++) raw(&head, &((Line *)program->shared.at[i])->below);
    for (size_t i = 0; i < program->words.length; i++)
        if (((Word *)program->words.at[i])->does == CCODE) native(&w, program->words.at[i]);
    Text natives = w.out;
    w.out = (Text){0};
    size_t found = w.types->instances.length;
    for (size_t i = 1; i < found; i++) {
        Instance *instance = w.types->instances.at[i];
        set_by(&instance->body->scope, &instance->body->lines);
    }
    for (size_t i = 0; i < program->globals.length; i++) {
        Global *global = program->globals.at[i];
        if (plain(global->kinds)) add(&w.out, "static %s g%d; static bool has_g%d;\n", held(global->kinds), global->number, global->number);
        else add(&w.out, "static dl_value g%d;\n", global->number);
    }
    for (size_t i = 1; i < found; i++) add(&w.out, "%s;\n", signature(&w, w.types->instances.at[i]));
    for (size_t i = 1; i < found; i++) define(&w, w.types->instances.at[i]);
    if (w.types->instances.length != found) fail(NULL, "the compiler found a call it had not worked out");
    w.instance = w.types->instances.at[0], w.next = 0;
    add(&w.out, "static void program(void) {\n");
    for (size_t i = 0; i < program->globals.length; i++) {
        Global *global = program->globals.at[i];
        if (!plain(global->kinds)) add(&w.out, "g%d = dl_unset();\n", global->number);
    }
    declare(&w);
    List *body = &w.instance->body->lines;
    for (size_t i = 0; i < body->length; i++) {
        add(&w.out, "{\ndl_value result = dl_nothing();\n");
        List one = {0};
        push(&one, body->at[i]);
        block(&w, &one, ANY);
        add(&w.out, "dl_result(result);\ndl_drop(result);\n}\n");
    }
    drop_all(&w);
    for (size_t i = 0; i < program->globals.length; i++) {
        Global *global = program->globals.at[i];
        if (!plain(global->kinds)) add(&w.out, "dl_drop(g%d);\n", global->number);
    }
    undeclare(&w);
    add(&w.out, "}\n");
    Text all = {0};
    add(&all, "%s%s#line 1 \"words\"\n%s#line 1 \"program\"\n%sint main(void) {\n%sreturn dl_run(program);\n}\n", head.at, w.fixed.at ? w.fixed.at : "", natives.at ? natives.at : "", w.out.at, w.setup.at ? w.setup.at : "");
    return all.at;
}
