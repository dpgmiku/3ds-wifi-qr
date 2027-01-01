#!/bin/sh
# Packages wifi-qr.elf + wifi-qr.smdh (from `make`) as wifi-qr.cia.
# Needs makerom and bannertool on the PATH.
set -e
bannertool makebanner -i meta/banner.png -a meta/silence.wav -o banner.bnr
makerom -f cia -o wifi-qr.cia -elf wifi-qr.elf -rsf meta/app.rsf -icon wifi-qr.smdh -banner banner.bnr \
    -target t -exefslogo -major 0 -minor 8 -micro 0
