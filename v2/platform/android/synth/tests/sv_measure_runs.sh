#!/bin/bash
# the runs reported in prompt 019 (each Wait run 3 times, then one probe run per size).
#   sv_measure_runs.sh <build folder> <output folder> [extra mixing ms, default 4.9] [messages/s, default 400000]
B="$1"; O="$2"; MIX="${3:-4.9}"; RATE="${4:-400000}"
mkdir -p "$O"
for size in 2000 8192 100000 400000; do
  for rep in 1 2 3; do
    echo "=== size $size run $rep  $(date +%T)  load $(cut -d' ' -f1-3 /proc/loadavg)"
    "$B/sv-measure" wait $size $MIX $RATE 6 40 0 "$O/wait-$size-mix$MIX-run$rep.csv"
  done
  echo "=== size $size probe  $(date +%T)  load $(cut -d' ' -f1-3 /proc/loadavg)"
  "$B/sv-measure" wait $size $MIX $RATE 6 40 1 "$O/wait-$size-mix$MIX-probe.csv"
done
echo "=== done $(date +%T)"
