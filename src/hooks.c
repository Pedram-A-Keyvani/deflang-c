/* The C of a library's hooks becomes a shared library, compiled once and kept in a cache
 * folder under a name made from the C itself, so a library whose hooks have not changed
 * costs one dlopen. */
#include "deflang.h"
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *cache_folder(void) {
    const char *set = getenv("DEFLANG_CACHE"), *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    const char *folder = set ? set : xdg ? form("%s/deflang", xdg) : home ? form("%s/.cache/deflang", home) : "/tmp/deflang-cache";
    for (const char *c = folder + 1; *c; c++)
        if (*c == '/') mkdir(copy(folder, c - folder), 0777);
    mkdir(folder, 0777);
    return folder;
}
static uint64_t hash_of(const char *text, uint64_t hash) {
    for (const unsigned char *c = (const unsigned char *)text; *c; c++) hash = (hash ^ *c) * 1099511628211ull;
    return hash;
}
static char *contents(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return "";
    Text out = {0};
    char buffer[4096];
    size_t got;
    while ((got = fread(buffer, 1, sizeof buffer, file)) > 0) add(&out, "%.*s", (int)got, buffer);
    fclose(file);
    return out.at ? out.at : "";
}

void *plugin_open(const char *source) {
    const char *home = kernel_home();
    /* the name covers the C and the header it is written against, so a changed kernel compiles again */
    uint64_t hash = hash_of(contents(form("%s/src/deflang.h", home)), hash_of(source, 14695981039346656037ull));
    const char *folder = cache_folder(), *library = form("%s/hooks-%016llx.so", folder, (unsigned long long)hash);
    if (access(library, R_OK)) {
        const char *c = form("%s/hooks-%016llx.c", folder, (unsigned long long)hash), *temporary = form("%s.%d", library, (int)getpid());
        FILE *file = fopen(c, "w");
        if (!file || fputs(source, file) < 0 || fclose(file)) fail(NULL, "cannot write %s", c);
        const char *cc = getenv("CC");
        char *arguments[] = {(char *)(cc ? cc : "gcc"), "-std=gnu17", "-D_GNU_SOURCE", "-O1", "-w", "-shared", "-fPIC", "-I", (char *)form("%s/src", home), (char *)c, "-o", (char *)temporary, NULL};
        pid_t child = fork();
        if (child < 0) fail(NULL, "cannot start the C compiler");
        if (!child) { execvp(arguments[0], arguments); _exit(127); }
        int status;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) fail(NULL, "the C of the hooks does not compile");
        if (rename(temporary, library)) fail(NULL, "cannot keep %s", library);
        if (!getenv("DEFLANG_KEEP_C")) unlink(c);
    }
    void *plugin = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!plugin) fail(NULL, "cannot load the hooks: %s", dlerror());
    return plugin;
}
void *plugin_function(void *plugin, const char *name) { return dlsym(plugin, name); }
