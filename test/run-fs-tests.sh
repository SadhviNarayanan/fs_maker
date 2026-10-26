#!/usr/bin/env bash
#
# run-fs-tests.sh -- orchestrates the whole-file-system tests (instructions.md 6)
#
# Sequences the four section-6 scenarios against a single freshly-made image.
# The persistence test deliberately spans TWO processes (pwrite then pread) with
# NO image reset in between, so it actually proves data survived on disk.
#
#   1+2) import a host file, export it back, diff the two  (round-trip)
#   3)   pwrite in one process, pread in a fresh process   (persistence)
#   4)   mkdir + lookup + readdir                          (directory)
#
# Run from anywhere:  bash test/run-fs-tests.sh
# Exit status is the number of failed scenarios (0 = all passed).

set -u

# cd to the repo root (this script lives in test/) so config.cfg + sys/ resolve.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 99

DRIVER=bin/test-fs
FAILS=0
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

note() { printf '\n=== %s ===\n' "$*"; }
pass() { printf 'PASS: %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*"; FAILS=$((FAILS + 1)); }

# ---------------------------------------------------------------------------
# build the driver
# ---------------------------------------------------------------------------
note "building test driver"
if ! make test-fs; then
    echo "Could not build $DRIVER (the SVFS implementation must compile first)."
    echo "That is expected until svfs/mobj/namev are complete; aborting."
    exit 98
fi

# ---------------------------------------------------------------------------
# make a fresh file system image with fs-maker (one reset for the whole run)
# ---------------------------------------------------------------------------
note "preparing fresh file system image"
make empty-iso                       # zero out sys/empty-fs.iso
if [ -x bin/fs-maker ]; then
    bin/fs-maker                     # lay down superblock/inodes/root dir
    echo "image initialized by bin/fs-maker"
else
    echo "WARNING: bin/fs-maker not found -- image is blank; mounts will fail."
    echo "         (build fs-maker so it writes the image named in config.cfg)"
fi

# ---------------------------------------------------------------------------
# 6.1 + 6.2  round-trip: host -> FS -> host, then diff
# ---------------------------------------------------------------------------
note "6.1/6.2  host -> FS -> host round-trip"
SRC="$TMP/src.txt"
OUT="$TMP/out.txt"
printf 'hello from the host machine\nline two\n' > "$SRC"
if "$DRIVER" import "$SRC" greeting.txt && \
   "$DRIVER" export greeting.txt "$OUT" && \
   diff -q "$SRC" "$OUT" >/dev/null; then
    pass "round-trip: exported file is byte-identical to the imported host file"
else
    fail "round-trip host->FS->host"
fi

# ---------------------------------------------------------------------------
# 6.3  persistence across runs: write+flush in one process, read in another
#      (NO image reset between the two invocations)
# ---------------------------------------------------------------------------
note "6.3  persistence across separate processes"
SECRET="persisted-payload-$$"
if "$DRIVER" pwrite durable.txt "$SECRET" && \
   "$DRIVER" pread  durable.txt "$SECRET"; then
    pass "data written+flushed by one process was read back by a fresh mount"
else
    fail "persistence across runs"
fi

# ---------------------------------------------------------------------------
# 6.4  directory: mkdir, lookup, readdir shows "." and ".."
# ---------------------------------------------------------------------------
note "6.4  directory create + lookup + readdir"
if "$DRIVER" dirtest subdir; then
    pass "mkdir/lookup/readdir with reserved . and .. entries"
else
    fail "directory test"
fi

# ---------------------------------------------------------------------------
note "summary"
if [ "$FAILS" -eq 0 ]; then
    echo "All whole-FS scenarios passed."
else
    echo "$FAILS scenario(s) failed."
fi
exit "$FAILS"
