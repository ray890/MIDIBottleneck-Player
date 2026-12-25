#!/bin/bash
# Shared launcher for test, build-check and measurement programs, bash version (twin of Invoke-TestProgram.ps1).
# the project's working rules "Test and measurement scripts"; why: chat2/script-fault-cycle-2026-12-17.md.
#
# As a command:   v2/tools/lib/run-test.sh [--timeout SECONDS] [--out DIR] [--name NAME] [--cwd DIR] [--allow-no-output] \
#                     [--skip REASON] -- PROGRAM [ARG ...]
#                 v2/tools/lib/run-test.sh --selftest
# As a function:  source v2/tools/lib/run-test.sh; run_test --timeout 60 --name x -- PROGRAM ARG ...
# Either way it prints one line:  STATUS<TAB>detail<TAB>stdout-file<TAB>stderr-file   and (command) exits 0 PASS, 1 FAIL, 2 ERROR, 3 TIMEOUT, 4 SKIPPED.
# Also sets RT_STATUS, RT_DETAIL, RT_EXIT, RT_OUT, RT_ERR, RT_SECONDS.
#   PASS    ran, exited 0, printed something      FAIL   ran, exited non-zero (detail = exit code and the last output line)
#   ERROR   could not start / not found / no output (nothing was tested; never FAIL)
#   TIMEOUT ran past the limit: only its own process tree (by Windows process ID) is stopped
#   SKIPPED --skip given; nothing run
# The program and each argument are passed as they are (no splitting at spaces); MSYS path rewriting is off; the working folder
# is the repository root unless --cwd is given; priority is Below Normal (nice) where the shell supports it.

RT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"

_rt_finish() {   # status detail
  RT_STATUS="$1"; RT_DETAIL="$2"
  printf '%s\t%s\t%s\t%s\n' "$RT_STATUS" "$RT_DETAIL" "$RT_OUT" "$RT_ERR"
}

_rt_tree() {   # pid -> prints the process and every descendant (Git Bash: by parent links in `ps`, one table read, children found before anything is stopped)
  local f line all=" $1 " added=1 table="" pid ppid
  ps > "${RT_PSF:-/dev/null}" 2>/dev/null || return 0
  while read -r line; do table="$table$line"$'\n'; done < "$RT_PSF"
  while [ "$added" = 1 ]; do
    added=0
    while read -r -a f; do
      [ -n "${f[0]}" ] || continue
      [[ "${f[0]}" =~ ^[0-9]+$ ]] || f=("${f[@]:1}")   # a status letter may come first
      pid="${f[0]}"; ppid="${f[1]}"
      [[ "$pid" =~ ^[0-9]+$ ]] || continue
      if [[ "$all" == *" $ppid "* ]] && [[ "$all" != *" $pid "* ]]; then all="$all$pid "; added=1; fi
    done <<< "$table"
  done
  echo $all
}

_rt_winpid_of() {   # Git Bash pid -> Windows pid, from the ps table in $RT_PSF
  local f
  while read -r -a f; do
    [[ "${f[0]}" =~ ^[0-9]+$ ]] || f=("${f[@]:1}")
    [ "${f[0]}" = "$1" ] && { echo "${f[3]}"; return; }
  done < "$RT_PSF"
}

# Stops the test's whole tree after a time limit, by IDs we know came from it, and reads it back.
# Git Bash: every descendant (found through the parent links BEFORE anything is stopped, since a grandchild such as `sleep` under a
#   script is no longer reachable by taskkill /T once its parent is gone, 12-19) is stopped by its Windows ID with taskkill /F.
# Linux: the test was started with setsid, so it leads its own process group; the whole group is killed.
# Sets RT_LEFT to the IDs still alive after the stop (empty = read back as gone).
_rt_stop_tree() {   # pid pgmode(0/1)
  local pid="$1" pgmode="$2" ids x w tries=0
  RT_LEFT=""
  if [ "$pgmode" = 1 ]; then
    kill -TERM -- "-$pid" 2>/dev/null; sleep 0.3; kill -KILL -- "-$pid" 2>/dev/null
    while [ "$tries" -lt 20 ]; do
      kill -0 -- "-$pid" 2>/dev/null || return 0
      sleep 0.2; tries=$((tries + 1))
    done
    RT_LEFT="group $pid"; return 0
  fi
  RT_PSF="$(mktemp "${TMPDIR:-/tmp}/rtps-XXXXXX")"
  ids="$(_rt_tree "$pid")"
  local wargs=()
  for x in $ids; do
    w="$(_rt_winpid_of "$x")"
    [ -n "$w" ] && wargs+=(/PID "$w")
  done
  # one taskkill for all of them (each call costs about a second here)
  if [ ${#wargs[@]} -gt 0 ] && command -v taskkill >/dev/null 2>&1; then MSYS_NO_PATHCONV=1 taskkill "${wargs[@]}" /T /F >/dev/null 2>&1; fi
  for x in $ids; do kill -9 "$x" 2>/dev/null; done   # after taskkill: /T needs the parent still alive to follow Windows children
  sleep 0.3
  while [ "$tries" -lt 10 ]; do
    ps > "$RT_PSF" 2>/dev/null
    RT_LEFT=""
    local f
    while read -r -a f; do
      [[ "${f[0]}" =~ ^[0-9]+$ ]] || f=("${f[@]:1}")
      for x in $ids; do [ "${f[0]}" = "$x" ] && RT_LEFT="$RT_LEFT $x"; done
    done < "$RT_PSF"
    [ -z "$RT_LEFT" ] && break
    for x in $RT_LEFT; do kill -9 "$x" 2>/dev/null; done
    sleep 0.3; tries=$((tries + 1))
  done
  rm -f "$RT_PSF"
}

run_test() {
  local timeout=300 outdir="" name="" cwd="$RT_ROOT" allow_none=0 skip=""
  RT_STATUS=""; RT_DETAIL=""; RT_EXIT=""; RT_OUT=""; RT_ERR=""; RT_SECONDS=0
  while [ $# -gt 0 ]; do
    case "$1" in
      --timeout) timeout="$2"; shift 2 ;;
      --out) outdir="$2"; shift 2 ;;
      --name) name="$2"; shift 2 ;;
      --cwd) cwd="$2"; shift 2 ;;
      --allow-no-output) allow_none=1; shift ;;
      --skip) skip="$2"; shift 2 ;;
      --) shift; break ;;
      *) _rt_finish ERROR "unknown option before --: $1"; return 2 ;;
    esac
  done
  if [ -n "$skip" ]; then _rt_finish SKIPPED "$skip"; return 4; fi
  if [ $# -eq 0 ]; then _rt_finish ERROR "no program given"; return 2; fi
  case "$timeout" in ''|*[!0-9]*) _rt_finish ERROR "timeout must be whole seconds: $timeout"; return 2 ;; esac
  [ "$timeout" -ge 1 ] || { _rt_finish ERROR "timeout must be at least 1 second"; return 2; }

  local prog="$1"; shift
  local found
  case "$prog" in
    */*|*\\*) if [ -f "$prog" ]; then found="$prog"; else found=""; fi ;;
    *) found="$(command -v "$prog" 2>/dev/null)"; [ -f "$found" ] || found="" ;;
  esac
  [ -n "$found" ] || { _rt_finish ERROR "program not found: $prog"; return 2; }
  [ -d "$cwd" ] || { _rt_finish ERROR "working folder not found: $cwd"; return 2; }

  [ -n "$outdir" ] || outdir="$(mktemp -d "${TMPDIR:-/tmp}/testprog-XXXXXXXX")"
  mkdir -p "$outdir" || { _rt_finish ERROR "cannot create $outdir"; return 2; }
  [ -n "$name" ] || { name="$(basename "$found")"; name="${name%.*}"; }
  RT_OUT="$outdir/$name.out.txt"; RT_ERR="$outdir/$name.err.txt"
  rm -f "$RT_OUT" "$RT_ERR"      # an old result can never be read as this run's

  local t0=$SECONDS pid winpid="" rc jf="$outdir/$name.jobs.tmp"
  local pgmode=0 sid=""
  # Linux (no Windows process IDs): the test leads its own process group (setsid) so the whole group can be stopped.
  if [ ! -r /proc/self/winpid ] && command -v setsid >/dev/null 2>&1; then pgmode=1; sid=setsid; fi
  ( cd "$cwd" && export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' && exec $sid nice -n 5 "$found" "$@" >"$RT_OUT" 2>"$RT_ERR" ) &
  pid=$!
  [ -r "/proc/$pid/winpid" ] && winpid="$(cat "/proc/$pid/winpid" 2>/dev/null)"
  # Poll the shell's own job table through a file (no subshell per check: process starts are slow on a busy PC).
  while :; do
    jobs -r > "$jf"
    [ -s "$jf" ] || break
    if [ $((SECONDS - t0)) -ge "$timeout" ]; then
      # Stop only our own process tree, by the ID we started.
      [ -r "/proc/$pid/winpid" ] && winpid="$(cat "/proc/$pid/winpid" 2>/dev/null)"
      _rt_stop_tree "$pid" "$pgmode"
      { wait "$pid"; } 2>/dev/null
      rm -f "$jf"; RT_SECONDS=$((SECONDS - t0))
      if [ -n "$RT_LEFT" ]; then _rt_finish TIMEOUT "still running after $timeout s; process ${winpid:-$pid} stopped, but STILL RUNNING:$RT_LEFT"; return 3; fi
      _rt_finish TIMEOUT "still running after $timeout s; process ${winpid:-$pid} and its children stopped, read back as gone"; return 3
    fi
    sleep 0.2
  done
  rm -f "$jf"
  wait "$pid"; rc=$?
  RT_EXIT=$rc; RT_SECONDS=$((SECONDS - t0))
  local last
  last="$(grep -v '^[[:space:]]*$' "$RT_OUT" 2>/dev/null | tail -n 1)"
  [ -n "$last" ] || last="$(grep -v '^[[:space:]]*$' "$RT_ERR" 2>/dev/null | tail -n 1)"
  # 126/127: the shell could not run it (permission, bad format): nothing was tested.
  if [ "$rc" -eq 126 ] || [ "$rc" -eq 127 ]; then _rt_finish ERROR "could not start (shell exit $rc): ${last:-no message}"; return 2; fi
  if [ -z "$last" ] && [ "$allow_none" -eq 0 ]; then _rt_finish ERROR "no output (exit code $rc); nothing to judge"; return 2; fi
  # A program that says it could not test (last line "ERROR ..." or "NOT RUN ...") is ERROR, never FAIL and never PASS.
  if [[ "$last" =~ ^[[:space:]]*((RESULT|[A-Z-]*CHECK):?[[:space:]]+)?(ERROR|NOT\ RUN)([^A-Za-z]|$) ]]; then _rt_finish ERROR "exit code $rc: $last"; return 2; fi
  if [ "$rc" -eq 0 ]; then _rt_finish PASS "$last"; return 0; fi
  _rt_finish FAIL "exit code $rc: $last"; return 1
}

# ---- self-test: run before first use and after any change:  v2/tools/lib/run-test.sh --selftest (from the repository root) ----
_rt_selftest() {
  local here="$RT_ROOT/v2/tools/lib" out bad=0 pshell="$SYSTEMROOT/System32/WindowsPowerShell/v1.0/powershell.exe"
  out="$(mktemp -d "${TMPDIR:-/tmp}/testlauncher-XXXXXXXX")"
  local ps1; ps1="$(cygpath -w "$here/selftest-prog.ps1")"      # the path has the space of "MIDI Player"
  local base=(-NoProfile -ExecutionPolicy Bypass -File "$ps1")
  chk() { local label="$1" ok="$2" shown="$3"; if [ "$ok" = 1 ]; then echo "OK    $label: $shown"; else echo "WRONG $label: $shown"; bad=$((bad+1)); fi; }


  run_test --out "$out" --name pass -- "$pshell" "${base[@]}" pass >/dev/null
  chk "1 passing program -> PASS" $([ "$RT_STATUS" = PASS ] && [ "$RT_EXIT" = 0 ] && echo 1 || echo 0) "$RT_STATUS exit=$RT_EXIT '$RT_DETAIL'"

  run_test --out "$out" --name fail -- "$pshell" "${base[@]}" fail >/dev/null
  chk "2 failing program -> FAIL with last result line" $([ "$RT_STATUS" = FAIL ] && [ "$RT_EXIT" = 3 ] && [[ "$RT_DETAIL" == *"RESULT bad"* ]] && echo 1 || echo 0) "$RT_STATUS exit=$RT_EXIT '$RT_DETAIL'"

  run_test --out "$out" --name missing -- "$out/no such program.exe" >/dev/null
  chk "3 path that does not exist -> ERROR" $([ "$RT_STATUS" = ERROR ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"
  run_test --out "$out" --name missing2 -- no-such-program-xyz >/dev/null
  chk "3b bare name that does not exist -> ERROR" $([ "$RT_STATUS" = ERROR ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"

  local arg='a b  c'
  run_test --out "$out" --name echo -- "$pshell" "${base[@]}" echo "$arg" >/dev/null
  chk "4 argument with a space, program path with a space, arrives intact" $([ "$RT_STATUS" = PASS ] && [ "$RT_DETAIL" = "ARG=[$arg]" ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL' (program path: $ps1)"
  local arg2='/m:4 C:\dir with space\sub dir'
  run_test --out "$out" --name echo2 -- "$pshell" "${base[@]}" echo "$arg2" >/dev/null
  chk "4b argument that looks like an option and a Windows path arrives unrewritten" $([ "$RT_STATUS" = PASS ] && [ "$RT_DETAIL" = "ARG=[$arg2]" ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"

  local rootw; rootw="$(cygpath -w "$RT_ROOT")"
  run_test --out "$out" --name cwd -- "$pshell" "${base[@]}" cwd >/dev/null
  chk "5 starts in the repository root by default" $([ "$RT_STATUS" = PASS ] && [ "$RT_DETAIL" = "CWD=[$rootw]" ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"

  run_test --out "$out" --name silent -- "$pshell" "${base[@]}" silent >/dev/null
  chk "6 exit 0 but no output -> ERROR" $([ "$RT_STATUS" = ERROR ] && [[ "$RT_DETAIL" == "no output"* ]] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"
  run_test --out "$out" --name errline -- "$pshell" "${base[@]}" error >/dev/null
  chk "6b last line ERROR with exit 2 -> ERROR, not FAIL" $([ "$RT_STATUS" = ERROR ] && [[ "$RT_DETAIL" == *"nothing was tested"* ]] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"
  run_test --out "$out" --name notrun -- "$pshell" "${base[@]}" notrun >/dev/null
  chk "6c last line NOT RUN with exit 2 -> ERROR, not FAIL" $([ "$RT_STATUS" = ERROR ] && [[ "$RT_DETAIL" == *"unknown option"* ]] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"
  run_test --out "$out" --name notrun0 -- "$pshell" "${base[@]}" notrun0 >/dev/null
  chk "6d last line RESULT: NOT RUN with exit 0 -> ERROR, not PASS" $([ "$RT_STATUS" = ERROR ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"

  run_test --out "$out" --name skip --skip "not part of this run" -- "$pshell" "${base[@]}" pass >/dev/null
  chk "7 --skip -> SKIPPED, nothing run" $([ "$RT_STATUS" = SKIPPED ] && echo 1 || echo 0) "$RT_STATUS '$RT_DETAIL'"

  run_test --timeout 30 --out "$out" --name quick -- /usr/bin/echo "quick result" >/dev/null
  chk "7b a program that ends at once is not held until the limit" $([ "$RT_STATUS" = PASS ] && [ "$RT_SECONDS" -lt 30 ] && echo 1 || echo 0) "$RT_STATUS in $RT_SECONDS s '$RT_DETAIL'"

  # Past the limit: the program and its child must be gone, an unrelated process of ours must still be alive.
  local sentinel_w; sentinel_w="$("$pshell" -NoProfile -Command '(Start-Process -FilePath powershell.exe -ArgumentList "-NoProfile","-Command","Start-Sleep 120" -PassThru -WindowStyle Hidden).Id')"
  sentinel_w="$(echo "$sentinel_w" | tr -d '\r')"
  local childfile; childfile="$(cygpath -w "$out/child.pid")"
  run_test --timeout 25 --out "$out" --name sleep -- "$pshell" "${base[@]}" sleep "$childfile" >/dev/null
  local childid=""; [ -f "$out/child.pid" ] && childid="$(tr -d '\r\n ' < "$out/child.pid")"
  sleep 1
  alive() { tasklist //FI "PID eq $1" //NH 2>/dev/null | grep -q "$1"; }
  local childgone=0 sentinelalive=0
  [ -n "$childid" ] && ! alive "$childid" && childgone=1
  alive "$sentinel_w" && sentinelalive=1
  chk "8 runs past the limit -> TIMEOUT, its tree stopped, others untouched" $([ "$RT_STATUS" = TIMEOUT ] && [ "$RT_SECONDS" -lt 60 ] && [ "$childgone" = 1 ] && [ "$sentinelalive" = 1 ] && echo 1 || echo 0) "$RT_STATUS after $RT_SECONDS s; child($childid) gone=$childgone other process alive=$sentinelalive"
  MSYS_NO_PATHCONV=1 taskkill /PID "$sentinel_w" /F >/dev/null 2>&1
  [ -n "$childid" ] && MSYS_NO_PATHCONV=1 taskkill /PID "$childid" /F >/dev/null 2>&1

  rm -rf "$out"
  if [ "$bad" -eq 0 ]; then echo "SELFTEST PASS (all cases gave the expected answer)"; return 0; fi
  echo "SELFTEST WRONG ($bad case(s) gave an unexpected answer)"; return 1
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
  if [ "$1" = "--selftest" ]; then _rt_selftest; exit $?; fi
  run_test "$@"; exit $?
fi
