#!/bin/sh
# Compiles and runs every program in tests/programs and compares what it prints:
# NAME.out on standard output, NAME.err for a program that fails, NAME.in typed in,
# NAME.c lines that the C written for it must contain, NAME.words what `words` lists for it,
# NAME.read how `read` says its lines are read, NAME.check what `check` finds.
cd "$(dirname "$0")/programs" || exit 1
export DEFLANG_TEST_VALUE="hello from the environment"
unset DEFLANG_TEST_MISSING
out=$(mktemp) err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
total=0 failed=0
for program in *.def; do
    name=${program%.def}
    total=$((total + 1))
    input=/dev/null
    [ -f "$name.in" ] && input=$name.in
    if [ -f "$name.words" ] && ! ../../deflang words "$program" | cmp -s - "$name.words"; then
        failed=$((failed + 1))
        echo "FAILED $name: words lists something else"
        continue
    fi
    if [ -f "$name.read" ] && ! ../../deflang read "$program" | cmp -s - "$name.read"; then
        failed=$((failed + 1))
        echo "FAILED $name: read says something else"
        continue
    fi
    if [ -f "$name.check" ] && ! ../../deflang check "$program" | cmp -s - "$name.check"; then
        failed=$((failed + 1))
        echo "FAILED $name: check says something else"
        continue
    fi
    DEFLANG_COUNT_OBJECTS=1 ../../deflang run "$program" <"$input" >"$out" 2>"$err"
    status=$?
    if [ -f "$name.err" ]; then
        [ $status = 1 ] && cmp -s "$err" "$name.err" && { [ ! -f "$name.out" ] || cmp -s "$out" "$name.out"; } && continue
    else
        # nothing on standard error but the count: every object was freed
        [ $status = 0 ] && cmp -s "$out" "$name.out" && [ "$(cat "$err")" = "objects left: 0" ] && {
            [ ! -f "$name.c" ] && continue
            ../../deflang c "$program" >"$out" 2>"$err"
            missing=0
            while IFS= read -r line; do grep -qF -- "$line" "$out" || { echo "$name: the C has no: $line"; missing=1; }; done <"$name.c"
            : >"$out"
            [ $missing = 0 ] && continue
        }
    fi
    failed=$((failed + 1))
    echo "FAILED $name (exit $status)"
    head -20 "$out" "$err"
done
# an app in a folder: a file below it uses a library at its top
total=$((total + 1))
[ "$(../../deflang run app 2>&1)" = top ] && ../../deflang read app/parts/part.def >/dev/null 2>&1 || { failed=$((failed + 1)); echo "FAILED app: a file below the app's top does not see it"; }
echo "$total programs, $failed failed"
[ $failed = 0 ]
