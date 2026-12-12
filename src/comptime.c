/* Running def-lang while compiling. The lines are built into a program by the same compiler,
 * run, and what they say comes back; there is no second implementation of the language.
 * `self` is an ordinary table there: every run starts with the lines that fill it.
 * The work is done in a child, so nothing the compiler holds is touched, and what a program
 * said is kept under a name made from its C. */
#include "deflang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEEPEST_RUN 8

Line *line_of(const Line *where, const char *text) {
    Line *line = take(sizeof *line);
    *line = (Line){where->file, text, where->number, 0, {0}, where->source, true, NULL};
    return line;
}

static const char *whole_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    Text out = {0};
    add(&out, "%s", "");
    char buffer[4096];
    size_t got;
    while ((got = fread(buffer, 1, sizeof buffer, file)) > 0) add(&out, "%.*s", (int)got, buffer);
    fclose(file);
    return out.at;
}

static void write_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (!file || fputs(text, file) < 0 || fclose(file)) fail(NULL, "cannot write %s", path);
}

/* what is said and what is told, with this between them in the cache */
#define BETWEEN '\035'
#define USED '\036' /* ends the numbers of the words used */

const char *compile_time(Program *program, const Line *where, List lines, const char *state) {
    List all = {0};
    const char *name = ((Line *)lines.at[0])->source->kernel;
    push(&all, line_of(where, form("%s is the language as it is", name)));
    for (size_t i = 0; i < lines.length; i++) push(&all, lines.at[i]);
    /* every run while compiling is a copy of the compiler: never let them nest without end */
    static int deep; /* a copy inherits it */
    if (deep == DEEPEST_RUN) fail(where, "this runs def-lang while compiling, inside itself, without end");
    int pipes[2];
    fflush(NULL);
    if (pipe(pipes)) fail(where, "cannot run this while compiling");
    pid_t child = fork();
    if (child < 0) fail(where, "cannot run this while compiling");
    if (!child) {
        close(pipes[0]);
        deep++;
        program->main = all;
        program->reached_only = true;
        program->made = (List){0};
        for (size_t i = 0; i < program->words.length; i++) ((Word *)program->words.at[i])->body = NULL;
        const char *c = translate(program);
        /* the words these lines use, for `deflang check`: their numbers, before what was said */
        int *uses = take((program->words.length + 1) * sizeof *uses);
        count_uses(program, read_all(program), uses);
        Text used = {0};
        add(&used, "%s", "");
        for (size_t i = 0; i < program->words.length; i++)
            if (uses[i]) add(&used, "%zu ", i);
        add(&used, "%c", USED);
        for (size_t done = 0; done < strlen(used.at);) {
            ssize_t wrote = write(pipes[1], used.at + done, strlen(used.at) - done);
            if (wrote <= 0) _exit(1);
            done += wrote;
        }
        unsigned long long hash = hash_of(state, hash_of(c, hash_of(whole_file(form("%s/runtime/dl.c", kernel_home())), hash_of(whole_file(form("%s/runtime/dl.h", kernel_home())), HASH))));
        const char *kept = form("%s/run-%016llx", cache_folder(), hash);
        const char *result = whole_file(kept);
        if (!result) {
            const char *program_file = form("%s.%d", kept, (int)getpid()), *output = form("%s.out", program_file);
            const char *given = form("%s.state", program_file), *told = form("%s.told", program_file);
            if (!build_c(c, program_file, "-O0")) fail(where, "this does not compile while compiling");
            write_file(given, state);
            pid_t run = fork();
            if (!run) {
                if (!freopen(output, "w", stdout)) _exit(1);
                unsetenv("DEFLANG_COUNT_OBJECTS"); /* asked of the app, not of this */
                setenv("DEFLANG_STATE", given, 1);
                setenv("DEFLANG_TOLD", told, 1);
                execl(program_file, program_file, (char *)NULL);
                _exit(127);
            }
            int status;
            if (waitpid(run, &status, 0) != run || !WIFEXITED(status) || WEXITSTATUS(status)) _exit(1);
            const char *said = whole_file(output), *back = whole_file(told);
            if (!said) _exit(1);
            result = form("%s%c%s", said, BETWEEN, back ? back : "");
            write_file(output, result);
            if (rename(output, kept)) _exit(1);
            unlink(program_file), unlink(given), unlink(told);
        }
        size_t length = strlen(result);
        for (size_t done = 0; done < length;) {
            ssize_t wrote = write(pipes[1], result + done, length - done);
            if (wrote <= 0) _exit(1);
            done += wrote;
        }
        _exit(0);
    }
    close(pipes[1]);
    Text got_all = {0};
    add(&got_all, "%s", "");
    char buffer[4096];
    ssize_t got;
    while ((got = read(pipes[0], buffer, sizeof buffer)) > 0) add(&got_all, "%.*s", (int)got, buffer);
    close(pipes[0]);
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) fail(where, "this stopped while running at compile time");
    char *said = strchr(got_all.at, USED);
    if (!said) fail(where, "this stopped while running at compile time");
    *said++ = 0;
    for (char *n = got_all.at, *end; *n; n = end) {
        size_t number = strtoul(n, &end, 10);
        if (end == n) break;
        ((Word *)program->words.at[number])->used_while_compiling = true;
    }
    char *between = strrchr(said, BETWEEN);
    program->told = between ? between + 1 : "";
    if (between) *between = 0;
    return said;
}
