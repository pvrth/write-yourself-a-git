#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WYAG="$ROOT_DIR/wyag"

if [ ! -x "$WYAG" ]; then
    echo "ERROR: wyag binary not found at $WYAG"
    exit 1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "Running wyag tests in $TMP_DIR"

# 1. init & hash-object & cat-file
REPO="$TMP_DIR/repo"
"$WYAG" init "$REPO"
cd "$REPO"

test -d .wyag/objects
test -d .wyag/refs/heads
test -d .wyag/refs/tags
test "$(cat .wyag/HEAD)" = "ref: refs/heads/master"

# Configure user in .wyag/config
cat >> .wyag/config <<'EOF'
[user]
	name = Parth Test
	email = parth@example.com
EOF

printf "hello world\n" > hello.txt
SHA1_WYAG=$("$WYAG" hash-object -w hello.txt)
SHA1_GIT=$(GIT_DIR=.wyag git hash-object hello.txt)
test "$SHA1_WYAG" = "$SHA1_GIT"
test "$("$WYAG" cat-file -t "$SHA1_WYAG")" = "blob"
test "$("$WYAG" cat-file -s "$SHA1_WYAG")" = "12"
test "$("$WYAG" cat-file -p "$SHA1_WYAG")" = "hello world"

# 2. ignore & check-ignore
cat > .wyagignore <<'EOF'
*.log
build/
!important.log
EOF
echo "ignored" > debug.log
echo "kept" > important.log
mkdir -p build
echo "artifact" > build/out.o

"$WYAG" check-ignore debug.log >/dev/null
"$WYAG" check-ignore build/out.o >/dev/null
if "$WYAG" check-ignore important.log >/dev/null 2>&1; then
    echo "FAIL: important.log should not be ignored"
    exit 1
fi

# 3. add, ls-files, status, commit
mkdir -p sub/nested
echo "nested content" > sub/nested/file.txt
printf "#!/bin/sh\necho hi\n" > script.sh
chmod +x script.sh
ln -s hello.txt link.txt

"$WYAG" add .
LS_OUT=$("$WYAG" ls-files)
echo "$LS_OUT" | grep -q "^hello.txt$"
echo "$LS_OUT" | grep -q "^important.log$"
echo "$LS_OUT" | grep -q "^script.sh$"
echo "$LS_OUT" | grep -q "^sub/nested/file.txt$"
echo "$LS_OUT" | grep -q "^link.txt$"
if echo "$LS_OUT" | grep -q "debug.log\|build/out.o"; then
    echo "FAIL: ignored files were staged"
    exit 1
fi

# Verify index binary compatibility with real git!
GIT_DIR=.wyag GIT_WORK_TREE=. git ls-files --stage | grep -q "100755 .*script.sh"
GIT_DIR=.wyag GIT_WORK_TREE=. git ls-files --stage | grep -q "120000 .*link.txt"

STATUS1=$("$WYAG" status)
echo "$STATUS1" | grep -q "No commits yet"
echo "$STATUS1" | grep -q "new file:.*hello.txt"

"$WYAG" commit -m "Initial commit"
COMMIT1=$("$WYAG" rev-parse HEAD)
GIT_COMMIT1=$(GIT_DIR=.wyag git rev-parse HEAD)
test "$COMMIT1" = "$GIT_COMMIT1"

# Verify real git can fsck & read our commit, tree, and index with zero diffs
GIT_DIR=.wyag git fsck --full --strict
test -z "$(GIT_DIR=.wyag GIT_WORK_TREE=. git status --short --untracked-files=no)"

"$WYAG" status | grep -q "nothing to commit, working tree clean"

# 4. ls-tree & short SHA rev-parse
"$WYAG" ls-tree HEAD | grep -q "040000 tree .*sub"
"$WYAG" ls-tree -r HEAD | grep -q "100644 blob .*sub/nested/file.txt"
SHORT_SHA="${COMMIT1:0:7}"
test "$("$WYAG" rev-parse "$SHORT_SHA")" = "$COMMIT1"

# 5. modify, rm, commit -a
echo "v2" > hello.txt
"$WYAG" status | grep -q "modified:.*hello.txt"
"$WYAG" rm important.log
test ! -f important.log
"$WYAG" commit -a -m "Second commit"
COMMIT2=$("$WYAG" rev-parse HEAD)
test "$COMMIT1" != "$COMMIT2"

# 6. log
LOG_OUT=$("$WYAG" log)
echo "$LOG_OUT" | grep -q "Initial commit"
echo "$LOG_OUT" | grep -q "Second commit"
"$WYAG" log --graphviz | grep -q "digraph wyaglog"

# 7. tag & show-ref
"$WYAG" tag v0.1 "$COMMIT1"
"$WYAG" tag -a v0.2 -m "Release 0.2"
"$WYAG" tag | grep -q "^v0.1$"
"$WYAG" tag | grep -q "^v0.2$"
test "$("$WYAG" rev-parse --wyag-type commit v0.2)" = "$COMMIT2"
"$WYAG" show-ref | grep -q "refs/heads/master"
"$WYAG" show-ref | grep -q "refs/tags/v0.2"

# 8. branch & checkout (in-place branch switch, empty-dir checkout, restore file)
"$WYAG" checkout -b feature "$COMMIT1"
test "$(cat hello.txt)" = "hello world"
test -f important.log
"$WYAG" branch | grep -q "\* feature"

echo "feature change" > feature.txt
"$WYAG" add feature.txt
"$WYAG" commit -m "Feature work"

"$WYAG" checkout master
test ! -f feature.txt
test "$(cat hello.txt)" = "v2"

# Checkout -- file restore
echo "dirty" > hello.txt
"$WYAG" checkout -- hello.txt
test "$(cat hello.txt)" = "v2"

# Checkout into empty directory (wyag.thb.lt style)
EXPORT_DIR="$TMP_DIR/export_dir"
"$WYAG" checkout "$COMMIT1" "$EXPORT_DIR"
test "$(cat "$EXPORT_DIR/hello.txt")" = "hello world"
test -f "$EXPORT_DIR/sub/nested/file.txt"

# Delete branch & tag
"$WYAG" branch -d feature
"$WYAG" tag -d v0.1

echo "ALL WYAG TESTS PASSED!"
