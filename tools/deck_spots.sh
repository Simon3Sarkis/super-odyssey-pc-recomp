#!/bin/bash
# From the Windows PC (Git Bash): the kingdoms' busy places on the Steam Deck, as tools/deck_tour.sh does the arrivals.
# Mario is put at the checkpoint flags (their places are from the game's map files), the camera goes once around, then
# he runs: 480 frames a place, one line of the table each.
#
#   tools/deck_spots.sh <name> [kingdom...]     none named: all of them, about 12 minutes
#   EXTRA_INI='console_mode = handheld\n' tools/deck_spots.sh hh metro sand
set -euo pipefail
cd "$(dirname "$0")/.."
[ -f tools/release.local.sh ] && . tools/release.local.sh
NAME=${1:?name}; shift
[ $# = 0 ] && set -- metro sand wooded luncheon seaside bowser mushroom lost snow cascade cap moon
at=1200 warp="" input="600:A:8,750:A:8,900:A:8,1050:A:8" place=""
for k in "$@"; do
    case $k in
        metro) s=CityWorld; p="0:300:10300 250:300:-7100 -7500:300:-8850 17865:200:-10650 5850:200:9200 4700:6200:-11400";;
        sand) s=SandWorld; p="-8800:-1100:3300 -3500:300:-20200 4650:-1000:-13150 20700:5800:7150 -30250:-1400:12100";;
        wooded) s=ForestWorld; p="500:3100:-17650 -5950:6000:-19000 6500:14400:-6000 -3700:10800:-2850";;
        luncheon) s=LavaWorld; p="1350:2400:7750 3600:400:-900 -9550:2500:-1600 -17350:6700:-4650";;
        seaside) s=SeaWorld; p="-15000:800:-4500 14000:1000:-4800 -21750:5200:-1050";;
        bowser) s=SkyWorld; p="-26500:7100:21950 -27800:22000:-30900 19450:42700:20650 -55778:3800:27344";;
        mushroom) s=PeachWorld; p="-1700:2200:20600 -1700:2900:-9200 1200:300:-22800";;
        lost) s=ClashWorld; p="1600:2400:-3600 -2750:7500:4550";;
        snow) s=SnowWorld; p="-1344:2100:-1131 -7800:6600:11950";;
        cascade) s=WaterfallWorld; p="12940:800:4738 5020:9100:10394";;
        cap) s=CapWorld; p="5711:5400:-2510 -3536:-100:11172";;
        moon) s=MoonWorld; p="-3450:3400:-12350 -4200:300:7450";;
        *) echo "no kingdom '$k'"; exit 1;;
    esac
    warp="$warp${warp:+;}world:${s}HomeStage@$at"
    at=$((at+1750))
    for q in $p; do
        place="$place${place:+;}$at:$q"
        input="$input,$((at+90)):RSTICK_RIGHT:240,$((at+340)):STICK_UP:110"
        at=$((at+480))
    done
    at=$((at+60))
done
export WARP=$warp INPUT=$input SHOTS=${SHOTS-} SHOT=$at METER=1 FULL=${FULL-1} LAUNCH=${LAUNCH-steam} TMO=${TMO:-$((at/60*2+240))}
export GAME_ENV="ODYSSEY_TEST_PLACE=$place${GAME_ENV:+,$GAME_ENV}"
bash tools/deck_dev.sh bench "$NAME"
ssh -o BatchMode=yes "$DECK" "python3 ~/sopr/tools/linux/deck/deck-report.py ~/sopr/bench/$NAME; tail -2 ~/sopr/bench/$NAME/run.log"
