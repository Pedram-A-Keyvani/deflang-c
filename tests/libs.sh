#!/bin/sh
# add, install and remove, with repositories made here and a cache of their own
cd "$(dirname "$0")" || exit 1
deflang=$(cd .. && pwd)/deflang
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
export DEFLANG_LIBS="$t/home/libs" GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid \
    GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid
cd "$t" || exit 1
total=0 failed=0
# check NAME EXPECTED-TEXT COMMAND...: the command's output must hold the text
check() {
    name=$1 expected=$2
    shift 2
    total=$((total + 1))
    said=$("$@" 2>&1)
    case $said in *"$expected"*) ;; *) failed=$((failed + 1)); printf 'FAILED %s:\n%s\n' "$name" "$said" ;; esac
}
publish() { git -C "$1" add -A && git -C "$1" commit -qm "$2" && git -C "$1" tag "$2"; }

mkdir -p base shapes/flags app
git -C base init -q; git -C shapes init -q
printf 'use languages\n\ndef a side\n    "side"\n' > base/side.def; publish base v1
printf 'use languages\nuse base\nuse joined\n\ndef a square\n    "square " a side\n' > shapes/flat.def
printf 'flag quiet\n    on define in c\n        (void)self;\n' > shapes/flags/quiet.def
"$deflang" add shapes "$t/base" v1 >/dev/null || exit 1
publish shapes v1

printf 'use shapes\nuse languages\nuse flags\nuse console\n\ndef[quiet, level 2] hi\n    a square\n\nsay hi\n' > app/main.def
check missing "there is no library shapes" "$deflang" run app
check add "added shapes v1" "$deflang" add app "$t/shapes" v1
check listed "shapes $t/shapes v1 " cat app/libs.txt
check runs "square side" "$deflang" run app
printf 'use shapes/flat\nuse console\nsay a square\n' > app/one.def
check one-file "square side" "$deflang" run app/one.def
printf 'use base\nuse console\nsay a side\n' > app/deeper.def
check not-listed "there is no library base" "$deflang" run app/deeper.def
rm -rf home
check not-installed "shapes is not installed: run \`deflang install app\`" "$deflang" run app
check install "2 libraries installed" "$deflang" install app
check runs-again "square side" "$deflang" run app
printf 'use languages\n\ndef a side\n    "edge"\n' > base/side.def; publish base v2
check two-versions "two versions of base" "$deflang" add app "$t/base" v2
check unchanged "1" grep -c . app/libs.txt
check no-version "has no version v9" "$deflang" add app "$t/shapes" v9
check standard-name "deflang-lib has a math already" "$deflang" add app https://example.invalid/math.git
check ext-refused "git could not fetch" "$deflang" add app "ext::sh -c echo% bad% >&2/x"
printf 'shapes x v1 ../../x\n' > app/libs.txt
check bad-line "a line is NAME URL VERSION COMMIT" "$deflang" run app
rm app/libs.txt
"$deflang" add app "$t/shapes" v1 >/dev/null
check remove "removed shapes" "$deflang" remove app shapes
check gone "there is no library shapes" "$deflang" run app

echo "$total library checks, $failed failed"
[ $failed = 0 ]
