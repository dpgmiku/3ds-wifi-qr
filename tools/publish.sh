#!/bin/sh
# Publishes wifi-qr.cia and wifi-qr.3dsx as a GitHub pre-release with a QR code for FBI.
# Usage: publish.sh <tag> <title> <commit>. Needs GH_TOKEN and GH_REPO.
set -e
tag=$1; title=$2; commit=$3
base="https://github.com/$GH_REPO/releases/download/$tag"
mv wifi-qr.cia "wifi-qr-$tag.cia"
mv wifi-qr.3dsx "wifi-qr-$tag.3dsx"
python3 -c 'import sys, qrcode; qrcode.make(sys.argv[1]).save(sys.argv[2])' "$base/wifi-qr-$tag.cia" "install-qr-$tag.png"
cat > notes.md <<EOF
**Not yet tested on a real 3DS.** Make a NAND backup first, and check that your saved networks are listed correctly before you save anything.

Install with FBI: Remote Install, then Scan QR Code. Built from $commit.

![QR code]($base/install-qr-$tag.png)

[CIA]($base/wifi-qr-$tag.cia) · [3DSX]($base/wifi-qr-$tag.3dsx)
EOF
# The release exists already if it was made on GitHub's "new release" page, or for a newer build of the same PR.
gh release view "$tag" > /dev/null 2>&1 || gh release create "$tag" --prerelease --target "$commit" --title "$title" --notes ""
gh release upload "$tag" --clobber "wifi-qr-$tag.cia" "wifi-qr-$tag.3dsx" "install-qr-$tag.png"
gh release edit "$tag" --prerelease --title "$title" --notes-file notes.md
