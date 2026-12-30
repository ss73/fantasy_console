#!/bin/bash
# Regenerates the hardware assets from these scripts.
#
#   scripts/build.sh            footprints, symbol library, schematic (+ ERC), wiring diagram
#   scripts/build.sh board      also places, autoroutes and checks the PCB, then renders it
#   scripts/build.sh fab        only writes the order package for the current board to hardware/fab/
#   scripts/build.sh case       only rewrites the 3D models and the board's STEP file for the case (hardware/case/)
#
# Needs KiCad 10 (KICAD_APP, default ~/Applications/KiCad/KiCad.app) and, for "board", Java 17+ and
# Freerouting 1.9 (FREEROUTING, path to freerouting-1.9.0.jar). Work files go to hardware/build/.
# Freerouting's result varies from run to run: if the design rules check reports unconnected items or
# errors, run "board" again or nudge a part in place_pcb.py.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
PRJ="$HERE/../console-pcb"
BUILD="$HERE/../build"
KICAD_APP="${KICAD_APP:-$HOME/Applications/KiCad/KiCad.app}"
KC="$KICAD_APP/Contents/MacOS/kicad-cli"
KPY="$KICAD_APP/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
export KICAD_SHARE="${KICAD_SHARE:-$KICAD_APP/Contents/SharedSupport}"
mkdir -p "$BUILD"

export_case() {
    # the assembled board, VRML models replaced by their STEP twins; zipped (about 12 MB unzipped)
    "$KC" pcb export step --subst-models --force -o "$BUILD/console-board.step" "$PRJ/console.kicad_pcb" 2>&1 \
        | grep -E "created|rror" || true
    rm -f "$HERE/../case/console-board.step.zip"
    ( cd "$BUILD" && zip -q -X -9 "$HERE/../case/console-board.step.zip" console-board.step )
    echo "wrote case/console-board.step.zip"
}

if [ "${1:-}" = "case" ]; then
    echo "== models and the board's STEP file"
    python3 "$HERE/model_snes_socket.py" "$PRJ/console.3dshapes/SNES_Controller_Socket_RightAngle.wrl"
    python3 "$HERE/model_picos.py" "$PRJ/console.3dshapes"
    export_case
    exit 0
fi

if [ "${1:-}" = "fab" ]; then
    echo "== order package"
    python3 "$HERE/fab.py" "$KC" "$PRJ" "$HERE/../fab"
    exit 0
fi

echo "== footprints and symbols"
for s in fp_snes_vertical fp_snes_right_angle fp_pico_dvi_sock fp_pico_2_w fp_microsd_tf01a; do
    python3 "$HERE/$s.py" "$PRJ/console.pretty"
done
python3 "$HERE/gen_symlib.py" "$PRJ/console.kicad_sym"
python3 "$HERE/fp_smd_parts.py" "$PRJ/console.pretty"
python3 "$HERE/model_snes_socket.py" "$PRJ/console.3dshapes/SNES_Controller_Socket_RightAngle.wrl"
python3 "$HERE/model_picos.py" "$PRJ/console.3dshapes"

echo "== schematic"
python3 "$HERE/gen_kicad.py" "$PRJ" | tail -1
"$KC" sch upgrade "$PRJ/console.kicad_sch" > /dev/null 2>&1 || true
"$KC" sch erc --severity-all -o "$BUILD/erc.rpt" "$PRJ/console.kicad_sch" | grep Found
"$KC" sch export netlist --format kicadsexpr -o "$BUILD/console.net" "$PRJ/console.kicad_sch" > /dev/null

echo "== wiring diagram"
python3 "$HERE/gen_wiring_svg.py" "$HERE/../../schematic.svg"

[ "${1:-}" = "board" ] || exit 0

echo "== placement"
cp "$PRJ/console.kicad_pro" "$BUILD/console.kicad_pro"
"$KPY" "$HERE/place_pcb.py" "$BUILD/console.net" "$BUILD/console.kicad_pcb" "$PRJ" | grep saved
"$KPY" "$HERE/refresh_models.py" "$BUILD/console.kicad_pcb" "$PRJ/console.pretty" | grep updated
cp "$BUILD/console.kicad_pcb" "$BUILD/placed.kicad_pcb"

echo "== routing"
"$KPY" "$HERE/route_pcb.py" rules "$BUILD/console.kicad_pcb" "$BUILD/console.dsn" | grep -E "fanout|export"
rm -f "$BUILD/console.ses"
( cd "$BUILD" && java -jar "${FREEROUTING:?set FREEROUTING to freerouting-1.9.0.jar}" \
      -de console.dsn -do console.ses -mp 60 -inc Ground -da > freerouting.log 2>&1 & )
# Freerouting runs with its window open; wait for the optimizer to finish, then close it
for _ in $(seq 1 120); do
    sleep 5
    grep -q "Route optimization was completed" "$BUILD/freerouting.log" && break
done
sleep 2
pkill -f freerouting-1.9.0.jar || true
"$KPY" "$HERE/route_pcb.py" finish "$BUILD/console.kicad_pcb" "$BUILD/console.ses" | grep -E "stitching|island|saved"

echo "== checks"
# the project's footprint library, so the check can compare footprints against it
sed "s|\${KIPRJMOD}|$PRJ|" "$PRJ/fp-lib-table" > "$BUILD/fp-lib-table"
"$KC" pcb drc -o "$BUILD/drc.rpt" "$BUILD/console.kicad_pcb" | grep Found
"$KPY" "$HERE/gndgroups.py" "$BUILD/console.kicad_pcb" 2>/dev/null | grep isolated || echo "no isolated ground islands"

echo "== copying the board into the project and rendering"
cp "$BUILD/console.kicad_pcb" "$PRJ/console.kicad_pcb"
python3 -c "
import json, sys
src = json.load(open(sys.argv[1])); d = json.load(open(sys.argv[2]))
d['net_settings'] = src['net_settings']
if 'board' in src: d['board'] = src['board']
f = open(sys.argv[2], 'w'); json.dump(d, f, indent=2); f.write('\n')
" "$BUILD/console.kicad_pro" "$PRJ/console.kicad_pro"
"$KC" pcb render --side top --width 2000 --height 2000 --quality high -o "$PRJ/render-top.png" "$PRJ/console.kicad_pcb" > /dev/null 2>&1
"$KC" pcb render --side top --width 2400 --height 1800 --quality high --rotate '-40,0,-20' \
    -o "$PRJ/render-angle.png" "$PRJ/console.kicad_pcb" > /dev/null 2>&1
"$KC" pcb render --side top --width 2400 --height 1600 --quality high --rotate '-62,0,75' --zoom 1.3 \
    -o "$PRJ/render-ports.png" "$PRJ/console.kicad_pcb" > /dev/null 2>&1
export_case
echo "done: see $BUILD/drc.rpt"
