#!/bin/sh
# Publishes wifi-qr.cia and wifi-qr.3dsx on GitHub with a QR code for FBI.
# Tags starting with "v" become normal releases, anything else a pre-release.
# Usage: publish.sh <tag> <title> <commit>. Needs GH_TOKEN and GH_REPO.
set -e
tag=$1; title=$2; commit=$3
name="3ds-wifi-qr-${tag#v}" # 3ds-wifi-qr-0.5.2 or 3ds-wifi-qr-pr-9
qr="install-qr-${tag#v}.png"
base="https://github.com/$GH_REPO/releases/download/$tag"
mv wifi-qr.cia "$name.cia"
mv wifi-qr.3dsx "$name.3dsx"
python3 -c 'import sys, qrcode; qrcode.make(sys.argv[1]).save(sys.argv[2])' "$base/$name.cia" "$qr"

marker="## Install"
shots=""
case "$tag" in
v*)
    kind="--prerelease=false --latest"
    intro="Make a NAND backup before the first use, because the app changes the system's Wi-Fi settings."
    raw="https://raw.githubusercontent.com/$GH_REPO/$commit/docs/screenshots"
    for f in docs/screenshots/*.png; do
        [ -f "$f" ] && shots="$shots<img src=\"$raw/$(basename "$f")\" width=\"270\" alt=\"Screenshot\"> "
    done
    # Keep what was written on GitHub's "new release" page, above our part.
    own=$(gh release view "$tag" --json body --jq .body 2> /dev/null | tr -d '\r' | sed "/^$marker\$/,\$d") || own=""
    ;;
*)
    kind="--prerelease"
    intro="**Test build.** Make a NAND backup first, and check that your saved networks are listed correctly before you save anything."
    own=""
    ;;
esac
{
    [ -z "$own" ] || printf '%s\n\n' "$own"
    cat <<EOF
$marker

$intro

Scan this with FBI (Remote Install, then Scan QR Code):

![QR code]($base/$qr)

Or download the [CIA]($base/$name.cia) for the HOME Menu, or the [3DSX]($base/$name.3dsx) for the Homebrew Launcher.

EOF
    [ -z "$shots" ] || printf '## Screenshots\n\n%s\n\n' "$shots"
    echo "Built from $commit."
} > notes.md
# The release exists already if it was made on GitHub's "new release" page, or for a newer build of the same PR.
gh release view "$tag" > /dev/null 2>&1 || gh release create "$tag" --prerelease --target "$commit" --title "$title" --notes ""
gh release upload "$tag" --clobber "$name.cia" "$name.3dsx" "$qr"
# shellcheck disable=SC2086
gh release edit "$tag" $kind --title "$title" --notes-file notes.md
