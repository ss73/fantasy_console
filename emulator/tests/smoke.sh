#!/bin/sh
# Runs each demo headless for a fixed number of frames and compares the
# screenshot (and, for bobs, the audio) with stored hashes. The machine is
# deterministic, so any difference is a behaviour change.
#   tests/smoke.sh           check
#   tests/smoke.sh --update  re-record after an intended change
# BUILD (default build) selects the build folder to test.
set -e
cd "$(dirname "$0")/.."
BUILD=${BUILD:-build}
RUN=./$BUILD/fcrun
RUN_ABS="$(pwd)/$BUILD/fcrun"
OUT=$BUILD/smoke
NL='
'
GOLDEN=tests/golden.txt
mkdir -p "$OUT"

run() {   # name, then fcrun arguments
    name=$1; shift
    "$RUN" --quiet "$@" --png "$OUT/$name.png" 2>/dev/null
    echo "$name $(shasum -a 256 "$OUT/$name.png" | cut -d' ' -f1)"
}

{
    run banner --no-basic --frames 100 --type "Hello, World!"   # kernal without BASIC
    run padtest $BUILD/padtest.cart --frames 30 --pad1 111
    run bobs $BUILD/bobs.cart --frames 90 --pad1 100 --wav "$OUT/bobs.wav"
    echo "bobs-audio $(shasum -a 256 "$OUT/bobs.wav" | cut -d' ' -f1)"
    run cube $BUILD/cube.cart --frames 33
    run tune $BUILD/tune.cart --frames 150 --pad1 100 --wav "$OUT/tune.wav"
    echo "tune-audio $(shasum -a 256 "$OUT/tune.wav" | cut -d' ' -f1)"
    # the launcher on a fixed set of carts, whatever else is in $BUILD/
    rm -rf "$OUT/carts" && mkdir -p "$OUT/carts"
    cp $BUILD/padtest.cart $BUILD/bobs.cart $BUILD/cube.cart $BUILD/tune.cart "$OUT/carts/"
    # (run from inside $OUT so the folder shown is "carts" whatever $BUILD is)
    ( cd "$OUT" && "$RUN_ABS" --quiet carts --frames 25 --pad1 20 --png launcher.png 2>/dev/null )  # Down held
    echo "launcher $(shasum -a 256 "$OUT/launcher.png" | cut -d' ' -f1)"
    run launcher-pick "$OUT/carts" --pick 3 --frames 40
    # a folder in the launcher's: A opens it (".." first, then its carts), B goes back to it
    rm -rf "$OUT/folders" && mkdir -p "$OUT/folders/tunes"
    cp $BUILD/padtest.cart "$OUT/folders/" && cp $BUILD/tune.cart ../firmware/sid/console_test.sid "$OUT/folders/tunes/"
    ( cd "$OUT" && "$RUN_ABS" --quiet folders --frames 40 --pads "0*15,100*3" --png launcher-in.png 2>/dev/null )
    echo "launcher-in $(shasum -a 256 "$OUT/launcher-in.png" | cut -d' ' -f1)"
    ( cd "$OUT" && "$RUN_ABS" --quiet folders --frames 60 --pads "0*15,100*3,0*10,1*3" --png launcher-out.png 2>/dev/null )
    echo "launcher-out $(shasum -a 256 "$OUT/launcher-out.png" | cut -d' ' -f1)"
    run menu $BUILD/bobs.cart --frames 90 --menu 50 --pad1 20   # system menu, Down held
    # monitor: BRK from a cart, write and dump memory, disassemble the cart
    run monitor $BUILD/brk.cart --pad1 100 --frames 420 --type ": 0400 48 49 21${NL}M 0400 0417${NL}M 9EF8 9F07${NL}D C000${NL}"
    # debugger: stop at a breakpoint in the cart's frame loop, CPU page
    "$RUN" --quiet $BUILD/bobs.cart --frames 40 --break C0B9 --debugger 1 "$OUT/debugger.png" 2>/dev/null
    echo "debugger $(shasum -a 256 "$OUT/debugger.png" | cut -d' ' -f1)"
    # BASIC: a program, files in its folder, graphics and sound
    run basic --frames 500 --type "10 FOR I=1 TO 5${NL}20 PRINT I;I*I,SQR(I)${NL}30 NEXT${NL}RUN${NL}"
    run basic-80 --frames 700 --type "BOX 0,0,319,239,2,1${NL}WIDTH 80${NL}FOR I=1 TO 40:PRINT I;TAB(I+4);\"*\";TAB(70);\"ABCDEFGHI\":NEXT${NL}PRINT 1,2,3,4,5,6,7${NL}"   # 80 columns: layer 1 hi-res, the bitmap hidden
    mkdir -p "$OUT/basic"
    run basic-files --basic-dir "$OUT/basic" --frames 900 --type "10 PRINT \"SAVED\"${NL}SAVE \"T\"${NL}SAVE \"T.BAS\"${NL}NEW${NL}LOAD \"T.BAS\"${NL}LIST${NL}DIR${NL}LOAD \"T\"${NL}RUN${NL}"
    run basic-gfx --frames 400 --wav "$OUT/basic.wav" --type "BOX 10,10,150,100,2,1${NL}LINE 0,239,319,120,13${NL}SOUND 0,6000,50,2${NL}"
    echo "basic-audio $(shasum -a 256 "$OUT/basic.wav" | cut -d' ' -f1)"
    run basic-mon --frames 300 --type "MON${NL}X${NL}PRINT 42${NL}"   # monitor and back
    # Lua personality: a demo with sound, and a broken cart showing its error
    run lua $BUILD/stars.cart --frames 60 --pad1 100 --wav "$OUT/lua.wav"
    echo "lua-audio $(shasum -a 256 "$OUT/lua.wav" | cut -d' ' -f1)"
    python3 tools/cartpack.py -o "$OUT/lua_error.cart" --title "Broken" --lua tests/lua_error.lua
    run lua-error "$OUT/lua_error.cart" --frames 10
    # raster callbacks (a colour change every 4 lines), and the music driver with an effect and a sample
    run bars $BUILD/bars.cart --frames 200 --pads "0*100,1*3,0*20,100*3,0*74" --wav "$OUT/bars.wav"
    echo "bars-audio $(shasum -a 256 "$OUT/bars.wav" | cut -d' ' -f1)"
    # Lamplighter: its title, then the first room (Start held): tile layer, display list, palette
    run lamp-title $BUILD/lamplighter.cart --frames 90
    # Stackfall: its title, then a game with Start and Down held until it is over
    run fall-title $BUILD/stackfall.cart --frames 60
    run fall-over $BUILD/stackfall.cart --frames 700 --pad1 28
    run lamp-play $BUILD/lamplighter.cart --frames 150 --pad1 8
    # Borough: the title's grown demo town, then a game: a road over the
    # river, a row of homes and a year at the fast speed (pads played as a list)
    run town-title $BUILD/borough.cart --frames 120
    run town-play $BUILD/borough.cart --frames 900 \
        --pads "8*2,0*10,100*1,180*40,0*5,800*1,0*2,10*1,0*2,140*36,0*3,2*1"
    # Ramparts: the title, then a game: an archer, a cannon and the first waves
    run keep-title $BUILD/ramparts.cart --frames 120
    run keep-play $BUILD/ramparts.cart --frames 1500 \
        --pads "8*1,0*10,10*1,0*3,100*1,0*3,80*1,0*3,800*1,0*3,100*1,0*3,2*1,0*600,200*1,0*3,2*1"
    # Teapot: the mesh from the build, turned, culled, lit and sorted in Lua
    run teapot $BUILD/teapot.cart --frames 200
    # SID personality: a C64 tune from a .sid file, its screen and its sound
    run sid ../firmware/sid/console_test.sid --frames 180 --wav "$OUT/sid.wav"
    echo "sid-audio $(shasum -a 256 "$OUT/sid.wav" | cut -d' ' -f1)"
} > "$OUT/results.txt"

if [ "$1" = "--update" ]; then
    cp "$OUT/results.txt" "$GOLDEN"
    echo "smoke: recorded $(wc -l < "$GOLDEN" | tr -d ' ') results in $GOLDEN"
    exit 0
fi
if diff -u "$GOLDEN" "$OUT/results.txt"; then
    echo "smoke: PASS ($(wc -l < "$GOLDEN" | tr -d ' ') checks); screenshots in $OUT"
else
    echo "smoke: FAIL; compare the screenshots in $OUT"
    exit 1
fi
