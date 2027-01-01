#!/bin/zsh
# package.sh: makes "SimCity 2000.app" from build/sc2k and your game files in game/
set -e; cd ${0:a:h}; A="build/app/SimCity 2000.app"; rm -rf build/app; mkdir -p $A/Contents/{MacOS,Resources,Frameworks}
cp build/sc2k "$A/Contents/MacOS/SimCity 2000"; cp -R game LICENSES $A/Contents/Resources/; chmod -R u+w $A/Contents/Resources
.venv/bin/python icon.py game/SIMCITY.EXE build/app/icon.iconset; iconutil -c icns -o $A/Contents/Resources/icon.icns build/app/icon.iconset; rm -r build/app/icon.iconset
fix() { local d n s; for d in $(otool -L $1 | awk 'NR>1&&/homebrew|@rpath|@loader_path/{print $1}'); do n=${d:t}; [[ $n == ${1:t} ]] && continue
  if [[ ! -e $A/Contents/Frameworks/$n ]]; then s=$d; [[ -e $s ]] || s=/opt/homebrew/lib/$n; cp -L $s $A/Contents/Frameworks/$n; chmod u+w $A/Contents/Frameworks/$n; install_name_tool -id @rpath/$n $A/Contents/Frameworks/$n 2>/dev/null; fix $A/Contents/Frameworks/$n; fi
  install_name_tool -change $d @rpath/$n $1 2>/dev/null; done }
fix "$A/Contents/MacOS/SimCity 2000"; install_name_tool -add_rpath @executable_path/../Frameworks "$A/Contents/MacOS/SimCity 2000" 2>/dev/null
cat > $A/Contents/Info.plist <<P
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleExecutable</key><string>SimCity 2000</string><key>CFBundleName</key><string>SimCity 2000</string><key>CFBundleIdentifier</key><string>local.simcity2000</string>
<key>CFBundleIconFile</key><string>icon</string><key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>1.0</string><key>CFBundleVersion</key><string>1</string>
<key>NSHighResolutionCapable</key><true/><key>LSApplicationCategoryType</key><string>public.app-category.simulation-games</string></dict></plist>
P
for f in $A/Contents/Frameworks/*.dylib $A; do codesign --force -s - $f 2>/dev/null; done; codesign --verify --deep --strict $A; echo "made $A"; du -sh $A | cut -f1
