/* def-lang: `run` and `build` translate a program to C and compile it with gcc. */
#include "deflang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <limits.h>

const char *kernel_home(void) { /* where src/ and runtime/ are */
    const char *set = getenv("DEFLANG_HOME");
    if (set) return set;
    char path[PATH_MAX];
    ssize_t length = readlink("/proc/self/exe", path, sizeof path - 1);
    if (length <= 0) return ".";
    path[length] = 0;
    char *slash = strrchr(path, '/');
    if (slash) *slash = 0;
    return copy(path, strlen(path));
}
static int wait_for(char **arguments) {
    pid_t child = fork();
    if (child < 0) fail(NULL, "cannot start %s", arguments[0]);
    if (!child) {
        execvp(arguments[0], arguments);
        fprintf(stderr, "cannot run %s\n", arguments[0]);
        _exit(127);
    }
    int status;
    if (waitpid(child, &status, 0) != child) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}
bool build_c(const char *c, const char *out, const char *flags) {
    const char *source = form("%s.c", out), *cc = getenv("CC");
    FILE *file = fopen(source, "w");
    if (!file || fputs(c, file) < 0 || fclose(file)) fail(NULL, "cannot write %s", source);
    List arguments = {0};
    push(&arguments, (void *)(cc ? cc : "gcc"));
    /* Some Intel processors run a loop at half speed when a jump crosses a 32-byte
     * boundary of the code. This asks the assembler to keep jumps clear of them. */
#if defined(__x86_64__) || defined(__i386__)
#define FASTER " -Wa,-mbranches-within-32B-boundaries"
#else
#define FASTER ""
#endif
    const char *chosen = flags ? flags : "-O3 -flto -falign-jumps=32 -falign-loops=32" FASTER;
    char *words = copy(chosen, strlen(chosen));
    for (char *word = strtok(words, " "); word; word = strtok(NULL, " ")) push(&arguments, word);
    const char *fixed[] = {"-std=gnu17", "-D_GNU_SOURCE", "-w", "-I", form("%s/runtime", kernel_home()), source, form("%s/runtime/dl.c", kernel_home()), "-o", out, "-lm", "-pthread"};
    for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++) push(&arguments, (void *)fixed[i]);
    push(&arguments, NULL);
    int status = wait_for((char **)arguments.at);
    if (!getenv("DEFLANG_KEEP_C")) unlink(source);
    return !status;
}

int main(int count, char **arguments) {
    static const struct { const char *name; int arguments; const char *usage; } commands[] = {
        {"run", 3, "run PROGRAM"}, {"build", 4, "build PROGRAM OUTPUT"}, {"c", 3, "c PROGRAM"}, {"kinds", 3, "kinds PROGRAM"},
        {"words", 3, "words PROGRAM"}, {"read", 3, "read PROGRAM"}, {"new", 3, "new PROGRAM"}, {"add", 4, "add PROGRAM PACKAGE[@VERSION]"},
        {"remove", 4, "remove PROGRAM PACKAGE"}, {"install", 3, "install PROGRAM"}, {"list", 3, "list PROGRAM"}};
    size_t chosen = sizeof commands / sizeof *commands;
    for (size_t i = 0; count > 1 && i < chosen; i++)
        if (!strcmp(arguments[1], commands[i].name)) chosen = i;
    bool tabs = chosen < sizeof commands / sizeof *commands && !strcmp(commands[chosen].name, "words") && count == 4 && !strcmp(arguments[3], "--tabs");
    if (chosen == sizeof commands / sizeof *commands || (count != commands[chosen].arguments && !(tabs))) {
        fputs("usage:", stderr);
        for (size_t i = 0; i < sizeof commands / sizeof *commands; i++) fprintf(stderr, "%s deflang %s\n", i ? "      " : "", commands[i].usage);
        return 2;
    }
    const char *app = arguments[2], *path = app;
    struct stat found;
    if (!stat(path, &found) && S_ISDIR(found.st_mode)) path = form("%s/main.def", path);
    const char *command = arguments[1];
    if (!strcmp(command, "new")) {
        new_package(app, app);
        return fflush(stdout) != 0;
    }
    if (!strcmp(command, "add") || !strcmp(command, "remove") || !strcmp(command, "install") || !strcmp(command, "list")) {
        const char *folder = app_folder(path);
        if (!strcmp(command, "add")) add_package(folder, app, arguments[3]);
        else if (!strcmp(command, "remove")) remove_package(folder, app, arguments[3]);
        else if (!strcmp(command, "install")) install_packages(folder, app);
        else list_packages(folder, app);
        return fflush(stdout) != 0;
    }
    Program *program = load(path, app);
    if (!strcmp(arguments[1], "words")) {
        list_words(program, count > 3 && !strcmp(arguments[3], "--tabs"));
        return fflush(stdout) != 0;
    }
    if (!strcmp(arguments[1], "read")) {
        show_reading(program);
        return fflush(stdout) != 0;
    }
    if (!strcmp(arguments[1], "kinds")) return fputs(report(work_out(program)), stdout) < 0;
    const char *c = translate(program);
    if (!strcmp(arguments[1], "c")) return fputs(c, stdout) < 0;
    if (!strcmp(arguments[1], "build")) {
        const char *out = count > 3 ? arguments[3] : "program";
        if (!build_c(c, out, getenv("DEFLANG_CFLAGS"))) fail(NULL, "gcc could not compile the program");
        return 0;
    }
    char folder[] = "/tmp/deflang-XXXXXX";
    if (!mkdtemp(folder)) fail(NULL, "cannot make a temporary folder");
    const char *out = form("%s/program", folder);
    int status = 1;
    if (build_c(c, out, getenv("DEFLANG_CFLAGS"))) {
        char *run[] = {(char *)out, NULL};
        status = wait_for(run);
        unlink(out);
    }
    if (!getenv("DEFLANG_KEEP_C")) rmdir(folder);
    return status;
}
