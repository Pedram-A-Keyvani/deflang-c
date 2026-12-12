/* The def-lang compiler: reads a program and its libraries, and writes C.
 * Everything it allocates lives until it exits, so nothing is ever freed twice
 * or used after being freed. */
#ifndef DEFLANG_H
#define DEFLANG_H
#include <stdbool.h>
#include <stddef.h>

/* memory.c */
void *take(size_t size); /* zeroed */
typedef struct { void **at; size_t length, room; } List;
void push(List *list, void *item);
typedef struct { char *at; size_t length, room; } Text;
void add(Text *text, const char *format, ...) __attribute__((format(printf, 2, 3)));
char *copy(const char *from, size_t length);
char *form(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* source.c */
typedef struct Line Line;
struct Line {
    const char *file, *text; /* the text without its indentation */
    int number, indent;
    List below; /* of Line: the lines indented under it */
    struct Source *source; /* the file it is in */
    bool sees_all;         /* a line of the compiler's own: every word reads it */
    struct Source *also;   /* a line a hook wrote may use the entries of the hook's file too */
};
/* A file, and the files it `use`s: its lines are read with its own words and theirs, not with
 * what those use in turn. */
typedef struct Source {
    const char *path;
    List uses;         /* of Source */
    const char *kernel; /* what its lines call the kernel, after `use kernel`, or NULL */
    const char *wrote; /* what its own lines put in the kernel's tables, as records */
    List takes;        /* of Take: the shared names it took, `use NAME from FILE` */
    List changes;      /* of Change: what its own lines changed about words */
} Source;
typedef enum { WORD, NUMBER, STRING, MARK } Kind;
typedef struct { Kind kind; const char *text; int at, length; } Token; /* at: where it starts in the line */
typedef struct { Token *at; int length; } Tokens;
_Noreturn void fail(const Line *line, const char *format, ...) __attribute__((format(printf, 2, 3)));
void note(const char *text); /* what `fail` says after the line, once: help for fixing it */
List read_file(const char *path); /* the lines of level 0 */
Tokens tokens_of(const Line *line, const char *text);

/* words.c */
typedef enum { DEF, CCODE, SET, CHOOSE, EACH, REPEAT, WHILE, RULE } Does;
typedef enum { BODY_NONE, BODY_WORDS, BODY_VERSIONS } BodyKind; /* how a word's body is read: not at all, as def-lang lines, or as C versions */
/* what the compiler knows about a question without running it */
typedef enum { ASKS_NOTHING, ASKS_KIND, ASKS_AND, ASKS_OR, ASKS_NOT } Answers;
typedef struct { const char *given[8]; const char *gives; List among; Line *line; } Version; /* among: the kinds a value is one of */
typedef struct {
    Does does;
    BodyKind reads;
    List patterns; /* of Tokens */
    Line *line;    /* its header: the body is below it */
    int takes;     /* A0, A1, ... */
    bool naming;   /* A0 is the name of a variable, which gets what the word gives */
    bool blocks;   /* the lines below it can be its last argument */
    unsigned written; /* a bit for each argument taken as written: (A1 as written) */
    const char *values; /* a made word: what was written */
    const char *language; /* the one it was defined in */
    const char *names[8]; /* what the arguments are called: A0, A1, ... or words in capitals */
    List literal;  /* of char: words in capitals that are part of the phrase, not arguments */
    List inside;   /* of char: words whose phrases this one goes inside, where kinds cannot tell (hundred inside thousand) */
    List versions; /* of Version, for CCODE */
    Answers answers; /* a question the compiler can answer itself, */
    unsigned asks;   /* ASKS_KIND: yes when A0 is one of these kinds */
    char adds;       /* `answers +` or `answers -`: for two whole numbers, C's + or - with a check */
    int number;
    struct Body *body; /* for DEF */
    List headers;  /* of Line: where each phrase is written */
    bool used_while_compiling; /* by lines run while compiling, which `deflang check` cannot see */
} Word;
typedef struct {
    List words;  /* of Word, in the order they are defined */
    List shared; /* of Line: C that a library's words share */
    List main;   /* of Line: the program's own lines */
    const char *app;   /* what the app was called on the command line, for what to run to fix it */
    const char *state; /* the sections that are the kernel's: words, entries */
    const char *told;  /* `self` as the last run while compiling gave it back */
    List made;   /* of Word: words made for one use of a word that takes words as written */
    bool reached_only; /* run while compiling: read only the bodies the lines come to */
    long version;      /* counts words made and changed */
    List globals;      /* of Global */
    struct Source *top; /* the file that was asked for */
} Program;
/* a name that words share while the app runs: one C variable */
typedef struct { const char *name; struct Source *home; unsigned kinds; int number; bool set_by_words; } Global;
Program *load(const char *file, const char *app);
/* writes every phrase the file's lines are read with: tabbed for a tool, else to be read */
void list_words(Program *program, bool tabbed);
Program *load_all(void); /* every library of every package, to say which one a line wants */
const char *phrase_text(const Word *word, size_t k); /* the k-th phrase of a word, as written */

/* hooks: C that an entry (`language`, `modifier`, `statement`, `flag`) of a library runs while
 * the library is read. The libraries' C is compiled once and kept (hooks.c); it sees the kernel
 * through this header, and the kernel's functions above. */
typedef struct Hook {
    Program *program;
    Line *line;          /* the header of a word, or the line of a statement */
    Word *word;          /* the word being made (a new one); NULL for a statement */
    Word *before;        /* the word made before it, or NULL */
    const char *phrase;  /* a word's phrase as written, after its modifiers and language; a hook may change it */
    const char *args[8]; /* what the names in capitals of a flag's or statement's `words` took, in order */
    List replace;        /* lines to read in the place of `line`, when a hook sets it */
    bool in_program;     /* the line is in the program, not a library */
    bool declined;       /* a statement's hook: the line is not mine, read it as any other */
} Hook;
typedef void (*HookFunction)(Hook *);
/* a copy of `line` with NAME written as VALUE, without its first `skip` lines below */
Line *hook_substitute(const Line *line, size_t skip, const char *name, const char *value);
void *plugin_open(const char *source);  /* hooks.c: compile (or find compiled) and load C */
void *plugin_function(void *plugin, const char *name);
const char *kernel_home(void);          /* main.c: the folder with src/ and runtime/ */
bool is_slot(const char *text, int *number);
/* where the text reaches into the kernel, `NAME[`, for the name its file uses; or NULL */
const char *reaching(const char *text, const char *name);
bool sees(const Line *line, const Word *word); /* whether the word reads the line */

/* views.c: `self` as a file has it, over `under`'s (the file of a word the lines come from) */
typedef enum { FACT_NAMING, FACT_BLOCKS, FACTS } Fact;
typedef struct { Word *word; Fact fact; int value; } Change;
Word as_seen(const Source *source, const Word *word, const char **clash);
int fact_of(const Word *word, Fact fact);
const char *self_view(const Line *where, const List *lines, const Source *file, const Source *under);
void self_wrote(Source *file, const char *given, const char *told);

/* read.c */
typedef struct { List names; int parameters; List globals; /* of Global, or NULL, for each name */ } Scope;
typedef struct { const char *name; Global *global; } Take; /* a shared name, as a file calls it */
Global *global_of(const Scope *scope, size_t n); /* the shared name that a variable is, or NULL */
typedef enum { INTEGER, REAL, STRING_VALUE, VARIABLE, LIST_VALUE, CALL, ASSIGN, PICK, LOOP, TIMES, WHILE_LOOP, RULE_LINE } What;
typedef struct Node Node;
struct Node {
    What what;
    const char *text; /* a literal as written */
    int variable;
    Word *word;
    bool naming; /* a call that names, as the file of the line has the word */
    Node **at; /* arguments */
    int length;
    int id;
    List block;    /* of Statement: what runs for each item, or when a question is true */
    int from, to;  /* the tokens of the line it was read from */
};
typedef struct { Line *line; Node *node; bool question; List block; } Statement;
List read_body(Program *program, List *lines, Scope *scope);
int node_count(void);

/* kinds.c: what kinds of value can be where, worked out before running */
typedef unsigned Kinds; /* a bit for each tag of the runtime */
enum { NOTHING = 1 << 1, BOOL = 1 << 2, INT = 1 << 3, FLOAT = 1 << 4, TEXT = 1 << 5, LIST = 1 << 6, TABLE = 1 << 7, RANGE = 1 << 8 };
#define ANY (NOTHING | BOOL | INT | FLOAT | TEXT | LIST | TABLE)
typedef struct Body { List lines; Scope scope; int first, last; } Body; /* its nodes are numbered first..last */
/* a word for one kind of value in each argument */
typedef struct { Word *word; Body *body; Kinds *given, *variables, *nodes, result; int number; } Instance;
typedef struct { Program *program; List instances; /* the program's own lines first */ bool changed; } Types;
Types *work_out(Program *program);
Body *read_all(Program *program); /* reads every body; gives the program's own */
/* show.c */
void show_reading(Program *program);
const char *read_as(const Program *program, const Line *line, const Node *node);
/* check.c: `deflang check`, what could be cleaner in the program's own words; 1 when there is something */
int check_program(Program *program);
void count_uses(const Program *program, const struct Body *main, int *uses); /* the line grouped, when it has two groups or more */
bool is_template(const Word *word); /* takes words as written and speaks of self: read for each use */
Kinds kinds_of(const Instance *instance, const Node *node);
bool reaches_def(const List *statements); /* whether the lines, or those below them, call a def-lang word */
bool thin(Program *program, Word *word);  /* a def-lang word that calls no other: one function for any kinds */
/* a question about kinds: yes, no, only the app knows, nothing reaches it yet, or not such a question */
typedef enum { NO, YES, AT_RUN, NOT_YET, NOT_ASKED } Answer;
Answer answered(const Instance *instance, const Node *node);
Kinds takes(const char *kind);  /* what `given KIND` accepts */
Kinds gives(const Version *version);
int version_for(const Word *word, const Kinds *given, bool *certain); /* the first that can; -1: none */
Instance *instance_for(Types *types, Word *word, const Kinds *given);
int combinations(const Kinds *given, int count);                   /* of one kind each */
void combination(const Kinds *given, int count, int n, Kinds *one); /* the n-th of them */
char *report(const Types *types); /* what was worked out, to be read */
#define MOST 16 /* more combinations than this share one function that takes anything */

/* find.c: `deflang find`, and the phrases a line that nothing reads may have meant */
void find_words(Program *program, const char *query);
void index_words(Program *program); /* every phrase of the libraries, as a page to read */
const char *suggest(Program *program, const Line *line); /* "" when nothing is close */

/* emit.c */
char *translate(Program *program);

/* comptime.c: def-lang that runs while compiling */
Line *line_of(const Line *where, const char *text);
/* what `lines` say, run with `self` made of the records of `state`; `program->told` is set */
const char *compile_time(Program *program, const Line *where, List lines, const char *state);
/* get.c: packages, fetched from git repositories */
typedef struct Package {
    const char *path, *version, *folder;
    List needs, names; /* of Package, of char: the ones it may use, and what it calls each */
} Package;
const char *package_cache(void);
void use_packages(const char *folder, const char *app); /* reads package.txt and package.sum; fetches nothing */
const Package *app_package(void);
List package_list(void);                  /* of Package: the app's own first */
const Package *package_of(const char *file); /* the one a file is in: the app, for what is in no other */
bool in_package(const char *file);        /* a file of a package other than the app's */
void new_package(const char *folder, const char *app);
void add_package(const char *folder, const char *app, const char *what, const char *alias);
void remove_package(const char *folder, const char *app, const char *path);
void install_packages(const char *folder, const char *app);
void list_packages(const char *folder, const char *app);
const char *app_folder(const char *file); /* words.c: where an app's package.txt is: its folder, or the nearest above with a package.txt */
const char *start_of(const char *folder); /* get.c: the file a package starts in, from its `start` line, or NULL */
const char *use_name(const char *from, const char *path); /* words.c: what a file at `from` writes to use the file `path` */
bool build_c(const char *c, const char *out, const char *flags); /* main.c */
#define HASH 14695981039346656037ull
unsigned long long hash_of(const char *text, unsigned long long hash); /* hooks.c */
const char *cache_folder(void);
#endif
