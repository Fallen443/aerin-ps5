# aerin-ps5

The PS5 helper of [Aerin](https://aerin.tech): a small program without a window that lets Aerin play a PS5 over Sony's
Remote Play. It pairs with the console, and while someone plays it passes on the PS5's picture and sound as the PS5 sent
them, and sends controller presses back.

It's built on the engine of [chiaki-ng](https://github.com/streetpea/chiaki-ng) and, like it, licensed under the
[GNU Affero General Public License v3](LICENSE). This repository is its complete source: `aerin-ps5.c`, and `build.sh`,
which gets chiaki-ng at the exact version used and builds everything.

## Building it

On Windows, with [MSYS2](https://www.msys2.org) installed in `C:\msys64`:

```powershell
C:\msys64\usr\bin\bash.exe -lc "/c/path/to/aerin-ps5/build.sh"
```

The first time it installs MSYS2's packages and downloads and builds chiaki-ng (about 10 minutes); after that a build
takes seconds. The result is in `build`: `aerin-ps5.exe` and the DLLs it needs.

## Using it

    aerin-ps5 find <ip>                                       is the PS5 there, and awake?
    aerin-ps5 pair <ip> <account id base64> <code>            pairs with the PS5 (the code is from its Remote Play settings)
    aerin-ps5 stream <ip> <regist key hex> <rp key hex> [720|1080]

`find` and `pair` answer with one line of JSON. `stream` writes packets to stdout: one letter, the length (4 bytes,
little-endian), then the data — `J` JSON about the session, `V` one H.264 picture with start codes, `A` one Opus packet
of sound — and reads lines on stdin: `pad <buttons> <L2> <R2> <left x> <left y> <right x> <right y>`, `idr`, `stop`.

Aerin and this helper aren't made by or connected with Sony Interactive Entertainment. PlayStation, PS5 and Remote Play
are trademarks of Sony Interactive Entertainment.
