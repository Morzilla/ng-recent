#!/bin/bash
# SPDX-License-Identifier: CC0-1.0
# The texts to translate: read from the source into po/ng-recent.pot, and every po/<language>.po brought up to date with
# them (what was translated is kept).
#   update.sh            after changing texts in the code
#   update.sh ru         the same, and starts the Russian file if there is none
#   update.sh --check    changes nothing: tells how much of each language is translated, and checks the files
set -euo pipefail
NAME=ng-recent
KEYWORDS=(-ktr2:1 -ktr2c:1c,2 -ktr2n:2,3)
cd "$(dirname "$0")/.."
if [ "${1:-}" != --check ]; then
    new=$(mktemp)
    ls src/*.cpp src/*.h | LC_ALL=C sort | xgettext --files-from=- --from-code=UTF-8 --language=C++ --qt -k "${KEYWORDS[@]}" --no-wrap \
        --package-name="$NAME" --msgid-bugs-address="https://github.com/Morzilla/$NAME/issues" --output="$new"
    if ! [ -f "po/$NAME.pot" ] || ! diff -q <(grep -v '^"POT-Creation-Date' "po/$NAME.pot") <(grep -v '^"POT-Creation-Date' "$new") >/dev/null; then
        cp "$new" "po/$NAME.pot" # (a new date alone is no change)
    fi
    rm -f "$new"
    if [ -n "${1:-}" ] && ! [ -f "po/$1.po" ]; then
        msginit --no-translator --no-wrap --locale="$1.UTF-8" --input="po/$NAME.pot" --output-file="po/$1.po" 2>/dev/null
        echo "started po/$1.po"
    fi
fi
for po in po/*.po; do
    [ -f "$po" ] || continue
    [ "${1:-}" = --check ] || msgmerge --quiet --update --backup=none --no-wrap --no-fuzzy-matching "$po" "po/$NAME.pot"
    printf '%s: ' "$po"
    LC_ALL=C msgfmt --check --statistics --output-file=/dev/null "$po" 2>&1
done
