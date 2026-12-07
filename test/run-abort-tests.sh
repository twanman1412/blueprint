#!/usr/bin/env bash
# Compiles and runs each test/aborts/*.bp, and checks that the program aborts
# with the message on its `// expect:` line (matched as a whole stderr line).
# An optional `// stdout:` line must appear as a whole line of the output
# printed before the abort.
# Run from the repository root after building: test/run-abort-tests.sh [compiler]
set -u
ulimit -c 0 # no core dumps for the intentional aborts

compiler=${1:-./BluePrint}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

failed=0
for source in test/aborts/*.bp; do
    name=$(basename "$source" .bp)
    expected=$(sed -n 's|^// expect: ||p' "$source")
    expectedStdout=$(sed -n 's|^// stdout: ||p' "$source")

    if ! "$compiler" "$source" --emit-obj "$work/$name.o" --emit-exe "$work/$name" >"$work/$name.log" 2>&1; then
        echo "FAIL $name: does not compile"
        sed 's/^/    /' "$work/$name.log"
        failed=1
        continue
    fi

    # The inner shell reports the abort (to /dev/null) instead of this one;
    # `exit $?` keeps it from exec'ing the program directly.
    bash -c '"$0" >"$1" 2>"$2"; exit $?' "$work/$name" "$work/$name.out" "$work/$name.err" 2>/dev/null
    status=$?
    if [ "$status" -eq 0 ] || ! grep -qxF "$expected" "$work/$name.err"; then
        echo "FAIL $name: expected an abort with '$expected', got exit status $status"
        sed 's/^/    /' "$work/$name.err"
        failed=1
    elif [ -n "$expectedStdout" ] && ! grep -qxF "$expectedStdout" "$work/$name.out"; then
        echo "FAIL $name: expected '$expectedStdout' on stdout before the abort"
        sed 's/^/    /' "$work/$name.out"
        failed=1
    else
        echo "ok   $name"
    fi
done

exit "$failed"
