#!/usr/bin/env bash
# fetch_smoo_zip.sh <file>: downloads the online mod's release that runtime/codemod.h pins and checks its SHA-256 (CI)
set -euo pipefail
cd "$(dirname "$0")/.."
# (the preprocessor puts the URL together, as the app does)
pins=$(printf '#include "runtime/codemod.h"\nURL CODEMOD_SMOO_ZIP_URL\nSHA CODEMOD_SMOO_ZIP_SHA256\n' | "${CC:-cc}" -E -P -I. -Iruntime -x c -)
url=$(sed -n 's/^URL //p' <<<"$pins" | tr -d '" ')
sha=$(sed -n 's/^SHA //p' <<<"$pins" | tr -d '" ')
curl -fsSL --proto '=https' --proto-redir '=https' -o "$1" "$url"
if command -v sha256sum >/dev/null; then echo "$sha  $1" | sha256sum -c -; else echo "$sha  $1" | shasum -a 256 -c -; fi
