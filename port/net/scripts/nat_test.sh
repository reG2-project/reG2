#!/bin/bash
# port/net (port/net/coordinator/README.md, "Hole punching"): a host and a player behind two emulated home routers,
# the coordinator on the "internet" between them. Linux network namespaces inside a user namespace (no sudo), each
# router an nftables masquerade that drops what it didn't ask for, as home routers do.
# usage: BIN=build64/reg2 DATA=<game data> port/net/scripts/nat_test.sh <out dir> [host NAT] [player NAT]
#   NAT: cone (the port kept: one mapping per socket, endpoint-independent) or symmetric (a random port per
#   destination). Without COMFORT, one bot joins by code and the run says whether it got in; COMFORT=1 runs
#   comfort.sh's game (MINUTES, LINK...) through the punched path. CLIENT_BIN: the player's binary (a .exe runs under
#   wine, in WINE_HOST / WINE_PLAYER: two prefixes, as wineserver makes the sockets in its own namespace), HOST_BIN
#   the host's. TARGET: what the bot joins instead of the code (100.64.0.11:27920, the host directly).
set -u
OUT=$(realpath -m "${1:?out dir}")
HOST_NAT=${2:-cone}
PLAYER_NAT=${3:-cone}
HERE=$(dirname "$(realpath "$0")")
if [ -z "${NAT_TEST_INSIDE:-}" ]; then
  mkdir -p "$OUT"
  (cd "$HERE/../coordinator" && CGO_ENABLED=0 go build -o "$OUT/coordinator" .) || exit 1
  NAT_TEST_INSIDE=1 exec unshare --user --map-root-user --net --kill-child "$0" "$@"
fi

BIN=$(realpath "${BIN:-build64/reg2}")
HOST_BIN=$(realpath "${HOST_BIN:-$BIN}")
CLIENT_BIN=$(realpath "${CLIENT_BIN:-$BIN}")
DATA=$(realpath "${DATA:?the game data folder}")
NICE=(nice -n 19 ionice -c3)
pids=()
cleanup() {
  for ((i = ${#pids[@]} - 1; i >= 0; i--)); do
    kill "${pids[$i]}" 2>/dev/null
  done
  for prefix in ${WINE_HOST:-} ${WINE_PLAYER:-}; do
    WINEPREFIX=$prefix wineserver -k 2>/dev/null
  done
  wait 2>/dev/null
}
trap cleanup EXIT

# A namespace is a sleeping process's: run in it with nsenter
newns() {
  unshare --net sleep infinity &
  pids+=($!)
  eval "$1=$!"
}
in_ns() {
  local pid=$1
  shift
  nsenter -t "$pid" -n "$@"
}

ip link set lo up
ip link add br0 type bridge
ip addr add 100.64.0.1/24 dev br0
ip link set br0 up

# router <name> <wan ip> <lan net> <nat> <inside var>: a router namespace and a machine behind it
router() {
  local name=$1 wan=$2 lan=$3 nat=$4 r m
  newns r
  newns m
  ip link add "${name}w" type veth peer name "${name}b"
  ip link set "${name}b" master br0 up
  ip link set "${name}w" netns "$r"
  ip link add "${name}l" type veth peer name "${name}m"
  ip link set "${name}l" netns "$r"
  ip link set "${name}m" netns "$m"
  in_ns "$r" sh -e -c "
    ip link set lo up
    ip link set ${name}w name wan; ip addr add $wan/24 dev wan; ip link set wan up
    ip link set ${name}l name lan; ip addr add $lan.1/24 dev lan; ip link set lan up
    sysctl -qw net.ipv4.ip_forward=1"
  local masq=masquerade
  [ "$nat" = symmetric ] && masq="masquerade random"
  in_ns "$r" nft -f - <<EOF
table ip nat {
  chain post { type nat hook postrouting priority 100; oifname "wan" $masq; }
}
table inet filter {
  chain input { type filter hook input priority 0; policy accept; iifname "wan" ct state != { established, related } drop; }
  chain forward { type filter hook forward priority 0; policy accept; iifname "wan" ct state != { established, related } drop; }
}
EOF
  in_ns "$m" sh -e -c "
    ip link set lo up
    ip link set ${name}m name eth0; ip addr add $lan.2/24 dev eth0; ip link set eth0 up
    ip route add default via $lan.1"
  eval "$5=$m"
}
router r1 100.64.0.11 10.1.0 "$HOST_NAT" HOST
router r2 100.64.0.12 10.2.0 "$PLAYER_NAT" PLAYER

"$OUT/coordinator" -udp 100.64.0.1:27900 -http 100.64.0.1:27900 -probe 100.64.0.1:0 -heartbeat 5s > "$OUT/coordinator.log" 2>&1 &
pids+=($!)
mkdir -p "$OUT/home" "$OUT/xdg"
export HOME="$OUT/home" XDG_DATA_HOME="$OUT/xdg" GTA2_NET_RECORD=off GTA2_HEADLESS=1 GTA2_GAMEPAD=none SDL_AUDIODRIVER=dummy
export GTA2_NO_MESSAGEBOX=1 GTA2_COORDINATOR=100.64.0.1 WINEDEBUG=-all
run() { # run <ns> <bin> args...: a .exe under wine
  local ns=$1 bin=$2 prefix
  shift 2
  case "$bin" in
    *.exe)
      prefix=${WINE_PLAYER:?a wine prefix for the player}
      [ "$ns" = "$HOST" ] && prefix=${WINE_HOST:?a wine prefix for the host}
      in_ns "$ns" env WINEPREFIX="$prefix" "${NICE[@]}" wine "$bin" "$@" ;;
    *) in_ns "$ns" "${NICE[@]}" "$bin" "$@" ;;
  esac
}

echo "host NAT $HOST_NAT, player NAT $PLAYER_NAT"
port=27920
[ -n "${COMFORT:-}" ] && export GTA2_NET_COMFORT=1 GTA2_NET_TESTARM="${ARM-1:99,2:30}"
run "$HOST" "$HOST_BIN" --data "$DATA" --server --port $port --map "${MAP:-mp1-6p}" --players 6 \
  --arena "${ARENA:-hunter,soldier,rammer,simple}" ${SEED:+--seed $SEED} --public --coordinator 100.64.0.1 > "$OUT/server.log" 2>&1 &
pids+=($!)
unset GTA2_NET_TESTARM
code=
for _ in $(seq 60); do
  code=$(sed -n 's/.*coordinator: code \([A-Z0-9]\{6\}\),.*/\1/p' "$OUT/server.log" | tail -1)
  [ -n "$code" ] && break
  sleep 1
done
[ -z "$code" ] && { echo "no join code from the host"; exit 1; }
echo "code $code"

if [ -z "${COMFORT:-}" ]; then
  run "$PLAYER" "$CLIENT_BIN" --data "$DATA" --connect "${TARGET:-$code}" --name punch --bot simple > "$OUT/client.log" 2>&1 &
  pids+=($!)
  result="no outcome"
  for _ in $(seq "${WAIT:-40}"); do
    grep -q "net: joined" "$OUT/client.log" && { result=joined; break; }
    grep -q "^net: " "$OUT/client.log" && grep -qiE "couldn't|no answer|no game" "$OUT/client.log" && {
      result="failed: $(grep -iE "couldn't|no answer|no game" "$OUT/client.log" | tail -1)"; break; }
    sleep 1
  done
  sleep 2
  echo "player: $result"
  grep punch "$OUT/coordinator.log"
  exit 0
fi

n=0
for b in ${CLIENTS:-hunter soldier}; do
  n=$((n + 1))
  run "$PLAYER" "$CLIENT_BIN" --data "$DATA" --connect "$code" --name "c${n}_$b" --bot "$b" ${LINK:---lag 100 --jitter 10} \
    > "$OUT/client_${n}_$b.log" 2>&1 &
  pids+=($!)
done
sleep $((${MINUTES:-3} * 60))
cleanup
pids=()
grep punch "$OUT/coordinator.log"
python3 "$HERE/comfort.py" "$OUT"
