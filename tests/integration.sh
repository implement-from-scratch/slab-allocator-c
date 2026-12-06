#!/bin/sh
# Integration test: run slab_demo and check what it reports.
# Usage: tests/integration.sh ./slab_demo [wrapper...]
# A wrapper (for example "valgrind --error-exitcode=1") runs the program.
set -u

APP=$1
shift

failures=0
OUT=$(mktemp)
trap 'rm -f "$OUT"' EXIT

# expect DESC TEXT: the last run's output contains TEXT.
expect() {
    if grep -qF -- "$2" "$OUT"; then
        echo "ok:   $1"
    else
        echo "FAIL: $1: no '$2' in:"
        sed 's/^/      /' "$OUT"
        failures=$((failures + 1))
    fi
}

expect_status() {
    if [ "$2" -eq "$3" ]; then
        echo "ok:   $1 exits with $3"
    else
        echo "FAIL: $1 exited with $2, expected $3"
        failures=$((failures + 1))
    fi
}

# The workload: every object comes back, and cleanup returns every slab
# except the one holding the caches themselves.
"$@" "$APP" -n 20000 -r 3 > "$OUT" 2>&1
expect_status "workload" $? 0
sed 's/^/      /' "$OUT"
expect "all objects freed" "objects in use: 0 (60000 allocs, 60000 frees)"
expect "emptied slabs are kept between rounds" "(323 created, 0 released)"
expect "shrink gives them back" "shrink released 323 slab(s)"
expect "kmalloc size classes" "kmalloc: 1 B gets 8 B, 98 B gets 128 B"
expect "only the cache of caches stays mapped" "mapped after cleanup: 16 KiB"

# The debugging checks catch each kind of bug.
"$@" "$APP" -b u > "$OUT" 2>&1
expect_status "use after free" $? 3
expect "poisoning catches a use after free" "detected: write after free in cache 'poisoned'"

"$@" "$APP" -b o > "$OUT" 2>&1
expect_status "overflow" $? 3
expect "the red zone catches an overflow" "detected: buffer overflow (red zone overwritten) in cache 'guarded'"

"$@" "$APP" -b d > "$OUT" 2>&1
expect_status "double free" $? 3
expect "the bitmap catches a double free" "detected: double free in cache 'plain'"

"$@" "$APP" -n 0 > "$OUT" 2>&1
expect_status "bad option" $? 2

if [ "$failures" -ne 0 ]; then
    echo "$failures integration test(s) failed."
    exit 1
fi
echo "All integration tests passed."
