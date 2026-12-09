/* Libraries from git repositories: `add`, `install` and `remove`, and where they are kept.
 * An app, and a library that needs others, lists them in its libs.txt, one a line:
 *     NAME URL VERSION COMMIT
 * Each commit is kept once for the machine, in ~/.deflang/libs/NAME@COMMIT (or in the
 * folder DEFLANG_LIBS names). Only the three commands fetch anything; compiling never does. */
#include "deflang.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct { const char *name, *url, *version, *commit, *owner; } Listed;

const char *library_cache(void) {
    const char *set = getenv("DEFLANG_LIBS"), *home = getenv("HOME");
    if (set) return set;
    if (!home) fail(NULL, "there is no HOME folder: set DEFLANG_LIBS");
    return form("%s/.deflang/libs", home);
}
static const char *kept(const Listed *library) { return form("%s/%s@%s", library_cache(), library->name, library->commit); }
static bool there(const char *folder) {
    struct stat found;
    return !stat(folder, &found) && S_ISDIR(found.st_mode);
}

static bool plain_name(const char *name) {
    for (const char *c = name; *c; c++)
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", *c)) return false;
    return *name && *name != '-';
}
static bool commit_name(const char *commit) { return strlen(commit) >= 40 && strspn(commit, "0123456789abcdef") == strlen(commit); }

static List listed_in(const char *folder) {
    List found = {0};
    const char *path = form("%s/libs.txt", folder);
    FILE *file = fopen(path, "r");
    if (!file) return found;
    char *buffer = NULL;
    size_t room = 0;
    for (int number = 1; getline(&buffer, &room, file) >= 0; number++) {
        char *rest, *part[5];
        int parts = 0;
        for (char *one = strtok_r(buffer, " \t\r\n", &rest); one && parts < 5; one = strtok_r(NULL, " \t\r\n", &rest)) part[parts++] = one;
        if (!parts || !strncmp(part[0], "//", 2)) continue;
        if (parts != 4 || !plain_name(part[0]) || part[1][0] == '-' || !commit_name(part[3])) fail(NULL, "%s, line %d: a line is NAME URL VERSION COMMIT", path, number);
        Listed *library = take(sizeof *library);
        *library = (Listed){copy(part[0], strlen(part[0])), copy(part[1], strlen(part[1])), copy(part[2], strlen(part[2])), copy(part[3], strlen(part[3])), folder};
        push(&found, library);
    }
    free(buffer);
    fclose(file);
    return found;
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
        execvp("git", (char *const *)arguments);
        perror("git");
        _exit(127);
    }
    if (said) {
        close(end[1]);
        size_t length = 0;
        ssize_t got;
        while (length + 1 < room && (got = read(end[0], said + length, room - 1 - length)) > 0) length += got;
        said[length] = 0;
        said[strcspn(said, "\n")] = 0;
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
/* a clone of its own in the cache, to be moved in place or thrown away */
static const char *cloned(const char *url) {
    make_folders(library_cache());
    char *folder = (char *)form("%s/.new-XXXXXX", library_cache());
    if (!mkdtemp(folder)) fail(NULL, "cannot make a folder in %s", library_cache());
    const char *clone[] = {"git", "clone", "-q", "--no-checkout", "--", url, folder, NULL};
    if (!git(clone, NULL, 0)) rmdir(folder), fail(NULL, "git could not fetch %s", url);
    return folder;
}
static void thrown_away(const char *folder) {
    const char *remove[] = {"rm", "-rf", "--", folder, NULL};
    pid_t child = fork();
    if (!child) execvp("rm", (char *const *)remove), _exit(127);
    if (child > 0) waitpid(child, NULL, 0);
}
static void keep(const char *clone, const Listed *library) {
    const char *checkout[] = {"git", "-C", clone, "-c", "advice.detachedHead=false", "checkout", "-q", "--detach", library->commit, NULL};
    if (!git(checkout, NULL, 0)) thrown_away(clone), fail(NULL, "%s has no commit %s", library->url, library->commit);
    if (rename(clone, kept(library))) thrown_away(clone);
    if (!there(kept(library))) fail(NULL, "cannot keep %s in %s", library->name, library_cache());
}
static void fetch(const Listed *library) {
    if (there(kept(library))) return;
    printf("fetching %s %s\n", library->name, library->version);
    keep(cloned(library->url), library);
}

/* The libraries an app needs: what it lists, and what those list. One version of each name.
 * `fetching` gets what is missing; otherwise something missing is an error. */
static List needed(const char *app, List first, bool fetching) {
    List all = {0};
    for (size_t i = 0; i < first.length; i++) push(&all, first.at[i]);
    for (size_t i = 0; i < all.length; i++) {
        Listed *library = all.at[i];
        bool again = false;
        for (size_t j = 0; j < i; j++) {
            const Listed *other = all.at[j];
            if (strcmp(other->name, library->name)) continue;
            if (strcmp(other->commit, library->commit))
                fail(NULL, "two versions of %s: %s wants %s, %s wants %s", library->name, other->owner, other->version, library->owner, library->version);
            again = true;
        }
        if (again) continue;
        if (fetching) fetch(library);
        else if (!there(kept(library))) fail(NULL, "%s is not installed: run `deflang install %s`", library->name, app);
        List more = listed_in(kept(library));
        for (size_t m = 0; m < more.length; m++) ((Listed *)more.at[m])->owner = library->name, push(&all, more.at[m]);
    }
    return all;
}

List installed_folders(const char *owner, const char *app) {
    List folders = {0}, listed = listed_in(owner);
    for (size_t i = 0; i < listed.length; i++) {
        const Listed *library = listed.at[i];
        if (!there(kept(library))) fail(NULL, "%s is not installed: run `deflang install %s`", library->name, app);
        Installed *one = take(sizeof *one);
        *one = (Installed){library->name, kept(library)};
        push(&folders, one);
    }
    return folders;
}
void check_installed(const char *folder, const char *app) { needed(app, listed_in(folder), false); }

static void write_list(const char *folder, const List *listed) {
    const char *path = form("%s/libs.txt", folder);
    if (!listed->length) { unlink(path); return; }
    FILE *file = fopen(path, "w");
    if (!file) fail(NULL, "cannot write %s", path);
    for (size_t i = 0; i < listed->length; i++) {
        const Listed *library = listed->at[i];
        fprintf(file, "%s %s %s %s\n", library->name, library->url, library->version, library->commit);
    }
    if (fclose(file)) fail(NULL, "cannot write %s", path);
}

void install_libraries(const char *folder, const char *app) {
    List all = needed(app, listed_in(folder), true);
    printf("%zu librar%s installed\n", all.length, all.length == 1 ? "y" : "ies");
}

void add_library(const char *folder, const char *app, const char *url, const char *version, const char *libraries) {
    /* the name is the repository's: .../shapes.git is `shapes` */
    size_t length = strlen(url);
    while (length && url[length - 1] == '/') length--;
    if (length > 4 && !strncmp(url + length - 4, ".git", 4)) length -= 4;
    size_t from = length;
    while (from && url[from - 1] != '/' && url[from - 1] != ':') from--;
    const char *name = copy(url + from, length - from);
    if (!plain_name(name) || url[0] == '-') fail(NULL, "cannot take a library's name from %s", url);
    if (version && (version[0] == '-' || strpbrk(version, " \t\n"))) fail(NULL, "%s is not a version", version);
    if (!access(form("%s/%s.def", libraries, name), F_OK) || there(form("%s/%s", libraries, name))) fail(NULL, "deflang-lib has a %s already", name);
    struct stat found;
    char here[4096];
    if (!stat(url, &found)) { /* a folder on this machine is kept by its full path */
        if (!realpath(url, here) || strpbrk(here, " \t")) fail(NULL, "cannot list %s", url);
        url = copy(here, strlen(here));
    }
    const char *clone = cloned(url);
    char commit[128] = "";
    const char *wanted = version ? version : "HEAD";
    /* a branch other than the first is only known as origin/NAME */
    const char *tried[] = {form("%s^{commit}", wanted), form("origin/%s^{commit}", wanted)};
    bool resolved = false;
    for (int i = 0; i < 2 && !resolved; i++) {
        const char *ask[] = {"git", "-C", clone, "rev-parse", "--verify", "-q", tried[i], NULL};
        resolved = git(ask, commit, sizeof commit) && commit_name(commit);
    }
    if (!resolved) thrown_away(clone), fail(NULL, "%s has no version %s", url, wanted);
    Listed *library = take(sizeof *library);
    *library = (Listed){name, url, wanted, copy(commit, strlen(commit)), app};
    if (there(kept(library))) thrown_away(clone);
    else keep(clone, library);
    List listed = listed_in(folder), next = {0};
    for (size_t i = 0; i < listed.length; i++)
        if (strcmp(((Listed *)listed.at[i])->name, name)) push(&next, listed.at[i]);
    push(&next, library);
    needed(app, next, true); /* a clash of versions leaves libs.txt as it was */
    write_list(folder, &next);
    printf("added %s %s (%.7s)\nNote: a library can run C on this machine while your app compiles. Add only what you trust.\n", name, wanted, library->commit);
}

void remove_library(const char *folder, const char *name) {
    List listed = listed_in(folder), next = {0};
    for (size_t i = 0; i < listed.length; i++)
        if (strcmp(((Listed *)listed.at[i])->name, name)) push(&next, listed.at[i]);
    if (next.length == listed.length) fail(NULL, "%s/libs.txt lists no %s", folder, name);
    write_list(folder, &next);
    printf("removed %s\n", name);
}
