#!/usr/bin/env bash
# Puts 7-Zip for Linux into bin/, for a Deck (x86_64) and for DroidDeck on ARM
# (aarch64). It unpacks 7z and RAR trainers where the system's libarchive or 7z
# cannot, solid RAR above all. The files are the ones 7-Zip's author publishes.
# CI runs this; without it the plugin falls back to the system's 7z and libarchive.
# To update: change the version and both checksums. OUT names another folder.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${OUT:-bin}"
version=26.07
stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT
mkdir -p "$out"
fetch() { # their name for the machine, Linux's name, checksum
  curl -fsSL --retry 3 -o "$stage/$1.tar.xz" \
    "https://github.com/ip7z/7zip/releases/download/$version/7z${version/./}-linux-$1.tar.xz"
  echo "$3  $stage/$1.tar.xz" | sha256sum -c --quiet
  tar -xJf "$stage/$1.tar.xz" -C "$stage" 7zz License.txt
  install -m 755 "$stage/7zz" "$out/7zz-$2"
}
fetch x64 x86_64 727abe35ce156da6eb45c369467e2d10ca22939b647fe5c011745d9556a55615
fetch arm64 aarch64 0258c6db458e72ea7bdcf7537f5ea7a0668b6427dd87858aebec715a31d6149b
install -m 644 "$stage/License.txt" "$out/7zz-LICENSE.txt"
echo "Put 7-Zip $version in $out"
