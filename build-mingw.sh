#!/bin/sh
# Builds MacClone.exe with MinGW-w64 (Linux or MSYS2). Output: build/MacClone.exe
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
OBJ=build/obj
mkdir -p "$OBJ"
FLAGS="-std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-cast-function-type -DNDEBUG"
# One compiler per CPU core: starting all of them at once can run a small build machine out of memory.
JOBS=$(nproc 2>/dev/null || echo 4)
export CXX FLAGS OBJ
ls src/*.cpp | xargs -P "$JOBS" -I{} sh -c '$CXX $FLAGS -c "{}" -o "$OBJ/$(basename "{}" .cpp).o"' || { echo "compile failed"; exit 1; }
$WINDRES -I res res/macclone.rc -O coff -o "$OBJ/res.o"
LIBS="-ld2d1 -ld3d11 -ldxgi -ldcomp -ldwrite -lwindowscodecs -ldwmapi -lshell32 -lole32 -loleaut32 -luuid \
  -lpropsys -lshlwapi -lversion -lwlanapi -liphlpapi -lws2_32 -lbthprops -ldxva2 -lpowrprof -lwbemuuid \
  -lcomctl32 -lpsapi -ltaskschd -lwinhttp -lbcrypt -lsetupapi -lwtsapi32 -luser32 -lgdi32 -ladvapi32"
LINK="-mwindows -municode -static -static-libgcc -static-libstdc++"
NM=${NM:-$(echo "$WINDRES" | sed 's/windres$/nm/')}
STRIP=${STRIP:-$(echo "$WINDRES" | sed 's/windres$/strip/')}
# Crash reports name functions: the exe carries a list of its functions ("rva name", sorted) as
# resource 900. Link once to learn the addresses, then again with the list, and check that the code
# did not move.
syms() { "$NM" -C --defined-only "$1" | python3 tools/symbols.py; }
$CXX -o build/MacClone.full.exe "$OBJ"/*.o $LINK $LIBS
syms build/MacClone.full.exe > "$OBJ/../syms.txt"
printf '900 RCDATA "%s"\n' "$(pwd)/$OBJ/../syms.txt" > "$OBJ/../syms.rc"
$WINDRES "$OBJ/../syms.rc" -O coff -o "$OBJ/../syms-res.o"
$CXX -o build/MacClone.syms.exe "$OBJ"/*.o "$OBJ/../syms-res.o" $LINK $LIBS
syms build/MacClone.syms.exe > "$OBJ/../syms-check.txt"
if ! cmp -s "$OBJ/../syms.txt" "$OBJ/../syms-check.txt"; then echo "symbol list moved the code"; exit 1; fi
"$STRIP" -o build/MacClone.exe build/MacClone.syms.exe
rm -f build/MacClone.full.exe build/MacClone.syms.exe
echo "built build/MacClone.exe"
# The installer: the same program with MacClone.exe embedded as its payload.
ROOT=$(pwd)
sed -e "s#@RES@#$ROOT/res#g" -e "s#@PAYLOAD@#$ROOT/build/MacClone.exe#g" setup/setup.rc.in > "$OBJ/../setup.rc"
$WINDRES "$OBJ/../setup.rc" -O coff -o "$OBJ/../setup-res.o"
$CXX -o build/MacCloneSetup.exe $(ls "$OBJ"/*.o | grep -v '/res.o$') "$OBJ/../setup-res.o" $LINK -s $LIBS
echo "built build/MacCloneSetup.exe"
