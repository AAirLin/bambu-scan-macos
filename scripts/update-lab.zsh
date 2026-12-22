#!/bin/zsh
# Update only a previously assembled M5 Lab bundle. Never launch Wine, edit a
# prefix, alter a project or patch executable pages in a running process.
set -eu
umask 077
[[ $# -eq 1 ]] || { echo 'usage: zsh scripts/update-lab.zsh /path/to/Bambu\ Scan\ M5\ Lab.app' >&2;exit 2; }
app=${1:A}
cd ${0:A:h}/..
[[ -d "$app/Contents" && $(plutil -extract CFBundleIdentifier raw -o - "$app/Contents/Info.plist") == local.bambuscan.m5lab ]] || { echo 'Expected a local.bambuscan.m5lab bundle.' >&2;exit 2; }
engine=Contents/MacOS/bambuscan-engine
bridge=Contents/Resources/wine/lib/wine/x86_64-unix/cudart64_12.so
sig=packaging/BambuScan.entitlements
# Windows half of the bridge: optional, built by build-cudart-llvm.zsh or build_all.sh.
pe=Contents/Resources/wine/lib/wine/x86_64-windows/cudart64_12.dll
new_pe=build/wine-dlls/x86_64-windows/cudart64_12.dll
extra=()
if [[ -f $new_pe && -f "$app/$pe" ]];then extra=($pe)
else echo "Keeping the installed cudart64_12.dll; no $new_pe was built." >&2; fi
[[ -f "$app/$bridge" && -f "$app/$engine" ]]
codesign --verify --deep --strict "$app"
if [[ ${SKIP_BUILD:-0} != 1 ]];then zsh scripts/build-metal.zsh; fi
# Stage on the same APFS volume. os.replace below does not modify open inodes.
stage=$(mktemp -d "$app:h/.m5lab-stage.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
copy="$stage/Stage.app"
cp -cR "$app" "$copy"
cp native/engine/bambuscan-engine "$copy/$engine"
cp build/wine-dlls/x86_64-unix/cudart64_12.so "$copy/$bridge"
(( $#extra )) && cp $new_pe "$copy/$pe"
# Display driver: fixes only the known build, refuses anything else. The launcher copies it next to the app.
zink=Contents/Resources/wine/mesa-kk/libgallium_wgl.dll
if [[ -f "$copy/$zink" ]] && python3 tools/fix_zink_idle_batch.py "$copy/$zink";then extra+=($zink)
else echo 'Display driver left unchanged.' >&2; fi
codesign -f -s - --entitlements "$sig" "$copy/$engine"
codesign -f -s - "$copy/$bridge"
codesign -f -s - --entitlements "$sig" "$copy"
codesign --verify --deep --strict "$copy"
python3 - "$copy" "$app" "$engine" "$bridge" $extra <<'PY'
from pathlib import Path
import os,sys,shutil,subprocess
src,dst=map(Path,sys.argv[1:3]); changed=[]
paths=sys.argv[3:]+['Contents/_CodeSignature/CodeResources','Contents/MacOS/BambuScanLauncher']
try:
    for idx,rel in enumerate(paths):
        live=dst/rel
        if not live.is_file() or live.is_symlink() or not live.resolve().is_relative_to(dst):
            raise RuntimeError('unexpected layout: '+rel)
        old=src.parent/f'original-{idx}'
        shutil.copy2(live,old)
        os.replace(src/rel,live)
        changed.append((old,live))
    subprocess.run(['codesign','--verify','--deep','--strict','--verbose=1',str(dst)],check=True)
except BaseException:
    for old,live in reversed(changed): os.replace(old,live)
    raise
PY
echo 'M5 Lab updated. Save any active project and fully quit/relaunch to load the updated runtime.'
