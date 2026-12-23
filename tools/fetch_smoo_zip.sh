#!/usr/bin/env bash
# fetch_smoo_zip.sh <file> [100|141]: downloads the online mod's release that runtime/codemod.h pins for that game version
# (1.0.0 when none is named) and checks its size and SHA-256 (CI)
set -euo pipefail
cd "$(dirname "$0")/.."
case "${2:-100}" in 100) p=CODEMOD_SMOO;; 141) p=CODEMOD_SMOO141;; *) echo "game version: 100 or 141"; exit 2;; esac
# (the preprocessor puts the URL together, as the app does)
pins=$(printf '#include "runtime/codemod.h"\nURL %s_ZIP_URL\nSHA %s_ZIP_SHA256\nSIZE %s_ZIP_SIZE\n' $p $p $p | "${CC:-cc}" -E -P -I. -Iruntime -x c -)
url=$(sed -n 's/^URL //p' <<<"$pins" | tr -d '" ')
sha=$(sed -n 's/^SHA //p' <<<"$pins" | tr -d '" ')
size=$(sed -n 's/^SIZE //p' <<<"$pins" | tr -dc '0-9')
curl -fsSL --proto '=https' --proto-redir '=https' -o "$1" "$url"
if command -v sha256sum >/dev/null; then echo "$sha  $1" | sha256sum -c -; else echo "$sha  $1" | shasum -a 256 -c -; fi
[ "$(wc -c < "$1" | tr -dc '0-9')" = "$size" ] || { echo "$1: not the pinned size, $size"; exit 1; }
