#!/bin/zsh
# run.sh <name> <script> [city]: one headless test run with a time limit; screenshots become PNG
S=${SC2K_TMP:-$PWD/build/test}; R=${0:a:h}; n=$1; mkdir -p $S/shots/$n; cd $S/shots/$n
export SC2K_SHOTS=$S/shots/$n SC2K_SUPPORT=$S/sup-$n
$R/build/sc2k --headless ${SZ:-1024x768} ${=EXTRA} --script "$2" ${G:-$R/game} $3 > log.txt 2>&1 & P=$!
( sleep ${LIM:-40}; kill -9 $P ) >/dev/null 2>&1 & K=$!
wait $P; echo "$n rc=$?"; kill $K 2>/dev/null
for f in *.ppm(N); do python3 $R/shot.py $f && rm $f; done
