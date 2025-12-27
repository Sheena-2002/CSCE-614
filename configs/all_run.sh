#!/bin/bash
# run_all_benchmarks_blocking.sh ? waits for each run to finish before starting the next.

set -euo pipefail

ts(){ date '+%F %T'; }

# Wait for the zsim process that is running the specific cfg for (suite,bench,repl)
wait_for_one() {
  local suite="$1" bench="$2" repl="$3"
  local cfg
  if [ "$suite" = "SPEC" ]; then
    cfg="configs/hw4/$repl/${bench}.cfg"
  else
    cfg="configs/hw4/$repl/${bench}_8c_simlarge.cfg"
  fi

  echo "$(ts) Waiting for zsim running $cfg ..."

  # 1) Find the PID we just launched (match by cfg path; works with relative ./build/opt/zsim)
  local pid=""
  for i in {1..120}; do
    pid=$(pgrep -u "$USER" -f "build/opt/zsim .*${cfg//\//\/}" | head -n1 || true)
    [ -n "$pid" ] && break
    sleep 1
  done

  # 2) If we found it, wait on that exact PID; else fall back to polling by cfg/lock
  if [ -n "$pid" ]; then
    while kill -0 "$pid" 2>/dev/null; do sleep 30; done
  else
    # fallback: wait while *any* zsim has this cfg OR while lock exists
    while pgrep -u "$USER" -f "build/opt/zsim .*${cfg//\//\/}" >/dev/null || [ -e zsim.lock ]; do
      sleep 30
    done
  fi
  echo "$(ts) Finished: $suite $bench $repl"
}

run() {
  local suite="$1" bench="$2" repl="$3"
  echo "$(ts) Run -> $suite $bench $repl"
  # No pkill/cleanup here ? avoid killing the previous run.
  ./hw4runscript "$suite" "$bench" "$repl"
  wait_for_one "$suite" "$bench" "$repl"
  sleep 10
}

echo "Starting SPEC CPU2006 + PARSEC runs (policy: PACIPV)."

# ---------- SPEC (Integer) ----------
run SPEC bzip2      PACIPV
run SPEC gcc        PACIPV
run SPEC mcf        PACIPV
run SPEC hmmer      PACIPV
run SPEC sjeng      PACIPV
run SPEC libquantum PACIPV
run SPEC xalancbmk  PACIPV

# ---------- SPEC (FP) ----------
run SPEC milc       PACIPV
run SPEC cactusADM  PACIPV
run SPEC leslie3d   PACIPV
run SPEC namd       PACIPV
run SPEC soplex     PACIPV
run SPEC calculix   PACIPV
run SPEC lbm        PACIPV

# ---------- PARSEC (Multicore) ----------
run PARSEC blackscholes  PACIPV
run PARSEC bodytrack     PACIPV
run PARSEC canneal       PACIPV
run PARSEC fluidanimate  PACIPV
run PARSEC streamcluster PACIPV
run PARSEC swaptions     PACIPV
run PARSEC x264          PACIPV

echo "All runs finished (policy: PACIPV)."
