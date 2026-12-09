# deflang

A phrase-based language that compiles to one native executable. The compiler is
small and written in C; the words are in libraries.

## Install

It needs Linux, `git`, `make` and `gcc`.

```console
git clone https://github.com/Pedram-A-Keyvani/deflang-c.git
git clone https://github.com/Pedram-A-Keyvani/deflang-lib.git
make -C deflang-c install
```

This builds the compiler and links it as `deflang` in `~/.local/bin`, which must be on your PATH.
Keep `deflang-lib` beside `deflang-c`. `make -C deflang-c uninstall` removes the link.

## Commands

Every command is `deflang COMMAND PROGRAM`. PROGRAM is a `.def` file, or a folder with a `main.def`.

| Command | Does |
|---|---|
| `deflang run PROGRAM` | runs it |
| `deflang build PROGRAM OUTPUT` | makes the executable OUTPUT |
| `deflang c PROGRAM` | shows the C it writes |
| `deflang kinds PROGRAM` | shows the kinds of value it worked out |
| `deflang words PROGRAM` | lists every phrase its lines are read with, and where it is |
| `deflang read PROGRAM` | shows how each line is grouped, for the editor |
| `deflang add PROGRAM URL [VERSION]` | adds a library from a git repository |
| `deflang install PROGRAM` | fetches the libraries the app lists |
| `deflang remove PROGRAM NAME` | takes a library off the app's list |

Sample programs are in [deflang-sample](https://github.com/Pedram-A-Keyvani/deflang-sample).
To test the compiler: `make -C deflang-c check`.

## The language

A program is a file of lines. `use` brings in a library.

```
use languages      // to write `def`
use forms          // is, if ... otherwise
use console        // give, say
use comparison     // <
use math           // + -

def fibonacci NUMBER
    lower is NUMBER - 1
    lowest is NUMBER - 2
    NUMBER if NUMBER < 2 otherwise fibonacci lower + fibonacci lowest

give size
say fibonacci size
```

- **A word** is a phrase with a body. Words in capitals, like `NUMBER`, stand for what it is given.
- **A body's value** is that of its last line that has one.
- **A name** exists in the body that sets it. A word cannot set what it was given.
- **Lists and tables** are copied when a name or another list or table keeps them.
- **A question** is a line ending in `?`; the lines indented under it run if it is true.
- **A loop** takes what follows `:`, or the lines indented under it.

### Writing a word

In def-lang:

```
def NUMBER squared
    NUMBER * NUMBER
```

Or in C, one version for each kind of value it takes. The first that fits runs.

```
machine A > B
    given int, int, gives bool
        return A > B;
    given value, value, gives bool
        return dl_compare(A, B, where) > 0;
```

| After `given` and `gives` | In C |
|---|---|
| `int`, `bool`, `float` | `int64_t`, `bool`, `double` |
| `text`, `list`, `table` | `dl_text`, `dl_list`, `dl_table` |
| `value` | `dl_value`, of any kind |
| `range` (after `gives`) | `dl_range(first, last)` |
| `int or float or text` (after `gives`) | `dl_value`, of one of those kinds |
| `nothing` | `given nothing`: the word takes nothing |

A C body borrows what it is given, and what it returns is the caller's: use
`dl_keep` to return something it was given. `where` says which line used the word,
for `dl_error(where, ...)`. A `cshared` block holds C that words share.

### Shared names

A name belongs to the body that sets it. For data that words share while the app runs, declare it
once with `shared` (from `statements`):

```
use statements

shared total is 0

def count ONE
    total is total + ONE
```

`total` is the same variable in all of this file's words and lines. Another file gets it only by
asking, and `use` of the file alone does not:

```
use total from counter               // `total` here is counter's
use total as visits from counter     // or under a name of your own
```

That takes the one name, not the file's words, and is not passed on. Without it, a `total` set in a
word is that word's own. What was given to a word hides a shared name. Data fixed when the program is written is better kept in the
kernel, which is looked up while compiling.

### What a file can see

A file's lines are read with the words it defines and the words of the files it `use`s, **not**
with what those use in turn. If `shapes.def` uses `math`, a program that uses `shapes` gets its
words, and still has to `use math` before writing `2 * 3`. A library's lines are likewise read
with its own words, whatever the program loads. A line that wants a word from elsewhere says
which: ``cannot read this line without `use math` ``.

The same goes for the words a file is *written* with: a file that defines words says
`use languages`, and `use modifiers`, `statement` or `flag` for `naming`, `cshared` or `[level ...]`.

### What `use` finds

`use NAME` looks beside the file that says it, and in `deflang-lib`, for the file `NAME.def` or
the folder `NAME`:

- A folder gives all of its `.def` files (not a `main.def`, which is a program).
  `use NAME/PART` gives one of them.
- Folders of one name add up: with a `flags/` folder beside your program, `use flags` gives the
  library's flags and yours.
- Anything else that has a name twice is an error, as is a flag, modifier, statement or
  language declared twice.

### Libraries from others

A library is a git repository of `.def` files. Its name is the repository's.

```console
deflang add my-app https://github.com/someone/shapes.git v1.2
```

This writes the app's `libs.txt`, which you keep with the app:

```
shapes https://github.com/someone/shapes.git v1.2 3f9a1c7d...
```

Then `use shapes` gives all the files at the top of the library, and `use shapes/circle` one of
them. Its `flags/`, `languages/`, `modifiers/` and `statements/` folders add to `use flags` and
the others. `VERSION` is a tag, branch or commit; without one it is the newest commit. The
commit written down is what everyone gets, even if the tag moves. Add again to change it.

- Each commit is kept once, in `~/.deflang/libs/` (or `DEFLANG_LIBS`).
- A library that needs others has its own `libs.txt`. An app gets one version of each: two
  different ones stop with an error.
- `run` and `build` never fetch. After cloning an app, say `deflang install my-app`.

**A library can run C on your machine while your app compiles.** Add only what you trust.

### Which word reads a line

A line is split first by its word of the lowest **level**, a number given with `[level N]`:

```
machine[level 3] A + B
machine[level 4] A * B          // 2 + 3 * 4  is  2 + (3 * 4)
machine length of TEXT          // no level: length of name + 1  is  (length of name) + 1
```

1. A lower level splits first. Any number will do, `2.5` too.
2. A word with no level is split after all that have one.
3. On one level the line reads from the left (`a - b - c` is `(a - b) - c`), and a phrase that
   starts with a word takes all that follows it (`half of n squared` is `half of (n squared)`).
4. Parentheses override all of it.

The libraries use 0 for `is` and `for each`, 1 for `say`, `if`, `both` and text next to text, 2 for
questions, 3 for `+ -`, 4 for `* /`, and 5 to 8 for billion down to hundred. If words from two
files read a line equally well, that is an error naming both. `deflang read FILE` shows how each
line was grouped.

`naming` before `machine` makes the first argument the name of a variable: the word gets the name as a
text, and the name gets what the word gives. `give` is written that way.

Phrases written one under another, with no body between, share the next body.

### Kinds

Before writing C, the compiler works out what kinds of value can be where, from the
`given` lines of C words and by following def-lang words into their bodies, once for
each combination of kinds they are given. Where a value can only be a whole number,
a number or a truth, it becomes a plain C one.

### Entries: the words a library is written with

The kernel reads `use` and four words that declare an entry: `language`, `modifier`, `statement`
and `flag`. Everything else on a line (`def`, `machine`, `naming`, `cshared`, `[for ... in]`,
`kernel set`) is declared in `deflang-lib` (the folders `languages/`, `modifiers/`, `statements/` and `flags/`), and what it does is the
**C of its hooks**: ordinary C that the kernel runs while it reads the library, and that can read
and change anything the kernel keeps about the word or line. A library, or a program, declares its
own the same way:

```
modifier alongside              // on the level of the word before
    on define in c
        if (self->before) self->word->level = self->before->level;   // in thousandths

statement shout
    words shout A0              // a whole line: shout hello
    on line in c
        printf("%s\n", self->args[0]); fflush(stdout);
```

| Under an entry | Meaning |
|---|---|
| `words PATTERN` | how a statement or flag is written; `A0`, `A1`, ... take the words in their places, each up to the next word of the pattern |
| `on define in c` | a language, modifier or flag: runs when a word is made, before its phrase is read |
| `on body in c` | a language: runs when the lines below a word are known (`machine` reads its `given` lines here) |
| `on line in c` | a statement: runs when its line is read |

A hook is the body of `void hook(Hook *self)`, written against [src/deflang.h](src/deflang.h): the
word being made (`level`, `naming`, `blocks`, `leftward`, `does`, `reads`, `versions`), the word
before it, its phrase, its lines, what `words` took, lines to read in its place (`replace`), and
every function of the kernel. The C of a library's hooks is compiled once, with `gcc`, into
`~/.cache/deflang` (or `DEFLANG_CACHE`), named by a hash of the C and of `deflang.h`; a library
whose hooks have not changed costs a `dlopen`, a few milliseconds.

Hooks are C. A hook in def-lang, and a modifier in front of a name (`shared visits is 0`), are not
here yet.

### Questions answered while compiling

A C word that only asks something can say so with an `answers` line, and the compiler answers it
when it knows the kinds, leaving only the chosen part of `X if QUESTION otherwise Y` in the app:

```
machine VALUE is a number
    answers int or float
    given value, gives bool
        return VALUE.tag == DL_INT || VALUE.tag == DL_FLOAT;
```

`answers and`, `answers or` and `answers not` are for words that join or turn such questions. A
library word that calls no def-lang word costs nothing to call, and an error in it is reported at
the line that uses it.

### Arguments and flags

Arguments are words in capitals (`PERCENT percent of WHOLE`). Flags go in brackets after the
language: `machine[for SIGN in [>=, >, <=, <]] A SIGN B` makes the four orders from one body.

An abbreviation is in capitals too, so say that it is part of the phrase:
`def[literal HTML] VALUE as HTML`. An argument that the body never uses is reported as an error.

### The kernel: def-lang that runs while compiling

A file that asks for the kernel gets the language as a table while compiling, under the name it
chooses: `use kernel` calls it `kernel`, `use kernel as self` calls it `self`, as the examples here
do. A line that starts with that name and `[` runs then:

There is no name without `use kernel`, and each file's name is its own: a library keeps working
under its name, and does not hand it to the files that use it.

**Your own keys reach one step, like words.** A file sees what it wrote, and what the files it
`use`s wrote themselves, not what those borrowed. A word that runs while compiling also sees the
`self` of the line that uses it, and that wins: you can add to a library's values, or replace them,
for your own lines only. If two used files set one value differently, reading it is an error;
setting it in your file chooses.

Changes to words (`self["words"]`) and new names for entries reach the same way: the file that
makes one, and the files that use it. The library whose word it is reads its own lines as before.

| In `self` | What it is | Changing it |
|---|---|---|
| `["words"][PHRASE]` | every word: `level`, `naming`, `leftward`, `blocks`, `language` | changes the first four |
| `["modifiers"]`, `["languages"]`, `["statements"]`, `["flags"]` | the entries, by name | a new name set to an existing one is another name for it |
| `["last word"]` | the word defined last | no effect |
| `["definition"]` | in a modifier, the word being made (its argument) | changes it |
| anything else | yours: any key | kept from one run to the next |

The program's own lines are read after every definition, so a change to a word reaches lines
written above it too. A word that takes a word **as written** and speaks of `self` is looked up
while compiling, so the app holds only the value:

```
self["units"] is a new table
self["units"]["km"] is 1000

def AMOUNT (UNIT as written) in metres
    AMOUNT * self["units"][UNIT]

say 5 km in metres          // the app multiplies by 1000
```

A def-lang word of the form `NAME (DEFINITION as written)` that speaks of `self` is also a modifier: in
front of a definition it runs while compiling, with DEFINITION the table of what is being made (`level`,
`naming`), and `self["last word"]["level"]` the level of the word before:

```
def alongside (DEFINITION as written)
    DEFINITION["level"] is self["last word"]["level"]
```

Brackets read and set tables while the app runs too: `prices["tea"] is 3`. What runs while
compiling is built by the same compiler, run, and kept in the cache folder.

### What the compiler does itself

Only what needs part of a line to wait, or a name to be set: **set**, **choose**, **each**, **repeat**
and **while**. `forms.def` in `deflang-lib` gives them their phrases.

## The library

`deflang-lib` (the folder beside this one, or `DEFLANG_LIB`) holds every word. The rule: **a word is written in def-lang unless it cannot be**.
C is for what def-lang is built on (arithmetic, text and list access, the clock, chance)
and for the few words whose speed matters (`sum of`, `largest of`, comparisons). Words
that only combine other words, like `average of`, `first of`, `last of`, `random item of`,
`is between` and `is empty`, are def-lang. One word has one body.

An error inside a library word is reported at the line of the program that used it.

## In the editor

[deflang-editor](https://github.com/Pedram-A-Keyvani/deflang-editor), the VS Code extension, asks
the compiler which words a file sees and how its lines are grouped.

## Layout

| Folder | Holds |
|---|---|
| `src/` | the compiler: lines, words, reading, working out kinds, writing C |
| `runtime/` | what every executable carries: values, memory, errors |
| `tests/` | programs with the output they must give |

## Memory safety

- The compiler never frees memory while it runs, so it cannot use memory after
  freeing it.
- Executables count references. Tests fail if a run leaves an object unfreed.
- To test under the compiler's memory checkers:

```console
DEFLANG_CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all" make check
```

C bodies in libraries are trusted: nothing checks that they follow the rules above.

## Not there yet

- Kinds are not followed into lists and tables: what comes out of one is checked
  while running, and every item takes the room of any value.
- Not yet ported from the old library: files, web, server, templates, `every … seconds`,
  `A0 means A1` and `or if that fails`.
- Words that keep code for later, and libraries that change how lines are read.
- Capital letters: `in upper case` and `in lower case` change English letters only.
- Libraries are found beside the program or in `deflang-lib` (or `DEFLANG_LIB`); there is no installing.
