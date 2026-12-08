#!/usr/bin/env bash
set -u

if [[ -t 1 && -z "${NO_COLOR:-}" ]]; then
    GREEN=$'\033[32m'
    RED=$'\033[31m'
    YELLOW=$'\033[33m'
    BOLD=$'\033[1m'
    RESET=$'\033[0m'
else
    GREEN="" RED="" YELLOW="" BOLD="" RESET=""
fi

BIN="${1:-./dutop}"
if [[ ! -x "$BIN" ]]; then
    echo "Error: bin '$BIN' does not exist or isn't executable."
    echo "run 'make' first"
    exit 1
fi

PASS=0
FAIL=0
TMPDIR=$(mktemp -d)
trap 'rm -rf "$TMPDIR"' EXIT

# dirs
mkdir -p "$TMPDIR/empty_dir"                      # empty dir
mkdir -p "$TMPDIR/sub/nested"                     # nested dir
mkdir -p "$TMPDIR/.hidden_dir"                    # hidden dir

# files
truncate -s 500   "$TMPDIR/small.bin"             # 500 B    the smallest file
truncate -s 4096  "$TMPDIR/exact4k.bin"           # 4.00 KB  exactly 4kB in size
truncate -s 10240 "$TMPDIR/big.bin"               # 10.00 KB the biggest file
truncate -s 2048  "$TMPDIR/.hidden.bin"           # 2.00 KB  hidden file
truncate -s 1024  "$TMPDIR/.hidden_dir/h.bin"     # 1.00 KB  file in a hidden dir
truncate -s 8192  "$TMPDIR/sub/nested/in.bin"     # 8.00 KB  file in a nested dir
ln -s "$TMPDIR/small.bin" "$TMPDIR/link_to_small" # symlink

# helpers
assert_eq() {
    local name="$1" expected="$2" actual="$3"
    if [[ "$expected" == "$actual" ]]; then
        echo "${GREEN}[PASS]${RESET} $name"
        ((PASS++))
    else
        echo "${RED}[FAIL]${RESET} $name (expected: '$expected', received: '$actual')"
        ((FAIL++))
    fi
}

assert_contains() {
    local name="$1" needle="$2" haystack="$3"
    if grep -Fq -- "$needle" <<< "$haystack"; then
        echo "${GREEN}[PASS]${RESET} $name"
        ((PASS++))
    else
        echo "${RED}[FAIL]${RESET} $name (output does not contain '$needle')"
        echo "  Out:"
        sed 's/^/    /' <<< "$haystack"
        ((FAIL++))
    fi
}

assert_not_contains() {
    local name="$1" needle="$2" haystack="$3"
    if ! grep -Fq -- "$needle" <<< "$haystack"; then
        echo "${GREEN}[PASS]${RESET} $name"
        ((PASS++))
    else
        echo "${RED}[FAIL]${RESET} $name (output shall not contain '$needle')"
        ((FAIL++))
    fi
}

# basic stuff, version, help, silent
echo "====== Basic stuff"
out=$("$BIN" -V 2>&1); rc=$?
assert_eq "Exit code -V" 0 "$rc"
assert_contains "Version print -V" "dutop version" "$out"

out=$("$BIN" -h 2>&1); rc=$?
assert_eq "Exit code -h" 1 "$rc"
assert_contains "Help -h" "Usage:" "$out"

out=$("$BIN" "$TMPDIR/dir_which_does_not_exist" 2>&1); rc=$?
assert_eq "Non-existent dir returns an error" 1 "$rc"
assert_contains "Error message for non-existent dir" "cannot access" "$out"

out=$("$BIN" -s "$TMPDIR/dir_which_does_not_exist" 2>&1); rc=$?
assert_eq "Silent option suppresses error message" "" "$out"

# exclusive -d and -f
echo "====== Exclusive -d and -f"
out=$("$BIN" -d -f "$TMPDIR" 2>&1); rc=$?
assert_eq "Options -d -f shall result in an error" 1 "$rc"
assert_contains "Error message for -d -f" "mutually exclusive" "$out"

# filters -d, -f and -i
echo "====== Filters -d, -f and -i"
out=$("$BIN" -C -f "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -f" 0 "$rc"
assert_contains "-f contains big.bin" "big.bin" "$out"
assert_not_contains "-f does not contain dir sub" " sub" "$out"
assert_not_contains "-f does not contain (null)" "(null)" "$out"

out=$("$BIN" -C -d "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -d" 0 "$rc"
assert_contains "-d contains dir sub" "sub" "$out"
assert_not_contains "-d does not contain big.bin" "big.bin" "$out"

out=$("$BIN" -C -i "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -i" 0 "$rc"
assert_not_contains "-i hides .hidden.bin" ".hidden.bin" "$out"
assert_not_contains "-i hides .hidden_dir" ".hidden_dir" "$out"

echo "====== Limit print by files max size"
out=$("$BIN" -C -f -t 4K "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -t 4K" 0 "$rc"
assert_contains "-t 4K contains exact4k.bin (4096 B)" "exact4k.bin" "$out"
assert_contains "-t 4K contains big.bin (10240 B)" "big.bin" "$out"
assert_not_contains "-t 4K excludes small.bin (500 B)" "small.bin" "$out"
assert_contains "-t 4K TOTAL is the sum of filtered out ones (14.00 KB)" "14.00 KB TOTAL" "$out"

out=$("$BIN" -C -f -t 100M "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -t 100M (for empty result)" 0 "$rc"
assert_contains "-t 100M prints out 0 B TOTAL" "0 B TOTAL" "$out"

for bad in "-5" "abc" "10X" "10KBB" "999999999999999999999T"; do
    out=$("$BIN" -t "$bad" "$TMPDIR" 2>&1); rc=$?
    assert_eq "Invalid input for -t '$bad' returns an error" 1 "$rc"
done

echo "====== Limit print by files amount"
out=$("$BIN" -C -f -i -n 1 "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -n 1" 0 "$rc"
assert_contains "-n 1 prints the largest file" "big.bin" "$out"
assert_contains "-n 1 prints '...and 2 others.'" "...and 2 others." "$out"

echo "====== Type counter (files, dirs and symlinks)"
out=$("$BIN" -C -T "$TMPDIR" 2>&1); rc=$?
assert_eq "Exit code -T" 0 "$rc"
assert_contains "-T contains 'across'" "across " "$out"
assert_contains "-T counts symlinks" "1 symlinks" "$out"

echo "====== Empty dir"
out=$("$BIN" -C "$TMPDIR/empty_dir" 2>&1); rc=$?
assert_eq "Empty dir does not crash" 0 "$rc"
assert_contains "Empty dir has 0 B TOTAL" "0 B TOTAL" "$out"

# colors
echo "====== Colors"
out=$("$BIN" -c -f "$TMPDIR" 2>&1)
assert_contains "-c explicitly demands ANSI colors" $'\033[38;2;' "$out"

out=$("$BIN" -c -C -f "$TMPDIR" 2>&1)
assert_not_contains "-C after -c turns off ANSI colors" $'\033[38;2;' "$out"

echo "====== Bar width"
out=$("$BIN" -C -w 5 -f -n 1 "$TMPDIR" 2>&1)
assert_contains "-w 5 prints [#####]" "[#####]" "$out"

out=$("$BIN" -C -w 1 -f -n 1 "$TMPDIR" 2>&1)
assert_contains "-w 1 prints [#]" "[#]" "$out"

out=$("$BIN" -C -w 0 -f -n 1 "$TMPDIR" 2>&1); rc=$?
assert_eq "-w 0 is invalid" 1 "$rc"

# check if valgrind exists and run test
echo "====== Valgrind"
if command -v valgrind >/dev/null 2>&1; then
    valgrind --leak-check=full --error-exitcode=42 \
        "$BIN" -C -T -t 1K "$TMPDIR" >/dev/null 2>&1
    assert_eq "valgrind (no leaks or invalid read/write)" 0 "$?"
else
    echo "${YELLOW}[SKIP]${RESET} Valgrind is not installed"
fi

echo "----------------------------------------"
if [[ $FAIL -eq 0 ]]; then
    echo "${GREEN}Result: $PASS passed, $FAIL failed${RESET}"
else
    echo "${RED}Result: $PASS passed, $FAIL failed${RESET}"
fi
echo "----------------------------------------"
[[ $FAIL -eq 0 ]]
