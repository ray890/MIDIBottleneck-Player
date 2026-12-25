#!/system/bin/sh
# Runs on the phone, from the folder that holds the programs and v2/harness/expected/ui.
# usage: sh phone-run.sh <runs> <program>...
# For each run and program: battery temperature (tenths of a degree C) and the four cores' clocks before; every 5 s the
# core the program is on and that core's clock; then its PART lines, last line and seconds. Missing program: ERROR.
runs=$1; shift
i=1
while [ "$i" -le "$runs" ]; do
  for p in "$@"; do
    if [ ! -x "./$p" ]; then echo "RUN $i $p ERROR no program"; continue; fi
    t=$(dumpsys battery | grep temperature | tr -dc '0-9')
    f=""
    for c in 0 1 2 3; do f="$f $(cat /sys/devices/system/cpu/cpu$c/cpufreq/scaling_cur_freq 2>/dev/null || echo off)"; done  # scriptcheck-ok: SH-UNQUOTED-PATH a core number
    echo "BEFORE $i $p temp=$t khz=$f"
    s=$(date +%s.%N)
    timeout 600 ./$p v2/harness/expected/ui > out.log 2> parts.log &  # scriptcheck-ok: CWD-RELATIVE runs on the phone from the folder named above; a wrong folder shows as FAIL lines and no tables
    job=$!
    samples=""
    n=0
    while kill -0 $job 2>/dev/null; do # scriptcheck-ok: LOOP-NO-LIMIT ends with the job, which has timeout 600
      sleep 1
      n=$((n + 1))
      if [ $((n % 5)) -eq 1 ]; then
        pid=$(pidof $p | cut -d' ' -f1)
        if [ -n "$pid" ]; then
          c=$(cut -d' ' -f39 /proc/$pid/stat 2>/dev/null)
          samples="$samples cpu$c:$(cat /sys/devices/system/cpu/cpu$c/cpufreq/scaling_cur_freq 2>/dev/null)"  # scriptcheck-ok: SH-UNQUOTED-PATH a core number
        fi
      fi
    done
    wait $job; code=$?
    e=$(date +%s.%N)
    echo "SAMPLES $i $p$samples"
    grep '^PART' parts.log | sed "s/^PART/PART $i $p/"
    echo "RUN $i $p exit=$code start=$s end=$e $(tail -n 2 out.log | tr '\n' ' ')"
  done
  i=$((i + 1))
done
