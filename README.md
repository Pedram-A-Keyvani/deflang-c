# deflang

A phrase-based language that compiles to one native executable. The compiler is
small and written in C; the words are in libraries.

## Install

It needs Linux, `git`, `make` and `gcc`.

```console
git clone https://github.com/Pedram-A-Keyvani/deflang-c.git
make -C deflang-c install
```

This builds the compiler and links it as `deflang` in `~/.local/bin`, which must be on your PATH.
`make -C deflang-c uninstall` removes the link. The compiler has no words of its own: they come
from packages, which an app lists (see [Packages](#packages)).

## Start

```console
deflang new my-app       # my-app/package.txt, package.sum and my-app.def
deflang run my-app
```

## Commands

Every command is `deflang COMMAND PROGRAM`. PROGRAM is a `.def` file, or a folder with a `package.txt` that has a `start` line (the app). Left out, it is the app in the current folder: `deflang run`, `deflang install`.

| Command | Does |
|---|---|
| `deflang run PROGRAM` | runs it |
| `deflang build PROGRAM OUTPUT` | makes the executable OUTPUT |
| `deflang c PROGRAM` | shows the C it writes |
| `deflang kinds PROGRAM` | shows the kinds of value it worked out |
| `deflang words PROGRAM` | lists every phrase its lines are read with, and where it is |
| `deflang find "WORDS" [PROGRAM]` | looks through every phrase of the program and of all libraries for the ones that say what WORDS ask for: each with its file, the `use` line it needs (none, when the program can write it already), what it does, an example and the kinds it takes. A line that no phrase reads gets the closest phrases in its error |
| `deflang index [PROGRAM]` | writes a page with every phrase of every library, a line each, grouped by the `use` that brings it, with what it does and an example: `deflang index > PHRASES.md` |
| `deflang read PROGRAM` | shows how each line is grouped, for the editor |
| `deflang check PROGRAM` | says what could be cleaner in the words the program defines (see [Clean words](#clean-words)) |
| `deflang new FOLDER` | makes a folder with a `package.txt` and the file it starts in |
| `deflang add PROGRAM PACKAGE[@VERSION]` | adds a package to the app |
| `deflang remove PROGRAM PACKAGE` | takes a package off the app |
| `deflang install PROGRAM` | fetches the packages the app needs |
| `deflang list PROGRAM` | lists the packages it is built with, and their versions |

Sample programs are in [deflang-sample](https://github.com/Pedram-A-Keyvani/deflang-sample).
To test the compiler: `make -C deflang-c check`.

## Keywords

What the compiler itself reads. Every other word of a program, `def` and `say` among them, comes from a library.

| Keyword | Where |
|---|---|
| `use`, `use NAME from FILE`, `use ... as NAME` | [What `use` finds](#what-use-finds), [What a file can see](#what-a-file-can-see) |
| `language`, `modifier`, `statement`, `flag` | [Entries](#entries-the-words-a-library-is-written-with) |
| `words`, `hook define`, `hook body`, `hook line` | [Entries](#entries-the-words-a-library-is-written-with) |
| `answers` | [Questions answered while compiling](#questions-answered-while-compiling) |
| `kernel set`, `kernel choose`, `kernel each`, `kernel repeat`, `kernel while`, `kernel rule` | [What the compiler does itself](#what-the-compiler-does-itself) |
| `use .../kernel`, `use .../kernel as NAME` | [The kernel](#the-kernel-def-lang-that-runs-while-compiling) |
| `start`, `needs ... as NAME`, `replace ... => FOLDER` (in `package.txt`) | [Packages](#packages) |

## Reading a program

A program is a file of lines. `use` brings in a library: a file of words, in a package the app lists. What the
words are, and how to write them, is in the [guide](../deflang-sample/GUIDE.md), and on one page in the [card](../deflang-sample/CARD.md); this is how the compiler reads.

### What a file can see

A file's lines are read with the words it defines and the words of the files it `use`s, **not**
with what those use in turn. If `shapes.def` uses `lib/math`, a program that uses `shapes` gets its
words, and still has to `use lib/math` before writing `2 * 3`. A library's lines are likewise read
with its own words, whatever the program loads. A line that wants a word from elsewhere says
which: ``cannot read this line without `use lib/math` ``.

The same goes for the words a file is *written* with: a file that defines words says
`use lib/languages`, and `lib/modifiers`, `statements` or `flags` for `naming`, `cshared` or `[inside ...]`.

### How a line is grouped

A word says nothing about how it groups. A line is read every way its words could group it, and the
reading is the one way where each word gets what it takes, in the shape its words have:

1. A truth goes where a question is asked (`both`, `if`, `when`, a `given bool` place) or to a step,
   unless it is one word or in brackets. `+ - * /` take numbers.
2. `VALUE if QUESTION otherwise OTHER` takes whole sides, and `both`, `either` and `not` whole
   questions: `say both total > 2 and total < 9` is `say (both (total > 2) and (total < 9))`.
3. Signs and comparisons join whole phrases, `* /` before `+ -`, from the left:
   `say count of names + 1 > 2` is `say (((count of names) + 1) > 2)`, and `2 + 3 * 4 - 1` is `(2 + (3 * 4)) - 1`.
4. A phrase that starts with a word takes all that follows it (`say "total: " total` is
   `say ("total: " total)`, `twice 1 plus 2` is `twice (1 plus 2)`); one with places at both ends reads
   from the left (`1 plus 2 minus 3` is `(1 plus 2) minus 3`).
5. Where the kinds cannot tell, a word says what it goes inside: number-words has
   `COUNT hundred [inside thousand million billion]`, so `two thousand three hundred` is `two thousand (three hundred)`.
6. A comma closes all that came before it, as far as it can: `total / 3 rounded to 1 place` is
   `total / (3 rounded to 1 place)`, and `total / 3, rounded to 1 place` is `(total / 3), rounded to 1 place`.

Brackets and commas group a line, so no phrase has `(`, `)`, `[`, `]` or `,`; nor `:`, which puts a
loop's lines after it (only the kernel's loops have it). A line that still reads two ways is an error
that shows both, to be said with brackets, a comma, or a name for a part. `deflang read` shows each
line grouped. When a word is given what it does not take, the error shows the grouping too:

```
shop.def, line 6: `count of ITEMS` does not take a whole number
    say count of 2 + 1
    read as: say ((count of 2) + 1)
```

### Clean words

A word is either **vocabulary**, about the subject and said again and again (`the total of HAND`,
`paid AMOUNT saying MESSAGE`), or a **step** of the job, said once so that the line using it reads
like a sentence (`the dealer plays HAND from DECK`). Each is short. A word sees only what it is
given, so a step that takes many things is carrying the state of the job around: give it one table
of them, or let it do less. `deflang check` looks at the words in the program's own files, not
its packages', and says:

| Finding | Why |
|---|---|
| a word is not used | nothing says it, in the app or in a line run while compiling |
| a word used once takes more than 2 things | a step carrying state around |
| a phrase has more than 6 words | hard to say |
| 2 lines or more come again, in the same order | a word not written yet |

Each finding is `FILE:LINE: what`, and the exit status is 1 when there is one. Moving lines into a
word should cost the app nothing: def words are compiled for the kinds they are given, and C words
are `static inline` (with `+` written as a def-lang word, the benchmarks stayed within 2%).

### What `use` finds

`use NAME` brings in the file `NAME.def`, or all the files of the folder `NAME`, beside the file
that says it or at the top of its package. The top
of an app is the nearest folder with a `package.txt`, so a file in `components/` can `use server`.

`use PACKAGE/NAME` brings in a library of a package that the file's own package needs. PACKAGE is
the name its `needs ... as NAME` line gives: `use lib/math`. `use PACKAGE` alone brings in every
file at its top. A file in a package may use only the packages in that package's own `package.txt`.

- A folder gives all of its `.def` files (not the file its package starts in, which is a program).
- A name found twice is an error, as is a flag, modifier, statement or language declared twice.

## Packages

A package is a folder with a `package.txt`, kept in a git repository. Its address is where git
finds it, and a version is a tag like `v1.2.0`. There is no list of packages and nothing to sign
up to: this follows Go's modules.

```
// my-app/package.txt
start my-app.def
needs github.com/Pedram-A-Keyvani/deflang-lib v0.3.0 as lib
needs github.com/someone/shapes v1.2.0 as shapes
```

`start FILE` names the file the app begins in; it can have any name. A package without a `start` line is a library: it has words but no program. A package has no name of its own, and needs no `package.txt` if it needs no other package: each `needs ADDRESS VERSION as NAME` line says what *this* package calls the other, and `use NAME/FILE` uses it. A name is used once in a file, and `kernel` is taken.

There is no standard library: `deflang-lib`, the words of the language, is a package like any
other that the app lists. `deflang new` lists it.

```console
deflang add my-app github.com/someone/shapes          # the newest version, as `shapes`
deflang add my-app github.com/someone/shapes --as geo # another name: `use geo/...`
deflang add my-app github.com/someone/shapes@v1.3.0   # this one; add again to change it
deflang remove my-app github.com/someone/shapes
deflang install my-app                                # after cloning an app
deflang list my-app
```

- **Which version:** if packages ask for different versions of one, the highest is used. A major
  version of 2 or more is a new address (`github.com/someone/shapes/v2`).
- **`package.sum`:** `add` and `install` write it next to `package.txt`: the version used of
  each package, even those only other packages need, and a hash of what it holds. Keep it with
  the app. A tag that was moved to other code is an error.
- **Where they are kept:** `~/.deflang/pkg/ADDRESS@VERSION`, once for the machine (or in
  `DEFLANG_PKG`).
- **`replace`:** `replace github.com/someone/shapes => ../shapes` in an app's `package.txt` uses
  that folder instead, to work on a package. It is ignored in a package that is used by another.
- **No surprises:** `run` and `build` never fetch. If something is missing, they say to run
  `deflang install`.

**A package can run C on your machine while your app compiles.** Add only what you trust.

## How it compiles

### Kinds

Before writing C, the compiler works out what kinds of value can be where, from the
`given` lines of C words and by following def-lang words into their bodies, once for
each combination of kinds they are given. Where a value can only be a whole number,
a number or a truth, it becomes a plain C one.

### Entries: the words a library is written with

The kernel reads `use` and four words that declare an entry: `language`, `modifier`, `statement`
and `flag`. Everything else on a line (`def`, `machine`, `naming`, `cshared`, `[for ... in]`,
`kernel set`) is declared in `deflang-lib` (the folders `languages/`, `modifiers/`, `statements/` and `flags/` of `deflang-lib`), and what it does is said by its
**hooks**: in deflang-lib, def-lang that sets facts the kernel acts on (below); or ordinary C that
the kernel runs while it reads the library, and that can read and change anything the kernel keeps
about the word or line. A library, or a program, declares its own the same way:

```
modifier alongside              // naming, as the word before is
    hook define
        if (self->before) self->word->naming = self->before->naming;

statement shout
    words shout WORDS           // a whole line: shout hello
    hook line
        printf("%s\n", self->args[0]); fflush(stdout);
```

| Under an entry | Meaning |
|---|---|
| `words PATTERN` | how a statement or flag is written; names in capitals take the words in their places, each up to the next word of the pattern (a C hook reads them as `self->args[0]`, `[1]`, ... in order) |
| `hook define` | a language, modifier or flag: runs when a word is made, before its phrase is read |
| `hook body` | a language: runs when the lines below a word are known (the kernel reads `given` lines itself) |
| `hook line` | a statement: runs when its line is read |

A hook is the body of `void hook(Hook *self)`, written against [src/deflang.h](src/deflang.h): the
word being made (`takes`, `naming`, `blocks`, `inside`, `does`, `reads`, `versions`), the word
before it, its phrase, its lines, what `words` took, lines to read in its place (`replace`), and
every function of the kernel. The C of a library's hooks is compiled once, with `gcc`, into
`~/.cache/deflang` (or `DEFLANG_CACHE`), named by a hash of the C and of `deflang.h`; a library
whose hooks have not changed costs a `dlopen`, a few milliseconds.

A `hook define` can be def-lang instead: `hook define WORD`, with WORD the table of the word being
made (`naming`, `blocks`, `does`, `reads`, `literal`, `inside`) and the names in capitals of
`words` what they took. Lines that only set a fact, like `WORD["naming"] is true`, the kernel does itself, so a
library's own entries can be written so; anything else runs while compiling, in a file that uses
the kernel, and may read `self`:

```
language describe alongside       // a def that names, as the word before does
    hook define WORD
        WORD["does"] is "def"
        WORD["reads"] is "words"
        WORD["naming"] is self["last word"]["naming"]
```

A statement's `hook line LINE` sets facts of its line the same way: `shared c` (its lines below are
shared C) and `shares` (`NAME is VALUE` after it is a name the words share). A language that sets
`reads` to `versions` needs no `hook body`: the kernel reads its `given` lines, and `WORD["one for
each"] is "NAMES in ITEMS"` is what `[for NAME in [a, b]]` does. So deflang-lib's hooks are def-lang
only; C hooks stay for a library or program that wants one. `hook body` is C.

### Questions answered while compiling

A C word that only asks something can say so with an `answers` line, and the compiler answers it
when it knows the kinds, leaving only the chosen part of `X if QUESTION otherwise Y` in the app:

```
machine VALUE is a number
    answers int or float
    given value, gives bool
        return VALUE.tag == DL_INT || VALUE.tag == DL_FLOAT;
```

`answers and`, `answers or` and `answers not` are for words that join or turn such questions.

`answers +` and `answers -` say that, for two whole numbers, the word is C's `+` or `-` with a
check for overflow. Where both are sure to be small, the compiler writes C's own `+` or `-` with no
check, so GCC can run a loop several bytes at a time. A number written in the line is small up to
2^61 either way; so is a name of the word's own when every line that sets it gives a number written
as text of at most 2^32 either way, itself, or itself plus or minus 1 (`count is count + 1`). From
2^32 it takes 2^61 - 2^32 steps of one to reach 2^61, more than 70 years at a billion a second.
A count over a 150 KB text in def-lang took 2.08M instructions with the check and 1.02M without
(0.88M in C).

A library word that calls no def-lang word costs nothing to call, and an error in it is reported at
the line that uses it.

### The kernel: def-lang that runs while compiling

A file that asks for the kernel gets the language as a table while compiling, under the name it
chooses: `use lib/kernel` calls it `kernel`, `use lib/kernel as self` calls it `self`, as the examples here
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
| `["words"][PHRASE]` | every word: `naming`, `blocks`, `language` | changes the first two |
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

def AMOUNT (UNIT as written) in meters
    AMOUNT * self["units"][UNIT]

say 5 km in meters          // the app multiplies by 1000
```

A def-lang word of the form `NAME (DEFINITION as written)` that speaks of `self` is also a modifier: in
front of a definition it runs while compiling, with DEFINITION the table of what is being made
(`naming`, `blocks`), and `self["last word"]` the word before:

```
def alongside (DEFINITION as written)
    DEFINITION["naming"] is self["last word"]["naming"]
```

Brackets read and set tables while the app runs too: `prices["tea"] is 3`. What runs while
compiling is built by the same compiler, run, and kept in the cache folder.

### What the compiler does itself

Only what needs part of a line to wait, a name to be set, or a word to end: **set**, **choose**,
**each**, **repeat**, **while** and **rule**. `forms.def` in `deflang-lib` gives them their phrases.

A **rule** is a line of a word, `ACTION when QUESTION`: when QUESTION is true, ACTION runs, its
value is what the word gives, and the word ends there. ACTION runs only then, and the question
takes the rest of the line. A word can be written as its rules, in order, like a journal of the
job, with what is done when none fits on the last line:

```
def the address in ASKED
    turned away with "431 Request Header Fields Too Large" saying "The request is too long." when ASKED was cut off
    hung up when ASKED never ended
    turned away with "405 Method Not Allowed" saying "Only GET is answered." when not ((the method of ASKED) = "GET")
    the address of ASKED
```

It is C's `if (...) { result = ...; goto end; }`, with what the loops it is in hold let go first.

## deflang-lib

[deflang-lib](https://github.com/Pedram-A-Keyvani/deflang-lib) is the package of the language's own words. The compiler has none
of its own, and what they are is in the [guide](../deflang-sample/GUIDE.md).

## In the editor

[deflang-editor](https://github.com/Pedram-A-Keyvani/deflang-editor), the VS Code extension, asks
the compiler which words a file sees and how its lines are grouped.

## Layout

| Folder | Holds |
|---|---|
| `src/` | the compiler: lines, words, reading, working out kinds, writing C |
| `runtime/` | what every executable carries: values, memory, errors |
| `tests/` | programs with the output they must give, and a check of every library example |

## Examples are tests

`make check` also runs the `// Example:` lines written over deflang-lib's words. An example
whose result is one value is run, and must give it:

```
// Example: sum of [1, 2, 3]
//          → 6
```

A result is a number, `True`, `False`, `nothing`, a text in `"double quotes"` (as JSON writes
it) or `'single quotes'` (letter for letter), a list or a table as JSON writes it, or
`error: MESSAGE`. A result that says more, like `like 4` or `, when ...`, is only read.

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
- Packages: no `update` or `tidy` command, and no list of names to add by (`add` takes the whole address).
