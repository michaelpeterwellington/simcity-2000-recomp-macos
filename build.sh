#!/bin/zsh
# build.sh <SimCity 2000 Special Edition .iso, or a folder holding its Windows 95 SIMCITY.EXE>
# Makes "build/app/SimCity 2000.app" from your own copy of the game.
set -e; cd ${0:a:h}; die() { print -u2 -- "$1"; exit 1; }
SHA=f7a51b6244328bddcc85c2db4d205716b504eb9b6cc51b2f1556adaece96e5bb
[[ $(uname -sm) == "Darwin arm64" ]] || die "This needs a Mac with Apple silicon."
xcode-select -p >/dev/null 2>&1 || die "Install Apple's command line tools first: xcode-select --install"
[[ -e /opt/homebrew/opt/sdl3 && -e /opt/homebrew/opt/freetype ]] || die "Install two libraries first: brew install sdl3 freetype"

if [[ ! -e game/SIMCITY.EXE ]]; then
  [[ -n $1 && -e $1 ]] || die "usage: ./build.sh <your SimCity 2000 Special Edition .iso, or its WIN95/SC2K folder>"
  mkdir -p build/disc; from=$1
  if [[ -f $1 ]]; then print "reading the disc"; hdiutil attach -quiet -readonly -nobrowse -mountpoint $PWD/build/disc $1 2>/dev/null || die "That file can't be opened as a disc image."; trap 'hdiutil detach -quiet build/disc 2>/dev/null' EXIT; from=build/disc; fi
  exe=""; for f in $(find $from -iname simcity.exe | tr ' ' '\1'); do f=${f//$'\1'/ }; [[ $(shasum -a 256 $f | cut -c1-64) == $SHA ]] && exe=$f; done
  [[ -n $exe ]] || die "No supported SIMCITY.EXE there. It has to be the 1996 Special Edition for Windows 95 (SHA-256 $SHA)."
  rm -rf build/game.part; cp -R ${exe:h} build/game.part; chmod -R u+w build/game.part; mv build/game.part game
fi

get() { [[ -d upstream/$1/.git ]] || git clone -q $2 upstream/$1; git -C upstream/$1 checkout -q $3; }
print "getting the recompiler"; mkdir -p upstream build
get pcrecomp    https://github.com/sp00nznet/pcrecomp    5764210f5dc9f1aecf0f77976b15338c7b65a335
get simcity2000 https://github.com/sp00nznet/simcity2000 0a4ee654e0363b6871b3d666c0ebc72358446261
[[ -x .venv/bin/python ]] || python3 -m venv .venv
.venv/bin/python -c 'import capstone, pefile' 2>/dev/null || .venv/bin/python -m pip install -q --disable-pip-version-check capstone==5.0.9 pefile==2024.8.26

[[ -e build/d32_funcs.json ]] || { print "finding the game's functions"; .venv/bin/python upstream/pcrecomp/tools/disasm/disasm32.py game/SIMCITY.EXE --full --output build/part.json > build/disasm.txt; mv build/part.json build/d32_funcs.json; }
print "translating the game to C"; make lift > build/lift.txt 2>&1 || { tail -20 build/lift.txt; exit 1; }
print "compiling"; make -j$(sysctl -n hw.ncpu) > build/log.txt 2>&1 || { grep -m5 error build/log.txt; exit 1; }
./package.sh; print "Done. Drag build/app/SimCity 2000.app to Applications."
