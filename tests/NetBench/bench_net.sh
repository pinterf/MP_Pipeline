#!/bin/bash
# Speed tests of the network transport's read-ahead (Linux). Every scenario (*.avs here) runs with
# every access pattern of avs_run (-access) on simulated networks, once with the read-ahead off
# (MPP_NET_READ_AHEAD=0) and once on (the default or BENCH_READ_AHEAD), and prints the times. The
# frame hashes of the two runs must be the same (the read-ahead never changes a frame).
#
# The network: the script runs itself in a private network namespace (unshare -rn: no root, the
# machine's network is not touched), where netem on the loopback device delays every packet:
#   loopback  no delay, no rate limit
#   lan       0.1 ms each way (0.2 ms round trip), 1 Gbit/s
#   wan       5 ms each way (10 ms round trip), 1 Gbit/s
# The rate limit is shared by both directions and by every hop (two_hops: the frames cross twice).
#
# usage: bench_net.sh <build dir> [profile ...]   (default: loopback lan wan)
# environment: AVS_LIBRARY (default libavisynth.so), BENCH_FRAMES (default 240),
#   BENCH_PATTERNS (default: forward backward step2 random random_long scrub stepback jitter),
#   BENCH_SCENARIOS (default: every *.avs here), BENCH_READ_AHEAD (the "on" setting, default 4),
#   BENCH_RANDOM_FRAMES (the clip of random_long, default 2400)
# The patterns are avs_run's -access patterns; random_long is "random" (400 random frames) on a
# clip of BENCH_RANDOM_FRAMES: the jumps rarely meet a frame twice, as a GUI seeking in a long
# clip (on the short clip every frame comes about 1.7 times: the host's caches answer many).
# The results also go to out/bench_<time>.txt. Everything takes about an hour (the slow* scenarios
# most of it): select with BENCH_SCENARIOS / BENCH_PATTERNS.
# The scenarios: one_hop (the source block remote, little work), two_hops (a local source, a
# remote filter, the host), heavy (8 Blur, about 2 ms per frame), slow10 / slow50 (about 10 / 41
# ms of work per frame on the agent), slow50_prefetch (the same with "### prefetch: 4, 0"),
# mt_host (one_hop with Prefetch(4) in the host).

here="$(cd "$(dirname "$0")" && pwd)"
build="${1:?usage: bench_net.sh <build dir> [profile ...]}"
shift
build="$(cd "$build" && pwd)"
[ -d "$build/AVS_SplitProcess" ] && build="$build/AVS_SplitProcess"

if [ -z "$BENCH_IN_NAMESPACE" ]; then
  export BENCH_IN_NAMESPACE=1
  exec unshare -rn bash "$0" "$build" "$@"
fi

plugin="$build/libmp_pipeline.so"
host="$build/avs_run"
avs_library="${AVS_LIBRARY:-libavisynth.so}"
frames="${BENCH_FRAMES:-240}"
random_frames="${BENCH_RANDOM_FRAMES:-2400}"
patterns="${BENCH_PATTERNS:-forward backward step2 random random_long scrub stepback jitter}"
read_ahead_on="${BENCH_READ_AHEAD:-4}"
profiles="${*:-loopback lan wan}"
scenarios="$BENCH_SCENARIOS"
[ -z "$scenarios" ] && scenarios="$(cd "$here" && ls *.avs | sed 's/\.avs$//')"
port=22165

for f in "$plugin" "$plugin.slave" "$host"; do
  [ -f "$f" ] || { echo "Not found: $f"; exit 2; }
done

ip link set lo up || exit 2
mkdir -p "$here/out"
result_file="$here/out/bench_$(date +%Y%m%d_%H%M%S).txt"
export MPP_REMOTE_TOKEN="$(head -c 16 /dev/urandom | od -An -tx1 | tr -d ' \n')"
# the settings the scenarios import; the clip length depends on the pattern
write_config() {
  cat > "$here/_config.avsi" <<EOF
global MPP_DLL = "$plugin"
global REMOTE_HOST = "127.0.0.1:$port"
global BENCH_FRAMES = $1
EOF
}

agent_pid=
stop_agent() { [ -n "$agent_pid" ] && { kill "$agent_pid" 2>/dev/null; wait "$agent_pid" 2>/dev/null; }; agent_pid=; }
cleanup() { stop_agent; rm -f "$here/_config.avsi"; }
trap cleanup EXIT

# the agent's slaves (the remote blocks) inherit MPP_NET_READ_AHEAD from it
start_agent() {
  MPP_NET_READ_AHEAD="$1" "$plugin.slave" --agent --listen "127.0.0.1:$port" >> "$here/out/bench_agent.log" 2>&1 &
  agent_pid=$!
  sleep 0.5
}

set_profile() {
  tc qdisc del dev lo root 2>/dev/null
  case "$1" in
    loopback) ;;
    lan) tc qdisc add dev lo root netem delay 0.1ms rate 1gbit limit 100000 ;;
    wan) tc qdisc add dev lo root netem delay 5ms rate 1gbit limit 100000 ;;
    *) echo "unknown profile: $1"; exit 2 ;;
  esac
}

# one run: prints "<ms> <hash>" or "FAIL <message>"
run_one() {
  local out access="$2"
  if [ "$2" = random_long ]; then
    access=random
    write_config "$random_frames"
  else
    write_config "$frames"
  fi
  out="$(MPP_NET_READ_AHEAD="$1" timeout 600 "$host" -access "$access" -hash "$here/$3.avs" "$avs_library" 2>&1)"
  local line="$(grep -m1 '^Access ' <<<"$out")"
  if [ -z "$line" ]; then
    echo "FAIL $(grep -m1 -i error <<<"$out")"
  else
    sed 's/.* \([0-9]*\) ms, hash \([0-9a-f]*\).*/\1 \2/' <<<"$line"
  fi
}

declare -A ms hashes
failures=0
for profile in $profiles; do
  set_profile "$profile"
  for ra in 0 "$read_ahead_on"; do
    start_agent "$ra"
    for s in $scenarios; do
      for p in $patterns; do
        r="$(run_one "$ra" "$p" "$s")"
        ms[$profile,$s,$p,$ra]="${r%% *}"
        hashes[$profile,$s,$p,$ra]="${r#* }"
      done
    done
    stop_agent
  done
done
tc qdisc del dev lo root 2>/dev/null

{
  echo "MP_Pipeline network read-ahead, $frames frames 1280x720 YV12, read-ahead $read_ahead_on vs 0 ($(date '+%Y-%m-%d %H:%M'))"
  for profile in $profiles; do
    echo
    echo "=== $profile"
    printf "  %-10s %-9s %9s %9s %8s  %s\n" scenario pattern "off ms" "on ms" speedup frames
    for s in $scenarios; do
      for p in $patterns; do
        a="${ms[$profile,$s,$p,0]}"; b="${ms[$profile,$s,$p,$read_ahead_on]}"
        ha="${hashes[$profile,$s,$p,0]}"; hb="${hashes[$profile,$s,$p,$read_ahead_on]}"
        if [ "$a" = FAIL ] || [ "$b" = FAIL ]; then
          printf "  %-10s %-9s FAIL: %s\n" "$s" "$p" "$([ "$a" = FAIL ] && echo "off: $ha" || echo "on: $hb")"
          failures=$((failures + 1))
          continue
        fi
        check=same
        [ "$ha" != "$hb" ] && { check="DIFFERENT"; failures=$((failures + 1)); }
        speedup="$(awk -v a="$a" -v b="$b" 'BEGIN { if (b > 0) printf "%.2fx", a / b; else print "-" }')"
        printf "  %-10s %-9s %9s %9s %8s  %s\n" "$s" "$p" "$a" "$b" "$speedup" "$check"
      done
    done
  done
  echo
  echo "failures: $failures"
} | tee "$result_file"
[ "$failures" -eq 0 ]
