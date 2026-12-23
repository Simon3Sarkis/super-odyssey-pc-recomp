#!/bin/bash
# From the Windows PC (Git Bash): a tour of the kingdoms on the Steam Deck with every frame's length, the chip's power
# and its clocks, as the Deck's players have it (through Steam, Gaming Mode, full screen). In each kingdom: the arrival,
# the camera turned, a run forward, the camera turned back and another run. Ends with the table (deck-report.py).
#
#   tools/deck_tour.sh <name> [kingdom...]     none named: every kingdom, about 17 minutes
#   EXTRA_INI='console_mode = handheld\n' tools/deck_tour.sh hh metro sand
#   FULL= tools/deck_tour.sh hand             in a 1280x800 window: the picture as in the hand (docked, the game gets 720 lines)
#   the rest of the environment as in deck_dev.sh (GAME_ENV, SAVE, USER_INI, ...)
set -euo pipefail
cd "$(dirname "$0")/.."
[ -f tools/release.local.sh ] && . tools/release.local.sh
NAME=${1:?name}; shift
[ $# = 0 ] && set -- cap cascade sand lake wooded cloud lost metro snow seaside luncheon ruined bowser moon mushroom dark darker
STEP=${STEP:-3400}
at=1200 warp="" input="600:A:8,750:A:8,900:A:8,1050:A:8" shots=""
for k in "$@"; do
    case $k in
        cap) s=CapWorld;; cascade) s=WaterfallWorld;; sand) s=SandWorld;; lake) s=LakeWorld;; wooded) s=ForestWorld;;
        cloud) s=CloudWorld;; lost) s=ClashWorld;; metro) s=CityWorld;; snow) s=SnowWorld;; seaside) s=SeaWorld;;
        luncheon) s=LavaWorld;; ruined) s=BossRaidWorld;; bowser) s=SkyWorld;; moon) s=MoonWorld;; mushroom) s=PeachWorld;;
        dark) s=Special1World;; darker) s=Special2World;; *) echo "no kingdom '$k'"; exit 1;;
    esac
    warp="$warp${warp:+;}world:${s}HomeStage@$at"
    input="$input,$((at+1750)):RSTICK_RIGHT:360,$((at+2150)):STICK_UP:300,$((at+2500)):RSTICK_LEFT:300"
    # (in these two the second run ends in the lava or a fall, and a jump to the next kingdom while Mario dies stops the game)
    [ $k = luncheon ] || [ $k = dark ] || input="$input,$((at+2850)):STICK_UP:300"
    shots="$shots${shots:+,}$((at+STEP-20))"
    at=$((at+STEP))
done
export WARP=$warp INPUT=$input SHOTS=${SHOTS-$shots} SHOT=$at METER=1 FULL=${FULL-1} LAUNCH=${LAUNCH-steam} TMO=${TMO:-$((at/60*2+240))}
bash tools/deck_dev.sh bench "$NAME"
ssh -o BatchMode=yes "$DECK" "python3 ~/sopr/tools/linux/deck/deck-report.py ~/sopr/bench/$NAME; tail -2 ~/sopr/bench/$NAME/run.log"
