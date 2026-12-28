#!/bin/sh
# How the Brick moves in two versions, side by side: tools/feel.sh <older source folder> [this one]
# Columns: furthest from its place (px), fastest (px/s), stars, dizzy, seconds until it is back.
set -e
old=$1; new=${2:-$(dirname "$0")/..}; out=$(mktemp -d)
for v in old new; do
    eval src=\$$v
    core="$src/main/core"
    scenes=; grep -q 'world_init(world_t \*w, scene_t' "$core/world.h" && scenes=-DFEEL_SCENES
    ${CC:-cc} -O2 -std=gnu11 -ffp-contract=off $scenes -I"$core" -I"$src/main" "$new/host/feel.c" \
        $(ls "$core"/*.c | grep -v -e /link.c -e /link_crypto.c -e /talk.c -e /voice.c) -lm -o "$out/$v"
    "$out/$v" > "$out/$v.txt"
done
paste -d'|' "$out/old.txt" "$out/new.txt" | awk -F'|' '
    BEGIN { printf "| what | old px | px/s | stars | dizzy | back s | new px | px/s | stars | dizzy | back s |\n|---|---|---|---|---|---|---|---|---|---|---|\n" }
    { printf "| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |\n", $1,$2,$3,$4,$5,$6,$8,$9,$10,$11,$12 }'
rm -r "$out"
