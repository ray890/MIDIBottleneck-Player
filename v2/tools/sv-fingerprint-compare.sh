#!/bin/bash
# 3:29 AM 12-20; internal design notes recommendation 1): the audio fingerprints (a checksum of
# every output sample, printed by the measurement tool midibn-sv-bench as "audio checksum") of Sonivox at each rate and channel count,
# so today's fixed copies can be compared with the build where the rate is a setting.
#
#   collect <sv-bench.exe> <out.tsv>   every song x bank x copy below; one line "variant<TAB>song<TAB>bank<TAB>checksum|ERROR"
#   compare <base.tsv> <new.tsv>       PASS (exit 0) when every line of base has the same checksum in new;
#                                      FAIL (exit 1) when one differs; ERROR (exit 2) for a missing file, line or an ERROR entry
#
# Copies are chosen with the tool's --variant: std (22,050 Hz stereo), mono, r16k (16,000 Hz stereo), mono_r16k. The new build keeps
# those four names for the same rate and channel count, so the same command measures both builds.
# Banks: the built-in sounds, Windows' own gm.dls and one of the user's FL Studio soundfonts, both read in place (never copied).
# SVFP_STEAL_RULE=<0..3>: the voice cutting choice (0 Least audible, the default; 1 Sonivox original; 2 Oldest note; 3 Quietest).
# Override with SVFP_SONGS / SVFP_BANKS / SVFP_VARIANTS (space-separated; a bank "builtin" means no --bank).
set -u
V2="$(cd "$(dirname "$0")/.." && pwd)"
SONGS=${SVFP_SONGS:-"models-dense.mid models-notes.mid many-events-segments.mid index-chase-rich.mid"}
BANKS=${SVFP_BANKS:-"builtin|C:/Windows/System32/drivers/gm.dls|C:/Program Files/Image-Line/FL Studio 21/Data/Patches/Soundfonts/black-midi.sf2"}
VARIANTS=${SVFP_VARIANTS:-"std mono r16k mono_r16k"}
LEN_MS=${SVFP_LENGTH_MS:-10000}
RULE=${SVFP_STEAL_RULE:-0}

collect() {
  local exe="$1" out="$2"
  [ -f "$exe" ] || { echo "ERROR: no measurement tool at $exe"; return 2; }
  : > "$out" || { echo "ERROR: cannot write $out"; return 2; }
  local IFS_OLD="$IFS" v s b sum line bankarg
  for v in $VARIANTS; do
    for s in $SONGS; do
      IFS='|'; for b in $BANKS; do IFS="$IFS_OLD"
        if [ "$b" = builtin ]; then bankarg=(); else bankarg=(--bank "$b"); fi
        if [ "$b" != builtin ] && [ ! -f "$b" ]; then sum=ERROR
        elif [ ! -f "$V2/harness/fixtures/$s" ]; then sum=ERROR
        else
          line=$(timeout 120 "$exe" "$V2/harness/fixtures/$s" --variant "$v" --reps 1 --length-ms "$LEN_MS" --steal-rule "$RULE" "${bankarg[@]}" 2>&1)
          sum=$(printf '%s\n' "$line" | grep -o "audio checksum [0-9a-f]\{16\}" | tail -1 | awk '{print $3}')
          # the tool must also say it used the copy asked for (an unknown name falls back to the standard copy)
          printf '%s\n' "$line" | grep -q "^engine: $v," || sum=""
          [ -n "$sum" ] || sum=ERROR
        fi
        printf '%s\t%s\t%s\t%s\n' "$v" "$s" "$(basename "$b")" "$sum" >> "$out"
      IFS='|'; done; IFS="$IFS_OLD"
    done
  done
  local n e; n=$(wc -l < "$out"); e=$(grep -c "	ERROR$" "$out")
  echo "collected $n fingerprints into $out ($e ERROR)"
  [ "$e" = 0 ] || return 2
}

compare() {
  local base="$1" new="$2"
  [ -f "$base" ] && [ -f "$new" ] || { echo "ERROR: missing table ($base or $new)"; return 2; }
  [ -s "$base" ] || { echo "ERROR: empty table $base"; return 2; }
  local err=0 diff=0 same=0 v s b sum got
  # a list checked out by git on Windows may end its lines with CR: ignored on both sides
  while IFS=$'\t' read -r v s b sum; do
    sum=${sum%$'\r'}
    got=$(awk -F'\t' -v v="$v" -v s="$s" -v b="$b" '{sub(/\r$/, "")} $1==v && $2==s && $3==b {print $4}' "$new")
    if [ "$sum" = ERROR ] || [ -z "$got" ] || [ "$got" = ERROR ]; then echo "ERROR  $v $s $b (base $sum, new ${got:-missing})"; err=$((err+1))
    elif [ "$sum" != "$got" ]; then echo "DIFFER $v $s $b (base $sum, new $got)"; diff=$((diff+1))
    else same=$((same+1)); fi
  done < "$base"
  echo "identical $same, different $diff, error $err"
  if [ $err -gt 0 ]; then echo "ERROR"; return 2; fi
  if [ $diff -gt 0 ]; then echo "FAIL"; return 1; fi
  echo "PASS"; return 0
}

case "${1:-}" in
  collect) [ $# -eq 3 ] || { echo "usage: $0 collect <sv-bench.exe> <out.tsv>"; exit 2; }; collect "$2" "$3"; exit $? ;;
  compare) [ $# -eq 3 ] || { echo "usage: $0 compare <base.tsv> <new.tsv>"; exit 2; }; compare "$2" "$3"; exit $? ;;
  *) echo "usage: $0 collect <sv-bench.exe> <out.tsv> | compare <base.tsv> <new.tsv>"; exit 2 ;;
esac
