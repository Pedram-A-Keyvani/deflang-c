/* What a file sees in `self`: what it wrote there, over what the files it uses wrote there.
 * Data travels as records, one to a line: depth, name, kind (`t` a table), value. */
#include "deflang.h"
#include <stdlib.h>
#include <string.h>

typedef struct Datum {
    const char *name, *kind, *value;
    List below;        /* of Datum: a table's, or a list's items */
    const char *from;  /* the file that wrote it */
    const char *other; /* two used files set it differently: the second one */
} Datum;

static const char *short_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}
static Datum *datum(const char *name, const char *kind, const char *value, const char *from) {
    Datum *out = take(sizeof *out);
    *out = (Datum){name, kind, value, {0}, from, NULL};
    return out;
}
static bool table(const Datum *d) { return *d->kind == 't'; }
static Datum *parsed(const char *records, const char *from) {
    Datum *root = datum("", "t", "", from), *inside[66] = {root};
    for (const char *at = records; *at;) {
        const char *end = strchr(at, '\n');
        if (!end) break;
        char *record = copy(at, end - at);
        at = end + 1;
        char *name = strchr(record, '\t'), *kind = name ? strchr(name + 1, '\t') : NULL, *value = kind ? strchr(kind + 1, '\t') : NULL;
        if (!value) continue;
        *name++ = 0, *kind++ = 0, *value++ = 0;
        int depth = atoi(record);
        if (depth < 0 || depth > 63 || !inside[depth]) continue;
        inside[depth + 1] = datum(name, kind, value, from);
        push(&inside[depth]->below, inside[depth + 1]);
    }
    return root;
}
static void written(Text *out, const Datum *d, int depth) {
    if (d->other) return;
    add(out, "%d\t%s\t%s\t%s\n", depth, d->name, d->kind, d->value);
    for (size_t i = 0; i < d->below.length; i++) written(out, d->below.at[i], depth + 1);
}
static const char *records_of(const Datum *root) {
    Text out = {0};
    add(&out, "%s", "");
    for (size_t i = 0; i < root->below.length; i++) written(&out, root->below.at[i], 0);
    return out.at;
}
static Datum *child(const Datum *in, const char *name, size_t *at) {
    for (size_t i = 0; i < in->below.length; i++) {
        Datum *d = in->below.at[i];
        if (!strcmp(d->name, name)) { if (at) *at = i; return d; }
    }
    return NULL;
}
static Datum *duplicate(const Datum *d) {
    Datum *out = take(sizeof *out);
    *out = *d;
    out->below = (List){0};
    for (size_t i = 0; i < d->below.length; i++) push(&out->below, duplicate(d->below.at[i]));
    return out;
}
static bool same(const Datum *a, const Datum *b) {
    if (strcmp(a->kind, b->kind) || strcmp(a->value, b->value) || a->below.length != b->below.length) return false;
    for (size_t i = 0; i < a->below.length; i++) {
        const Datum *x = a->below.at[i], *y = b->below.at[i];
        if (strcmp(x->name, y->name) || !same(x, y)) return false;
    }
    return true;
}
/* `from` over `into`: tables are put together; otherwise `from` wins, or the two clash */
static void merge(Datum *into, const Datum *from, bool wins) {
    for (size_t i = 0; i < from->below.length; i++) {
        const Datum *new = from->below.at[i];
        size_t at = 0;
        Datum *old = child(into, new->name, &at);
        if (!old) push(&into->below, duplicate(new));
        else if (table(old) && table(new) && !old->other && !new->other) merge(old, new, wins);
        else if (wins) into->below.at[at] = duplicate(new);
        else if (new->other) into->below.at[at] = duplicate(new);
        else if (!old->other && !same(old, new)) old->other = new->from;
    }
}
static Datum *seen_by(const Source *file) {
    Datum *view = datum("", "t", "", file->path);
    for (size_t i = 0; i < file->uses.length; i++) {
        const Source *used = file->uses.at[i];
        if (used->wrote) merge(view, parsed(used->wrote, used->path), false);
    }
    if (file->wrote) merge(view, parsed(file->wrote, file->path), true);
    return view;
}
static Datum *viewed(const Source *file, const Source *under) {
    if (!under || under == file) return seen_by(file);
    Datum *view = seen_by(under);
    merge(view, seen_by(file), true);
    return view;
}
/* a line that reads a value the used files disagree on has no answer */
static void settled(const Line *where, const Datum *in, const char *path, const char *text) {
    for (size_t i = 0; i < in->below.length; i++) {
        const Datum *d = in->below.at[i];
        const char *chain = form("%s[\"%s\"]", path, d->name), *at = strstr(text, chain);
        if (!at) continue;
        bool setting = at == text && !strncmp(at + strlen(chain), " is ", 4);
        if (d->other && !setting)
            fail(where, "%s and %s set %s differently: set it in this file to choose", short_name(d->from), short_name(d->other), chain);
        if (table(d) && !d->other) settled(where, d, chain, text);
    }
}
const char *self_view(const Line *where, const List *lines, const Source *file, const Source *under) {
    Datum *view = viewed(file, under);
    for (size_t i = 0; i < lines->length; i++) {
        const Line *line = lines->at[i];
        if (line->source->kernel) settled(where, view, line->source->kernel, line->text);
    }
    return records_of(view);
}
/* of what was told, keeps as the file's own what it was not given */
static void news(Datum *own, const Datum *given, const Datum *told) {
    for (size_t i = 0; i < told->below.length; i++) {
        const Datum *now = told->below.at[i];
        const Datum *was = given ? child(given, now->name, NULL) : NULL;
        size_t at = 0;
        Datum *mine = child(own, now->name, &at);
        if (was && !was->other && same(was, now)) continue;
        if (was && !was->other && table(was) && table(now)) {
            if (!mine) push(&own->below, mine = datum(now->name, "t", "", own->from));
            news(mine, was, now);
        } else if (mine) own->below.at[at] = duplicate(now);
        else push(&own->below, duplicate(now));
    }
}
void self_wrote(Source *file, const char *given, const char *told) {
    Datum *own = parsed(file->wrote ? file->wrote : "", file->path);
    news(own, parsed(given, file->path), parsed(told, file->path));
    file->wrote = records_of(own);
}

/* ---- changes to words reach one step too: they are kept by the file that made them */
int fact_of(const Word *word, Fact fact) {
    return fact == FACT_LEVEL ? word->level : fact == FACT_NAMING ? word->naming : fact == FACT_LEFTWARD ? word->leftward : word->blocks;
}
static void set(Word *word, Fact fact, int value) {
    if (fact == FACT_LEVEL) word->level = value;
    else if (fact == FACT_NAMING) word->naming = value;
    else if (fact == FACT_LEFTWARD) word->leftward = value;
    else word->blocks = value;
}
Word as_seen(const Source *source, const Word *word, const char **clash) {
    Word as = *word;
    const Source *by[FACTS] = {0};
    const char *clashed[FACTS] = {0};
    for (size_t u = 0; u <= source->uses.length; u++) {
        const Source *from = u < source->uses.length ? source->uses.at[u] : source; /* its own last */
        for (size_t i = 0; i < from->changes.length; i++) {
            const Change *change = from->changes.at[i];
            if (change->word != word) continue;
            Fact f = change->fact;
            if (from == source) clashed[f] = NULL;
            else if (by[f] && by[f] != from && fact_of(&as, f) != change->value)
                clashed[f] = form("%s and %s", short_name(by[f]->path), short_name(from->path));
            set(&as, f, change->value);
            by[f] = from;
        }
    }
    *clash = NULL;
    for (int f = 0; f < FACTS; f++)
        if (clashed[f]) *clash = clashed[f];
    return as;
}
const List *words_seen(Program *program, Source *source) {
    bool changed = source->changes.length;
    for (size_t u = 0; u < source->uses.length; u++) changed |= ((Source *)source->uses.at[u])->changes.length > 0;
    if (!changed) return NULL;
    if (source->built == program->version) return &source->order;
    source->order = (List){0};
    for (size_t i = 0; i < program->words.length; i++) {
        Seen *seen = take(sizeof *seen);
        seen->word = program->words.at[i];
        seen->as = as_seen(source, seen->word, &seen->clash);
        push(&source->order, seen);
        for (size_t at = source->order.length - 1; at && ((Seen *)source->order.at[at - 1])->as.level > seen->as.level; at--)
            source->order.at[at] = source->order.at[at - 1], source->order.at[at - 1] = seen;
    }
    source->built = program->version;
    return &source->order;
}
