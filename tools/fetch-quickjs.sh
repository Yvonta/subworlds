#!/usr/bin/env bash
# fetch-quickjs.sh - fetches the QuickJS sources into third_party/quickjs.
#
# QuickJS is not ours (Fabrice Bellard, MIT), so it is fetched
# instead of shipped or committed. The script does nothing when
# the files are already there (for example from the zip, which
# does carry them).
#
# Which version: the client is built and tested with the
# 2024-01-13 release. That release exists as a tarball, not as a
# tag in the git repo; in the repo libbf.c was later removed.
# So: try the tag first, and otherwise check out the last commit
# that still has libbf.c (the parent of the removal commit) -
# the same approach maak-live-iso.sh uses, proven there.
#
# Usage:  ./tools/fetch-quickjs.sh
set -eu

cd "$(dirname "$0")/.."
DOEL="third_party/quickjs"

if [ -f "$DOEL/quickjs.c" ] && [ -f "$DOEL/libbf.c" ]; then
    echo "QuickJS is already in $DOEL - nothing to do."
    exit 0
fi

echo "Fetching QuickJS into $DOEL ..."
mkdir -p third_party
rm -rf "$DOEL"
git clone https://github.com/bellard/quickjs.git "$DOEL"

if ! git -C "$DOEL" checkout 2024-01-13 >/dev/null 2>&1; then
    DELCOMMIT=$(git -C "$DOEL" log --diff-filter=D --format=%H -n 1 -- libbf.c 2>/dev/null || true)
    if [ -n "$DELCOMMIT" ]; then
        git -C "$DOEL" checkout "${DELCOMMIT}~1" >/dev/null 2>&1 \
            || { echo "STOP: checking out the QuickJS version with libbf.c failed." >&2; exit 1; }
    else
        echo "STOP: no QuickJS version with libbf.c found in the repo." >&2
        exit 1
    fi
fi

if [ -f "$DOEL/quickjs.c" ] && [ -f "$DOEL/libbf.c" ]; then
    echo "Done: quickjs.c and libbf.c are in $DOEL (version: $(cat "$DOEL/VERSION" 2>/dev/null || echo unknown))."
else
    echo "STOP: the fetch seemed to succeed, but quickjs.c/libbf.c are still missing." >&2
    exit 1
fi
