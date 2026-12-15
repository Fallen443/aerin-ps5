#!/bin/bash
# Builds the PS5 helper (aerin-ps5.exe) into build/, next to this script, with the DLLs it needs.
# Needs MSYS2 (https://www.msys2.org, in C:\msys64). Run from PowerShell:
#   C:\msys64\usr\bin\bash.exe -lc "'$(cygpath -u 'C:\path\to\ps5\build.sh')'"
# The first time it installs the packages it needs and gets chiaki-ng's source (a fixed version, so builds stay the same).
set -e
export PATH=/mingw64/bin:$PATH
cd "$(dirname "$0")"
# What the tools say goes to build.log; if something fails, its end is shown.
LOG="$PWD/build.log"
: > "$LOG"
trap 'echo "The build failed. The end of build.log:"; tail -n 80 "$LOG"' ERR
CHIAKI_COMMIT=43728af
PACKAGES="git mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-pkgconf mingw-w64-x86_64-openssl mingw-w64-x86_64-opus mingw-w64-x86_64-json-c mingw-w64-x86_64-protobuf mingw-w64-x86_64-python mingw-w64-x86_64-python-protobuf mingw-w64-x86_64-miniupnpc mingw-w64-x86_64-curl mingw-w64-x86_64-speexdsp mingw-w64-x86_64-fftw mingw-w64-x86_64-libevent mingw-w64-x86_64-fast_float"
pacman -S --needed --noconfirm $PACKAGES >> "$LOG" 2>&1

if [ ! -d chiaki-ng ]; then
  git clone -q --recurse-submodules https://github.com/streetpea/chiaki-ng.git chiaki-ng
  (cd chiaki-ng && git checkout -q $CHIAKI_COMMIT && git submodule update -q --init --recursive)
fi
C=chiaki-ng
if [ ! -f $C/build/lib/libchiaki.a ]; then
  cmake -S $C -B $C/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCHIAKI_ENABLE_GUI=OFF -DCHIAKI_ENABLE_CLI=OFF -DCHIAKI_ENABLE_TESTS=OFF \
    -DCHIAKI_ENABLE_FFMPEG_DECODER=OFF -DCHIAKI_ENABLE_STEAMDECK_NATIVE=OFF -DCHIAKI_ENABLE_SETSU=OFF -DCHIAKI_ENABLE_STEAM_SHORTCUT=OFF -DCHIAKI_ENABLE_RUDP=ON >> "$LOG" 2>&1
  # chiaki-ng patches its copy of curl with "git apply", which quietly does nothing when run inside another git checkout (as
  # here, and on GitHub). Patch it from outside any checkout if that happened.
  P=$PWD/$C/build/third-party/curl-patched-source
  if [ -d "$P" ] && ! grep -q CURLSSLOPT_SCHANNEL_AIA "$P/include/curl/curl.h"; then
    (cd "${TMPDIR:-/tmp}" && git apply --unsafe-paths --directory="$P" "$OLDPWD/$C/cmake/curl-schannel-aia.patch") >> "$LOG" 2>&1
    grep -q CURLSSLOPT_SCHANNEL_AIA "$P/include/curl/curl.h"
  fi
  cmake --build $C/build >> "$LOG" 2>&1
fi

mkdir -p build
gcc -O2 -Wall aerin-ps5.c -I$C/lib/include -I$C/build/lib/include -o build/aerin-ps5.exe \
  $C/build/lib/libchiaki.a $C/build/third-party/nanopb/libprotobuf-nanopb.a $C/build/third-party/libjerasure.a $C/build/third-party/libgf_complete.a $C/build/third-party/curl/lib/libcurl.a \
  -lopus -ljson-c -lminiupnpc -levent -lpsl -lidn2 -lnghttp2 -lnghttp3 -lngtcp2 -lngtcp2_crypto_ossl -lssh2 -lzstd -lbrotlidec -lssl -lcrypto \
  -lws2_32 -liphlpapi -lbcrypt -lcrypt32 -lwldap32 -lsecur32 -lz >> "$LOG" 2>&1
# The libraries it uses from MSYS2 go next to it, so it runs without MSYS2.
for dll in $(ldd build/aerin-ps5.exe | grep -io '/mingw64/bin/[^ ]*\.dll'); do cp -u "$dll" build/; done
cp chiaki-ng/COPYING build/LICENSE.txt
printf 'aerin-ps5 is licensed under the GNU Affero General Public License v3 (LICENSE.txt).\r\nIts complete source: https://github.com/Fallen443/aerin-ps5\r\n' > build/SOURCE.txt
echo "built ps5/build/aerin-ps5.exe"
