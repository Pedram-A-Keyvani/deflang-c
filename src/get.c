/* Packages, as Go has modules. A package is a folder with a package.txt:
 *     package github.com/someone/shapes
 *     needs github.com/someone/other v1.2.0
 *     replace github.com/someone/other => ../other        (an app's only)
 * Its address is where git finds it; a version is a tag, `v1.2.3`. An app's package.sum lists the
 * version of each package it builds with (the highest any package asks for) and a hash of what it
 * holds. Each version is kept once for the machine, in ~/.deflang/pkg/ADDRESS@VERSION. Only
 * `new`, `add`, `remove` and `install` fetch anything; compiling never does. */
#include "deflang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define STARTER "github.com/Pedram-A-Keyvani/deflang-lib"

typedef struct { const char *path, *version, *hash; } Need;
typedef struct { const char *path, *folder; } Replace;
typedef struct { const char *file, *path; List needs, replaces, lines; /* of Need, Replace, char: the file's lines */ } Manifest;

const char *package_cache(void) {
    const char *set = getenv("DEFLANG_PKG"), *home = getenv("HOME");
    if (set) return set;
    if (!home) fail(NULL, "there is no HOME folder: set DEFLANG_PKG");
    return form("%s/.deflang/pkg", home);
}
static bool there(const char *folder) {
    struct stat found;
    return !stat(folder, &found) && S_ISDIR(found.st_mode);
}
static bool exists(const char *file) { return !access(file, F_OK); }

/* ---- addresses and versions */
static bool address_ok(const char *path) {
    if (!*path || path[0] == '-' || path[0] == '/' || strstr(path, "..") || strstr(path, "//") || path[strlen(path) - 1] == '/') return false;
    for (const char *c = path; *c; c++)
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./", *c)) return false;
    return true;
}
static bool numbers(const char *version, long *three) {
    char *end;
    if (version[0] != 'v') return false;
    const char *at = version + 1;
    for (int i = 0; i < 3; i++) {
        if (*at < '0' || *at > '9') return false;
        three[i] = strtol(at, &end, 10);
        at = end;
        if (i < 2 && *at++ != '.') return false;
    }
    return !*at;
}
static int newer(const char *a, const char *b) {
    long x[3], y[3];
    numbers(a, x), numbers(b, y);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i]) return x[i] > y[i] ? 1 : -1;
    return 0;
}
static bool version_ok(const char *version) { long three[3]; return numbers(version, three); }
/* the last word of the address: what a program calls it (`.../shapes/v2` is `shapes`) */
static const char *short_name(const char *path) {
    size_t length = strlen(path);
    const char *slash = strrchr(path, '/');
    if (slash && slash[1] == 'v' && slash[2] && strspn(slash + 2, "0123456789") == strlen(slash + 2)) {
        length = (size_t)(slash - path);
        slash = NULL;
        for (const char *c = path; c < path + length; c++)
            if (*c == '/') slash = c;
    }
    const char *from = slash ? slash + 1 : path;
    return copy(from, path + length - from);
}

/* ---- git, run without a shell; only the usual ways of fetching are allowed */
static bool git(const char *const *arguments, char *said, size_t room) {
    int end[2];
    if (said && pipe(end)) fail(NULL, "cannot start git");
    fflush(NULL);
    pid_t child = fork();
    if (child < 0) fail(NULL, "cannot start git");
    if (!child) {
        if (said) dup2(end[1], 1), close(end[0]), close(end[1]);
        setenv("GIT_ALLOW_PROTOCOL", "https:ssh:git:file", 1);
        setenv("GIT_TERMINAL_PROMPT", "0", 1);
        execvp("git", (char *const *)arguments);
        perror("git");
        _exit(127);
    }
    if (said) {
        close(end[1]);
        size_t length = 0;
        ssize_t got;
        while (length + 1 < room && (got = read(end[0], said + length, room - 1 - length)) > 0) length += (size_t)got;
        said[length] = 0;
        close(end[0]);
    }
    int status;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status);
}
static void make_folders(const char *folder) {
    char *path = (char *)copy(folder, strlen(folder));
    for (char *c = path + 1; *c; c++)
        if (*c == '/') *c = 0, mkdir(path, 0755), *c = '/';
    mkdir(path, 0755);
}
static void thrown_away(const char *folder) {
    const char *remove[] = {"rm", "-rf", "--", folder, NULL};
    pid_t child = fork();
    if (!child) execvp("rm", (char *const *)remove), _exit(127);
    if (child > 0) waitpid(child, NULL, 0);
}
static const char *url_of(const char *path) { return form("https://%s.git", path); }
static const char *kept(const char *path, const char *version) { return form("%s/%s@%s", package_cache(), path, version); }

/* the newest version of a package, from its tags */
static const char *latest(const char *path) {
    static char said[1 << 16];
    const char *ask[] = {"git", "ls-remote", "--tags", "--refs", "--", url_of(path), NULL};
    if (!git(ask, said, sizeof said)) fail(NULL, "git could not reach %s", url_of(path));
    const char *best = NULL;
    for (char *line = strtok(said, "\n"); line; line = strtok(NULL, "\n")) {
        const char *tag = strstr(line, "refs/tags/");
        if (!tag) continue;
        const char *version = copy(tag + 10, strlen(tag + 10));
        if (version_ok(version) && (!best || newer(version, best) > 0)) best = version;
    }
    if (!best) fail(NULL, "%s has no version: a version is a tag like v1.0.0", path);
    return best;
}
static const char *tree_of(const char *folder) {
    static char said[128];
    const char *ask[] = {"git", "-C", folder, "rev-parse", "HEAD^{tree}", NULL};
    if (!git(ask, said, sizeof said)) fail(NULL, "cannot read %s", folder);
    said[strcspn(said, "\n")] = 0;
    return copy(said, strlen(said));
}
static List recorded; /* of Need: package.sum as it was, to tell a tag that was moved */
static const char *tree_of(const char *folder);
static void same_as_recorded(const char *path, const char *version, const char *folder) {
    for (size_t i = 0; i < recorded.length; i++) {
        const Need *before = recorded.at[i];
        if (!strcmp(before->path, path) && !strcmp(before->version, version) && strcmp(before->hash, tree_of(folder)))
            fail(NULL, "%s %s is not what package.sum recorded: its tag was moved", path, version);
    }
}
/* the folder of a package version, fetched if it is not there yet */
static const char *fetch(const char *path, const char *version) {
    const char *folder = kept(path, version);
    if (there(folder)) return folder;
    printf("fetching %s %s\n", path, version);
    make_folders(package_cache());
    char *clone = (char *)form("%s/.new-XXXXXX", package_cache());
    if (!mkdtemp(clone)) fail(NULL, "cannot make a folder in %s", package_cache());
    const char *cloning[] = {"git", "clone", "-q", "--no-checkout", "--", url_of(path), clone, NULL};
    if (!git(cloning, NULL, 0)) rmdir(clone), fail(NULL, "git could not fetch %s", url_of(path));
    const char *checkout[] = {"git", "-C", clone, "-c", "advice.detachedHead=false", "checkout", "-q", "--detach", form("refs/tags/%s", version), NULL};
    if (!git(checkout, NULL, 0)) thrown_away(clone), fail(NULL, "%s has no version %s", path, version);
    if (recorded.length) { /* before it is kept */
        const char *moved = NULL;
        for (size_t i = 0; i < recorded.length && !moved; i++) {
            const Need *before = recorded.at[i];
            if (!strcmp(before->path, path) && !strcmp(before->version, version) && strcmp(before->hash, tree_of(clone))) moved = before->hash;
        }
        if (moved) thrown_away(clone), fail(NULL, "%s %s is not what package.sum recorded: its tag was moved", path, version);
    }
    char *parent = (char *)copy(folder, strlen(folder));
    *strrchr(parent, '/') = 0;
    make_folders(parent);
    if (rename(clone, folder)) thrown_away(clone), fail(NULL, "cannot keep %s in %s", path, package_cache());
    return folder;
}

/* ---- package.txt and package.sum */
static Manifest manifest(const char *folder) {
    Manifest m = {form("%s/package.txt", folder), NULL, {0}, {0}, {0}};
    FILE *file = fopen(m.file, "r");
    if (!file) fail(NULL, "there is no %s: `deflang new` makes one", m.file);
    char *buffer = NULL;
    size_t room = 0;
    for (int number = 1; getline(&buffer, &room, file) >= 0; number++) {
        push(&m.lines, copy(buffer, strlen(buffer)));
        char *rest, *part[5];
        int parts = 0;
        for (char *one = strtok_r(buffer, " \t\r\n", &rest); one && parts < 5; one = strtok_r(NULL, " \t\r\n", &rest)) part[parts++] = one;
        if (!parts || !strncmp(part[0], "//", 2)) continue;
        const char *say = form("%s, line %d: ", m.file, number);
        if (!strcmp(part[0], "package") && parts == 2 && address_ok(part[1]) && !m.path) m.path = copy(part[1], strlen(part[1]));
        else if (!strcmp(part[0], "needs") && parts == 3 && address_ok(part[1]) && version_ok(part[2])) {
            Need *need = take(sizeof *need);
            *need = (Need){copy(part[1], strlen(part[1])), copy(part[2], strlen(part[2])), NULL};
            push(&m.needs, need);
        } else if (!strcmp(part[0], "replace") && parts == 4 && !strcmp(part[2], "=>") && address_ok(part[1])) {
            Replace *replace = take(sizeof *replace);
            *replace = (Replace){copy(part[1], strlen(part[1])), copy(part[3], strlen(part[3]))};
            push(&m.replaces, replace);
        } else fail(NULL, "%sa line is `package ADDRESS`, `needs ADDRESS vX.Y.Z` or `replace ADDRESS => FOLDER`", say);
    }
    free(buffer);
    fclose(file);
    if (!m.path) fail(NULL, "%s has no `package ADDRESS` line", m.file);
    return m;
}
static const Replace *replacement(const Manifest *app, const char *path) {
    for (size_t i = 0; i < app->replaces.length; i++)
        if (!strcmp(((Replace *)app->replaces.at[i])->path, path)) return app->replaces.at[i];
    return NULL;
}
static List sum_of(const char *folder) {
    List found = {0};
    const char *path = form("%s/package.sum", folder);
    FILE *file = fopen(path, "r");
    if (!file) return found;
    char *buffer = NULL;
    size_t room = 0;
    for (int number = 1; getline(&buffer, &room, file) >= 0; number++) {
        char *rest, *part[4];
        int parts = 0;
        for (char *one = strtok_r(buffer, " \t\r\n", &rest); one && parts < 4; one = strtok_r(NULL, " \t\r\n", &rest)) part[parts++] = one;
        if (!parts) continue;
        if (parts != 3 || !address_ok(part[0]) || !version_ok(part[1])) fail(NULL, "%s, line %d: a line is ADDRESS VERSION HASH", path, number);
        Need *need = take(sizeof *need);
        *need = (Need){copy(part[0], strlen(part[0])), copy(part[1], strlen(part[1])), copy(part[2], strlen(part[2]))};
        push(&found, need);
    }
    free(buffer);
    fclose(file);
    return found;
}
static void write_sum(const char *folder, List sum) {
    const char *path = form("%s/package.sum", folder);
    for (size_t i = 1; i < sum.length; i++) /* by address, then version */
        for (size_t j = i; j && strcmp(((Need *)sum.at[j - 1])->path, ((Need *)sum.at[j])->path) > 0; j--) {
            void *swap = sum.at[j];
            sum.at[j] = sum.at[j - 1], sum.at[j - 1] = swap;
        }
    if (!sum.length) { unlink(path); return; }
    FILE *file = fopen(path, "w");
    if (!file) fail(NULL, "cannot write %s", path);
    for (size_t i = 0; i < sum.length; i++) fprintf(file, "%s %s %s\n", ((Need *)sum.at[i])->path, ((Need *)sum.at[i])->version, ((Need *)sum.at[i])->hash);
    if (fclose(file)) fail(NULL, "cannot write %s", path);
}
static void write_manifest(const Manifest *m) {
    FILE *file = fopen(m->file, "w");
    if (!file) fail(NULL, "cannot write %s", m->file);
    for (size_t i = 0; i < m->lines.length; i++) fputs(m->lines.at[i], file);
    if (fclose(file)) fail(NULL, "cannot write %s", m->file);
}

/* ---- choosing versions: every version any package asks for is looked at, and the highest of
 * each package is the one used */
static void choose(const char *folder, const Manifest *app) {
    List all = {0}, sum = sum_of(folder), chosen = {0};
    recorded = sum;
    for (size_t i = 0; i < app->needs.length; i++) push(&all, app->needs.at[i]);
    for (size_t i = 0; i < all.length; i++) {
        const Need *need = all.at[i];
        bool seen = false;
        for (size_t j = 0; j < i; j++) seen |= !strcmp(((Need *)all.at[j])->path, need->path) && !strcmp(((Need *)all.at[j])->version, need->version);
        if (seen) continue;
        const Replace *replace = replacement(app, need->path);
        const char *where = replace ? form("%s/%s", folder, replace->folder) : fetch(need->path, need->version);
        Manifest dependency = manifest(where);
        if (strcmp(dependency.path, need->path)) fail(NULL, "%s is %s, not %s", where, dependency.path, need->path);
        for (size_t n = 0; n < dependency.needs.length; n++) push(&all, dependency.needs.at[n]);
    }
    for (size_t i = 0; i < all.length; i++) {
        const Need *need = all.at[i];
        if (replacement(app, need->path)) continue;
        Need *best = NULL;
        for (size_t j = 0; j < chosen.length; j++)
            if (!strcmp(((Need *)chosen.at[j])->path, need->path)) best = chosen.at[j];
        if (best && newer(need->version, best->version) <= 0) continue;
        if (!best) best = take(sizeof *best), push(&chosen, best);
        *best = (Need){need->path, need->version, NULL};
    }
    for (size_t i = 0; i < chosen.length; i++) {
        Need *one = chosen.at[i];
        same_as_recorded(one->path, one->version, kept(one->path, one->version));
        one->hash = tree_of(kept(one->path, one->version));
    }
    write_sum(folder, chosen);
}

/* ---- what a program is built with, read without any fetching */
static List built;       /* of Package, the app's own first */
static const char *built_for;
const Package *app_package(void) { return built.length ? built.at[0] : NULL; }
List package_list(void) { return built; }

static Package *named_package(List list, const char *path) {
    for (size_t i = 1; i < list.length; i++)
        if (!strcmp(((Package *)list.at[i])->path, path)) return list.at[i];
    return NULL;
}
static void needs_of(Package *package, const Manifest *m, const char *app) {
    for (size_t i = 0; i < m->needs.length; i++) {
        Package *used = named_package(built, ((Need *)m->needs.at[i])->path);
        if (!used) fail(NULL, "%s is not installed: run `deflang install %s`", ((Need *)m->needs.at[i])->path, app);
        push(&package->needs, used);
    }
}
void use_packages(const char *folder, const char *app) {
    if (built_for) return;
    built_for = folder;
    Manifest m = manifest(folder);
    List sum = sum_of(folder);
    Package *own = take(sizeof *own);
    *own = (Package){m.path, short_name(m.path), "", realpath(folder, NULL), {0}};
    push(&built, own);
    for (size_t i = 0; i < m.replaces.length; i++) {
        const Replace *replace = m.replaces.at[i];
        const char *where = realpath(form("%s/%s", folder, replace->folder), NULL);
        if (!where) fail(NULL, "%s: there is no folder %s", m.file, replace->folder);
        Package *package = take(sizeof *package);
        *package = (Package){replace->path, short_name(replace->path), "", where, {0}};
        push(&built, package);
    }
    for (size_t i = 0; i < sum.length; i++) {
        const Need *one = sum.at[i];
        const char *where = realpath(kept(one->path, one->version), NULL);
        if (!where) fail(NULL, "%s %s is not installed: run `deflang install %s`", one->path, one->version, app);
        Package *package = take(sizeof *package);
        *package = (Package){one->path, short_name(one->path), one->version, where, {0}};
        push(&built, package);
    }
    needs_of(own, &m, app);
    for (size_t i = 1; i < built.length; i++) {
        Package *package = built.at[i];
        Manifest dependency = manifest(package->folder);
        needs_of(package, &dependency, app);
    }
}
/* the package a file is in: the app, for what is not in another */
const Package *package_of(const char *file) {
    const char *whole = realpath(file, NULL);
    const Package *found = NULL;
    for (size_t i = 0; whole && i < built.length; i++) {
        const Package *package = built.at[i];
        size_t length = strlen(package->folder);
        if (!strncmp(whole, package->folder, length) && whole[length] == '/' && (!found || length > strlen(found->folder))) found = package;
    }
    return found ? found : app_package();
}
bool in_package(const char *file) {
    const Package *package = package_of(file);
    return package && package != app_package();
}

/* ---- the commands */
static const char *app_name(const char *app) {
    const char *slash = strrchr(app, '/');
    return slash && slash[1] ? slash + 1 : app;
}
void install_packages(const char *folder, const char *app) {
    Manifest m = manifest(folder);
    choose(folder, &m);
    size_t count = sum_of(folder).length;
    printf("%zu package%s\n", count, count == 1 ? "" : "s");
    (void)app;
}
void add_package(const char *folder, const char *app, const char *what) {
    Manifest m = manifest(folder);
    char *at = strchr(what, '@');
    const char *path = at ? copy(what, (size_t)(at - what)) : what;
    if (!address_ok(path)) fail(NULL, "%s is not a package address, like github.com/someone/shapes", path);
    if (at && !version_ok(at + 1)) fail(NULL, "%s is not a version, like v1.2.0", at + 1);
    const char *version = at ? at + 1 : latest(path);
    const char *line = form("needs %s %s\n", path, version);
    bool changed = false;
    for (size_t i = 0; i < m.lines.length; i++) {
        char *text = (char *)m.lines.at[i];
        if (!strncmp(text, "needs ", 6) && !strncmp(text + 6, path, strlen(path)) && text[6 + strlen(path)] == ' ') m.lines.at[i] = (void *)line, changed = true;
    }
    if (!changed) {
        size_t last = m.lines.length;
        if (last && !strchr(m.lines.at[last - 1], '\n')) m.lines.at[last - 1] = (void *)form("%s\n", (char *)m.lines.at[last - 1]);
        push(&m.lines, (void *)line);
    }
    Need *need = take(sizeof *need);
    *need = (Need){path, version, NULL};
    List needs = {0};
    for (size_t i = 0; i < m.needs.length; i++)
        if (strcmp(((Need *)m.needs.at[i])->path, path)) push(&needs, m.needs.at[i]);
    push(&needs, need);
    m.needs = needs;
    choose(folder, &m);
    write_manifest(&m);
    printf("%s %s\nNote: a package can run C on this machine while your app compiles. Add only what you trust.\n", path, version);
    (void)app;
}
void remove_package(const char *folder, const char *app, const char *path) {
    Manifest m = manifest(folder);
    List lines = {0}, needs = {0};
    bool found = false;
    for (size_t i = 0; i < m.lines.length; i++) {
        const char *text = m.lines.at[i];
        if (!strncmp(text, "needs ", 6) && !strncmp(text + 6, path, strlen(path)) && text[6 + strlen(path)] == ' ') found = true;
        else push(&lines, (void *)text);
    }
    for (size_t i = 0; i < m.needs.length; i++)
        if (strcmp(((Need *)m.needs.at[i])->path, path)) push(&needs, m.needs.at[i]);
    if (!found) fail(NULL, "%s needs no %s", m.file, path);
    m.lines = lines, m.needs = needs;
    choose(folder, &m);
    write_manifest(&m);
    printf("removed %s\n", path);
    (void)app;
}
void new_package(const char *folder, const char *app) {
    make_folders(folder);
    if (exists(form("%s/package.txt", folder))) fail(NULL, "%s/package.txt is there already", folder);
    const char *name = app_name(app);
    if (!address_ok(name)) fail(NULL, "%s is not a name for a package", name);
    FILE *file = fopen(form("%s/package.txt", folder), "w");
    if (!file) fail(NULL, "cannot write %s/package.txt", folder);
    fprintf(file, "package %s\n", name);
    fclose(file);
    add_package(folder, app, STARTER);
    const char *main = form("%s/main.def", folder);
    if (!exists(main)) {
        file = fopen(main, "w");
        if (!file) fail(NULL, "cannot write %s", main);
        fputs("use deflang-lib/languages\nuse deflang-lib/console\n\nsay \"Hello world!\"\n", file);
        fclose(file);
    }
}
void list_packages(const char *folder, const char *app) {
    use_packages(folder, app);
    for (size_t i = 1; i < built.length; i++) {
        const Package *package = built.at[i];
        printf("%s\t%s\t%s\n", package->path, *package->version ? package->version : "replaced", package->folder);
    }
}
