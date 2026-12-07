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

Line *line_of(const Line *where, const char *text) {
    Line *line = take(sizeof *line);
    *line = (Line){where->file, text, where->number, 0, {0}};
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

/* what `lines`, run after the lines that fill `self`, say */
const char *compile_time(Program *program, const Line *where, List lines) {
    List all = {0};
    if (!program->self_lines.length) push(&all, line_of(where, "self is a new table"));
    else {
        push(&all, line_of(program->self_lines.at[0], "self is a new table"));
        for (size_t i = 0; i < program->self_lines.length; i++) push(&all, program->self_lines.at[i]);
    }
    for (size_t i = 0; i < lines.length; i++) push(&all, lines.at[i]);
    int pipes[2];
    fflush(NULL);
    if (pipe(pipes)) fail(where, "cannot run this while compiling");
    pid_t child = fork();
    if (child < 0) fail(where, "cannot run this while compiling");
    if (!child) {
        close(pipes[0]);
        program->main = all;
        program->made = (List){0};
        for (size_t i = 0; i < program->words.length; i++) ((Word *)program->words.at[i])->body = NULL;
        const char *c = translate(program);
        const char *kept = form("%s/run-%016llx", cache_folder(), (unsigned long long)hash_of(c, hash_of(whole_file(form("%s/runtime/dl.c", kernel_home())), hash_of(whole_file(form("%s/runtime/dl.h", kernel_home())), HASH))));
        const char *said = whole_file(kept);
        if (!said) {
            const char *program_file = form("%s.%d", kept, (int)getpid()), *output = form("%s.out", program_file);
            if (!build_c(c, program_file, "-O0")) fail(where, "this does not compile while compiling");
            pid_t run = fork();
            if (!run) {
                if (!freopen(output, "w", stdout)) _exit(1);
                unsetenv("DEFLANG_COUNT_OBJECTS"); /* asked of the app, not of this */
                execl(program_file, program_file, (char *)NULL);
                _exit(127);
            }
            int status;
            if (waitpid(run, &status, 0) != run || !WIFEXITED(status) || WEXITSTATUS(status)) _exit(1);
            said = whole_file(output);
            if (!said || rename(output, kept)) _exit(1);
            unlink(program_file);
        }
        size_t length = strlen(said);
        if (write(pipes[1], said, length) != (ssize_t)length) _exit(1);
        _exit(0);
    }
    close(pipes[1]);
    Text said = {0};
    add(&said, "%s", "");
    char buffer[4096];
    ssize_t got;
    while ((got = read(pipes[0], buffer, sizeof buffer)) > 0) add(&said, "%.*s", (int)got, buffer);
    close(pipes[0]);
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) fail(where, "this stopped while running at compile time");
    return said.at;
}
