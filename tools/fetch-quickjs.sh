#!/usr/bin/env bash
# fetch-quickjs.sh - haalt de QuickJS-bronnen op in third_party/quickjs.
#
# QuickJS is niet van ons (Fabrice Bellard, MIT) en wordt daarom
# opgehaald in plaats van meegeleverd of meegecommit. Het script
# doet niets als de bestanden er al staan (bijvoorbeeld uit de zip,
# waar ze wel in zitten).
#
# Welke versie: de client is gebouwd en getest met de uitgave van
# 2024-01-13. Die uitgave bestaat als tarball, niet als tag in de
# git-repo; in de repo is libbf.c later verwijderd. Daarom: eerst
# de tag proberen, en anders uitchecken op de laatste commit waar
# libbf.c nog in zit (de ouder van de verwijdercommit) - dezelfde
# aanpak als in maak-live-iso.sh, daar bewezen.
#
# Gebruik:  ./tools/fetch-quickjs.sh
set -eu

cd "$(dirname "$0")/.."
DOEL="third_party/quickjs"

if [ -f "$DOEL/quickjs.c" ] && [ -f "$DOEL/libbf.c" ]; then
    echo "QuickJS staat er al in $DOEL - niets te doen."
    exit 0
fi

echo "QuickJS ophalen in $DOEL ..."
mkdir -p third_party
rm -rf "$DOEL"
git clone https://github.com/bellard/quickjs.git "$DOEL"

if ! git -C "$DOEL" checkout 2024-01-13 >/dev/null 2>&1; then
    DELCOMMIT=$(git -C "$DOEL" log --diff-filter=D --format=%H -n 1 -- libbf.c 2>/dev/null || true)
    if [ -n "$DELCOMMIT" ]; then
        git -C "$DOEL" checkout "${DELCOMMIT}~1" >/dev/null 2>&1 \
            || { echo "STOP: uitchecken van de QuickJS-versie met libbf.c mislukt." >&2; exit 1; }
    else
        echo "STOP: geen QuickJS-versie met libbf.c gevonden in de repo." >&2
        exit 1
    fi
fi

if [ -f "$DOEL/quickjs.c" ] && [ -f "$DOEL/libbf.c" ]; then
    echo "Klaar: quickjs.c en libbf.c staan in $DOEL (versie: $(cat "$DOEL/VERSION" 2>/dev/null || echo onbekend))."
else
    echo "STOP: ophalen leek te slagen, maar quickjs.c/libbf.c ontbreken alsnog." >&2
    exit 1
fi
