# 3DS WiFi QR 0.8.0

Manages Wi-Fi networks on a homebrewed 3DS. Scan the QR code Android shows under "Share", or type a network in.

| Scan the code on your phone | Share a network the same way | Your three connections |
|---|---|---|
| ![Scanning](docs/screenshots/1-scan.png) | ![Sharing a network](docs/screenshots/2-share.png) | ![Home screen](docs/screenshots/3-home.png) |
| **Connect, test or edit** | **Drag to change the order** | **Use only one** |
| ![A connection](docs/screenshots/4-connection.png) | ![Changing the order](docs/screenshots/5-order.png) | ![Only one in use](docs/screenshots/6-only.png) |

The pictures come from the app's own drawing code on a simulated console (`tools/make_screenshots.py`), with made-up networks.

**[Download the latest release](https://github.com/dpgmiku/3ds-wifi-qr/releases/latest)**

**Status:** scanning, saving and connecting work on a real 3DS. The newest features may not have been tried there yet; see the pull requests.

## Build

Push this folder to a GitHub repository and download `wifi-qr.3dsx` from the Actions run, or use Docker:

    docker run --rm -v "$PWD":/src -w /src devkitpro/devkitarm make

Copy `wifi-qr.3dsx` to `/3ds/` on the SD card and start it from the Homebrew Launcher.

**CIA:** the Actions run also builds `wifi-qr.cia`, which puts the app on the HOME Menu. Install it with FBI. To package it
yourself, run `tools/make_cia.sh` after `make`, with `makerom` and `bannertool` on the PATH. Both versions share the same
files on the SD card, so use whichever you like. Title ID: `000400000F9C4E00`.

## Scanning

Hold the 3DS about 25 cm from the phone and move slowly until the code looks sharp. Very close is blurry, because the
camera cannot focus there. Dark-mode codes (white on black) and the dotted style of
Samsung phones, with round corners and a logo, work too. If a code is not read, press SELECT to save what the
camera sees as `/3ds/wifi-qr/camera.bmp`. A readable code in that photo contains the password.

## Choosing a connection

- **Connect now** switches right away and holds while the app is open. Afterwards the 3DS may choose by itself again.
- **Always use this network** moves the others to the SD card, so the 3DS has nothing else to choose. **Use all again** puts them
  back in the same places. Both need a restart.
- **Test connection** tries a connection, measures its signal and then switches back. **Test all 3** under Tools does this for
  every connection, which shows the ones in range. The bars on the home screen are the last measurement; only the connection
  in use is measured all the time.

## Moving everything to another 3DS

**Tools > Share all with another 3DS** puts all networks into one code, or a few if they do not fit. Scan it with this app on
the other 3DS. About six typical networks fit into one code. IP, DNS and proxy settings are not included. A new 3DS first needs
one WPA2 network set up by hand, as described below.

## Before the first run

- Make a NAND backup in GodMode9. The app writes to the system's config save.
- Have one WPA2 network saved that the 3DS already uses.

## How it stays safe

- It writes nothing until it can recompute the checksum and WPA key of a network the console saved itself.
- Before the first change in a session it backs up everything. The five newest automatic backups are kept.
- A network that leaves a slot is written to the SD card, and checked, before the slot is touched.
- Every slot is read back before the change is committed, and undone if it differs.

The 3DS's network service appears to keep its own copy of the connections and to save the one in use over a change when the console
goes down. So before **Restart now** the app goes offline and writes its changes last, and at the next start it checks that
they are still there and offers to repair them. Use **Restart now** rather than the power button after a change.

## Files on the SD card (`/3ds/wifi-qr/`)

- `networks/*.bin`: one network each, raw 0xC00-byte slots, the same format WifiManager uses.
- `backups/*.wqb`: all networks in one file.
- `connection-test.txt`: technical results of connection tests, without names or passwords.
- `aside.bin`: which places the networks set aside by "Always use this network" belong to.
- `intent.bin`: the last change, to check after a restart that the 3DS kept it.
- `template.bin`: a blank network in this console's format.

**These files contain passwords in plain text.**

## Limits

- WPA3-only and 5 GHz networks do not work on a 3DS.
- WEP and WPS networks can be used, moved and backed up, but their name and password cannot be edited.
- Changes need a restart.
- Chinese, Japanese and Korean names work, but show as boxes.

## What is tested

`tests/host.c` runs the real interface and storage code on a PC against a simulated console, including failed writes,
a missing SD card folder, damaged backups and 20,000 random inputs:

    pip install qrcode pillow
    python3 tools/make_test_qr.py "WIFI:S:CafeGuest;T:WPA;P:flatwhite42;;" qr.bin
    python3 tools/make_camera_views.py views
    gcc -fsanitize=address,undefined -D_GNU_SOURCE -Isource -Isource/quirc -Isource/qrcodegen tests/host.c \
        source/app.c source/scan.c source/gfx.c source/font.c source/net.c source/store.c source/quirc/*.c source/qrcodegen/*.c -lm -o host && ./host qr.bin views/*

`source/platform_3ds.c` (camera, keyboard, settings, connection test, restart) only runs on a console and is compile-checked.

## License

[MIT](LICENSE). The bundled parts keep their own licenses: quirc (ISC, `source/quirc/LICENSE`),
Project Nayuki's QR code generator (MIT, in `source/qrcodegen/qrcodegen.h`) and the Inter font
(SIL Open Font License, `source/FONT-LICENSE.txt`).

## Credits

Written from scratch. Format facts from LiquidFenrir's WifiManager and 3dbrew. Bundled: quirc (ISC) and a bitmap of
Inter (OFL). The Makefile is from devkitPro's 3ds-examples.
