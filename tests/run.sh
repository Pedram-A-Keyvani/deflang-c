#!/bin/sh
# Compiles and runs every program in tests/programs and compares what it prints:
# NAME.out on standard output, NAME.err for a program that fails, NAME.in typed in.
cd "$(dirname "$0")/programs" || exit 1
out=$(mktemp) err=$(mktemp)
trap 'rm -f "$out" "$err"' EXIT
total=0 failed=0
for program in *.def; do
    name=${program%.def}
    total=$((total + 1))
    input=/dev/null
    [ -f "$name.in" ] && input=$name.in
    DEFLANG_COUNT_OBJECTS=1 ../../deflang run "$program" <"$input" >"$out" 2>"$err"
    status=$?
    if [ -f "$name.err" ]; then
        [ $status = 1 ] && cmp -s "$err" "$name.err" && { [ ! -f "$name.out" ] || cmp -s "$out" "$name.out"; } && continue
    else
        # nothing on standard error but the count: every object was freed
        [ $status = 0 ] && cmp -s "$out" "$name.out" && [ "$(cat "$err")" = "objects left: 0" ] && continue
    fi
    failed=$((failed + 1))
    echo "FAILED $name (exit $status)"
    head -20 "$out" "$err"
done
echo "$total programs, $failed failed"
[ $failed = 0 ]
