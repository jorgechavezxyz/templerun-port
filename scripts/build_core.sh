#!/bin/bash
# Maintainers only: recompile the game program after changing psp/ and refresh prebuilt/DATA.PSP + PARAM.SFO (the apps ship
# these; users never compile). Needs pspdev: on Windows run it in WSL, e.g.
#   wsl -d Ubuntu -u root -e bash scripts/build_core.sh
set -e
[ -f /etc/profile.d/pspdev.sh ] && . /etc/profile.d/pspdev.sh
export PSPDEV="${PSPDEV:-/usr/local/pspdev}"; export PATH="$PSPDEV/bin:$PATH"
cd "$(dirname "$0")/.."
( cd psp/runner && make clean >/dev/null && make RELEASE=1 PSP_EBOOT_ICON=NULL PSP_EBOOT_PIC1=NULL >/dev/null )
python3 - <<'PY'
import sys; sys.path.insert(0, "kit"); import pbp
p = pbp.split(open("psp/runner/EBOOT.PBP", "rb").read())
open("prebuilt/DATA.PSP", "wb").write(p["DATA.PSP"]); open("prebuilt/PARAM.SFO", "wb").write(p["PARAM.SFO"])
print("prebuilt/DATA.PSP", len(p["DATA.PSP"]), "bytes")
PY
( cd psp/runner && make clean >/dev/null )
