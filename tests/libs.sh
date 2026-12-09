#!/bin/sh
# Packages: new, add, remove, install and list, with git repositories made here. A copy of
# deflang-lib stands in for github.com/Pedram-A-Keyvani/deflang-lib.
cd "$(dirname "$0")" || exit 1
deflang=$(cd .. && pwd)/deflang
lib=$(cd ../../deflang-lib && pwd)
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
export DEFLANG_PKG="$t/cache" GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid \
    GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid \
    GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0="url.$t/git/.insteadOf" GIT_CONFIG_VALUE_0="https://"
cd "$t" || exit 1
total=0 failed=0
# check NAME TEXT COMMAND...: what the command prints must hold TEXT
check() {
    name=$1 expected=$2
    shift 2
    total=$((total + 1))
    said=$("$@" 2>&1)
    case $said in *"$expected"*) ;; *) failed=$((failed + 1)); printf 'FAILED %s:\n%s\n' "$name" "$said" ;; esac
}
# publish REPOSITORY VERSION: commits what is in it and tags it
publish() { git -C "$1" add -A && git -C "$1" commit -qm "$2" && git -C "$1" tag -f "$2" >/dev/null; }
repo() { mkdir -p "git/$1.git" && git -C "git/$1.git" init -q; }
LIB=github.com/Pedram-A-Keyvani/deflang-lib

mkdir -p "git/github.com/Pedram-A-Keyvani"
cp -r "$lib" "git/$LIB.git" && rm -rf "git/$LIB.git/.git"
git -C "git/$LIB.git" init -q && publish "git/$LIB.git" v0.1.0

repo example.test/base
printf 'package example.test/base\nneeds %s v0.1.0\n' $LIB > git/example.test/base.git/package.txt
printf 'use deflang-lib/languages\n\ndef a side\n    "side"\n' > git/example.test/base.git/side.def
publish git/example.test/base.git v1.0.0

repo example.test/shapes
printf 'package example.test/shapes\nneeds %s v0.1.0\nneeds example.test/base v1.0.0\n' $LIB > git/example.test/shapes.git/package.txt
printf 'use deflang-lib/languages\nuse deflang-lib/joined\nuse base/side\n\ndef a square\n    "square " a side\n' > git/example.test/shapes.git/flat.def
publish git/example.test/shapes.git v1.0.0

check new "$LIB" "$deflang" new app
check new-files "Hello world!" "$deflang" run app
check new-sum "$LIB v0.1.0" cat app/package.sum
printf 'use deflang-lib/languages\nuse deflang-lib/console\nuse shapes/flat\n\nsay a square\n' > app/main.def
check not-listed "is its package in package.txt" "$deflang" run app
check add "example.test/shapes v1.0.0" "$deflang" add app example.test/shapes
check runs "square side" "$deflang" run app
check list "example.test/base	v1.0.0" "$deflang" list app
check sum "example.test/base v1.0.0" cat app/package.sum

# a newer version of a package, asked for by the app: the highest wins
printf 'use deflang-lib/languages\n\ndef a side\n    "edge"\n' > git/example.test/base.git/side.def
sed -i 's/needs example.test\/base v1.0.0//' git/example.test/base.git/package.txt
publish git/example.test/base.git v1.2.0
check newest "example.test/base v1.2.0" "$deflang" add app example.test/base
check newest-runs "square edge" "$deflang" run app
check shapes-same "example.test/shapes	v1.0.0" "$deflang" list app

# everything again, with nothing kept
rm -rf cache
check not-installed "is not installed: run \`deflang install app\`" "$deflang" run app
check install "3 packages" "$deflang" install app
check installed-runs "square edge" "$deflang" run app

# a tag that was moved
rm -rf cache
git -C git/example.test/base.git commit -q --allow-empty -m other && git -C git/example.test/base.git tag -f v1.2.0 >/dev/null
printf 'x\n' > git/example.test/base.git/extra.txt && git -C git/example.test/base.git add -A && git -C git/example.test/base.git commit -q -m more && git -C git/example.test/base.git tag -f v1.2.0 >/dev/null
check moved "its tag was moved" "$deflang" install app
git -C git/example.test/base.git tag -f v1.2.0 HEAD~2 >/dev/null
check back "3 packages" "$deflang" install app

check no-package "git could not reach" "$deflang" add app example.test/nothing
check bad-address "is not a package address" "$deflang" add app "ext::sh -c touch% x"
check bad-version "is not a version" "$deflang" add app example.test/base@main
check old-version "example.test/base v1.0.0" "$deflang" add app example.test/base@v1.0.0
check remove "removed example.test/shapes" "$deflang" remove app example.test/shapes
check removed-gone "there is no library" "$deflang" run app
check sum-shrinks "2" sh -c 'grep -c . app/package.sum || true'
check not-needed "needs no example.test/shapes" "$deflang" remove app example.test/shapes

echo "$total package checks, $failed failed"
[ $failed = 0 ]
