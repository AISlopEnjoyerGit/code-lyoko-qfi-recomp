#!/usr/bin/env bash
# packaging/ci/unix.sh VERSION OWNER/NAME [DOL] - Linux or macOS: translate, configure, compile, package. Without DOL, with the
# stand-in of test_program.py: what the package takes from the build is the same, since nothing translated goes into it.
# Then, without DOL, the package is tried: it makes the stand-in's game as a player would, and starts it.
set -euo pipefail
cd "$(dirname "$0")/../.."
VERSION=$1 REPO=$2 DOL=${3:-}
PROJECT=projects/lyoko-rlkpfk/recomp.yml
THREADS=$( (nproc || sysctl -n hw.ncpu) 2>/dev/null | head -1)
CLI=translator/src/Translator.Cli
export DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1

cp "$PROJECT" recomp.original.yml
trap 'mv -f recomp.original.yml "$PROJECT"' EXIT
sha() { python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$1"; }
mkdir -p game-lyoko/sys
if [ -n "$DOL" ]; then
  cp "$DOL" game-lyoko/sys/main.dol
else
  python3 packaging/ci/test_program.py stand-in
  cp stand-in/sys/main.dol game-lyoko/sys/main.dol
  python3 - "$PROJECT" "$(sha stand-in/sys/main.dol)" <<'EOF'
import re, sys
text = open(sys.argv[1], encoding='utf8').read()
open(sys.argv[1], 'w', encoding='utf8').write(re.sub(r'(sha256:\s*)[0-9a-f]{64}', r'\g<1>' + sys.argv[2], text))
EOF
fi

echo "::group::translate"
dotnet build $CLI/Translator.Cli.csproj -c Release -v q --nologo
t() { dotnet $CLI/bin/Release/net8.0/Translator.Cli.dll "$@"; }
rm -rf generated
t translate-recursive 0x8000403C --project $PROJECT --outdir generated/functions --output-metadata generated/base_translation_output.json \
  --production-source-bundle generated/base_translation_sources.bin --no-function-files --prune-stale --threads "$THREADS"
t generate-data-init --project $PROJECT
t emit-build-shards --project $PROJECT --base-metadata generated/base_translation_output.json --base-functions-dir generated/functions \
  --native-source-dir runtime/src --out generated/build_shards
echo "::endgroup::"

echo "::group::configure"
if [ "$(uname)" = Darwin ]; then
  BUILD=build-macos
  OWN=(-DCMAKE_OSX_ARCHITECTURES="$(uname -m)" -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ -DSDL_HIDAPI_LIBUSB=OFF)
else
  BUILD=build-linux
  mkdir -p $BUILD
  clang -O2 -c packaging/linux/glibc_compat.c -o $BUILD/glibc_compat.o
  OWN=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -static-libstdc++ -static-libgcc $PWD/$BUILD/glibc_compat.o")
fi
FLAGS="-ffile-prefix-map=$(dirname "$PWD")/=/lyoko/"
cmake -S runtime -B $BUILD -G Ninja -DCMAKE_BUILD_TYPE=Release "${OWN[@]}" "-DCMAKE_C_FLAGS=$FLAGS" "-DCMAKE_CXX_FLAGS=$FLAGS" \
  -DMKW_AURORA_DIR="$PWD/aurora-main" -DMKW_BUILD_PRODUCTS=ON -DMKW_BUILD_PLATFORM_TESTS=OFF -DMKW_SETUP_VERSION=lyoko -DMKW_USE_PREBUILT_RUNTIME=OFF \
  -DMKW_NATIVE_PREBUILT_DIR= -DMKW_TRANSLATED_SHARD_MANIFEST="$PWD/generated/build_shards/shards.cmake" -DBUILD_SHARED_LIBS=OFF \
  -DAURORA_SDL3_PROVIDER=vendor -DAURORA_SDL3_LINKAGE=static -DSDL_INSTALL=OFF -DCMAKE_DISABLE_FIND_PACKAGE_absl=ON -DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_Freetype=ON -DFT_DISABLE_BZIP2=ON -DUSE_STATIC_MBEDTLS_LIBRARY=ON -DUSE_SHARED_MBEDTLS_LIBRARY=OFF
echo "::endgroup::"

ninja -k 0 -C $BUILD WiiCompiled

mv -f recomp.original.yml "$PROJECT"; cp "$PROJECT" recomp.original.yml
[ -n "$DOL" ] || rm game-lyoko/sys/main.dol # package.py looks for pieces of it: there are none of the game's here
OUT=${OUT:-dist}
python3 packaging/package_unix.py --version "$VERSION" --repo "$REPO" --build $BUILD --out "$OUT"
[ -n "$DOL" ] && exit 0

# --- as a player, with the stand-in
echo "::group::try"
rm -rf "$OUT/try"; mkdir -p "$OUT/try"
if [ "$(uname)" = Darwin ]; then
  (cd "$OUT/try" && ditto -x -k ../CodeLyokoQFI-*-macos-*.zip .)
  APP="$(find "$PWD/$OUT/try" -maxdepth 3 -name '*.app' | head -1)"; KIT="$APP/Contents/Resources/kit"; PROGRAM="$APP/Contents/MacOS/CodeLyoko"
else
  (cd "$OUT/try" && ../CodeLyokoQFI-*.AppImage --appimage-extract >/dev/null)
  KIT="$OUT/try/squashfs-root/usr/bin/kit"; PROGRAM="$OUT/try/squashfs-root/AppRun"
fi
OLD=$(sed -n 's/.*sha256: *\([0-9a-f]\{64\}\).*/\1/p' $PROJECT) NEW=$(sha stand-in/sys/main.dol)
for f in "$KIT/kit.json" "$KIT/port/$PROJECT"; do
  python3 -c 'import sys; p,a,b=sys.argv[1:]; s=open(p,encoding="utf8").read(); assert a in s; open(p,"w",encoding="utf8").write(s.replace(a,b))' "$f" "$OLD" "$NEW"
done
[ "$(uname)" = Darwin ] && codesign --force --deep --sign - "$APP"
"$KIT/nodtool" --version
[ "$(uname)" = Darwin ] && codesign --verify --deep --strict "$APP"
DATA="$PWD/$OUT/try/data"
"$PROGRAM" --prepare "--game=$PWD/stand-in" "--data=$DATA"
ls -la "$DATA/Game"
# only what every system has
if [ "$(uname)" = Darwin ]; then
  otool -L "$DATA/Game/CodeLyokoQFI"
  ! otool -L "$DATA/Game/CodeLyokoQFI" | tail -n +2 | grep -v '^[[:space:]]*/usr/lib/\|^[[:space:]]*/System/'
else
  readelf -d "$DATA/Game/CodeLyokoQFI" | grep NEEDED
  ! readelf -d "$DATA/Game/CodeLyokoQFI" | grep NEEDED | grep -v 'libm.so.6\|libc.so.6\|ld-linux'
fi
echo "::endgroup::"
