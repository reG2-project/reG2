#!/bin/bash
# port/net (port/docs/netcode.md, "Hosting a game"): a host and a player behind two emulated home routers, the
# coordinator on the "internet" between them. Linux network namespaces inside a user namespace (no sudo), each router
# an nftables masquerade that drops what it didn't ask for, as home routers do. The host's server says whether the
# coordinator's probe reaches it, and a bot joins it at its public address.
# usage: BIN=build64/reg2 DATA=<game data> port/net/scripts/nat_test.sh <out dir> [host NAT] [player NAT]
#   NAT: cone (one mapping per socket) or symmetric (a random port per destination); host NAT public: the host on the
#   internet, no router. FORWARD=1: the host's router forwards UDP 27920 to it, as a port opened by hand. Without
#   COMFORT, one bot joins and the run says whether it got in; COMFORT=1 runs comfort.sh's game (MINUTES, LINK...).
#   CLIENT_BIN: the player's binary (a .exe runs under wine, in WINE_HOST / WINE_PLAYER: two prefixes, as wineserver
#   makes the sockets in its own namespace), HOST_BIN the host's. TARGET: what the bot joins (the host's public address
#   100.64.0.11:27920; its LAN address 10.1.0.2:27920 for player NAT "same"). REPEAT=N: N joins one after the other,
#   and how many got in. LOSS=N: each router drops N% of the UDP it forwards, either way.
#   Player NAT "same": the player behind the host's router.
#   FIREWALL=1: a stateful firewall on the host and player machines too (ufw's default: only replies come in).
set -u
OUT=$(realpath -m "${1:?out dir}")
HOST_NAT=${2:-cone}
PLAYER_NAT=${3:-cone}
HERE=$(dirname "$(realpath "$0")")
if [ -z "${NAT_TEST_INSIDE:-}" ]; then
  mkdir -p "$OUT"
  (cd "$HERE/../coordinator" && npm ci --silent) || exit 1
  printf '#!/bin/sh\nexec node %q/src/main.ts "$@"\n' "$(realpath "$HERE/../coordinator")" > "$OUT/coordinator"
  chmod +x "$OUT/coordinator"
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

# router <name> <wan ip> <lan net> <nat> <machine var>...: a router namespace and machines behind it, .2, .3...
router() {
  local name=$1 wan=$2 lan=$3 nat=$4 r m i=2
  shift 4
  newns r
  ip link add "${name}w" type veth peer name "${name}b"
  ip link set "${name}b" master br0 up
  ip link set "${name}w" netns "$r"
  in_ns "$r" sh -e -c "
    ip link set lo up
    ip link set ${name}w name wan; ip addr add $wan/24 dev wan; ip link set wan up
    ip link add lan type bridge; ip addr add $lan.1/24 dev lan; ip link set lan up
    sysctl -qw net.ipv4.ip_forward=1"
  for var in "$@"; do
    newns m
    ip link add "${name}l$i" type veth peer name "${name}m$i"
    ip link set "${name}l$i" netns "$r"
    ip link set "${name}m$i" netns "$m"
    in_ns "$r" sh -e -c "ip link set ${name}l$i master lan up"
    in_ns "$m" sh -e -c "
      ip link set lo up
      ip link set ${name}m$i name eth0; ip addr add $lan.$i/24 dev eth0; ip link set eth0 up
      ip route add default via $lan.1"
    eval "$var=$m"
    i=$((i + 1))
  done
  local masq=masquerade loss= dnat=
  [ "$nat" = symmetric ] && masq="masquerade random"
  [ "${LOSS:-0}" -gt 0 ] && loss="meta l4proto udp numgen random mod 100 < $LOSS drop;"
  [ -n "${FORWARD:-}" ] && [ "$name" = r1 ] && dnat="iifname \"wan\" udp dport 27920 dnat to $lan.2;"
  in_ns "$r" nft -f - <<EOF
table ip nat {
  chain pre { type nat hook prerouting priority -100; $dnat }
  chain post { type nat hook postrouting priority 100; oifname "wan" $masq; }
}
table inet filter {
  chain input { type filter hook input priority 0; policy accept; iifname "wan" ct state != { established, related } drop; }
  chain forward { type filter hook forward priority 0; policy accept; $loss iifname "wan" ct status dnat accept; iifname "wan" ct state != { established, related } drop; }
}
EOF
}
# public <ip> <machine var>: a machine on the internet itself, no router
public() {
  local m
  newns m
  ip link add "$2w" type veth peer name "$2b"
  ip link set "$2b" master br0 up
  ip link set "$2w" netns "$m"
  in_ns "$m" sh -e -c "ip link set lo up; ip link set $2w name eth0; ip addr add $1/24 dev eth0; ip link set eth0 up"
  eval "$2=$m"
}
if [ "$PLAYER_NAT" = same ]; then
  router r1 100.64.0.11 10.1.0 "$HOST_NAT" HOST PLAYER
elif [ "$HOST_NAT" = public ]; then
  public 100.64.0.11 HOST
  router r2 100.64.0.12 10.2.0 "$PLAYER_NAT" PLAYER
else
  router r1 100.64.0.11 10.1.0 "$HOST_NAT" HOST
  router r2 100.64.0.12 10.2.0 "$PLAYER_NAT" PLAYER
fi
# FIREWALL=1: each machine's own stateful firewall, as ufw's default (replies and the loopback in, nothing else)
if [ -n "${FIREWALL:-}" ]; then
  for m in "$HOST" "$PLAYER"; do
    in_ns "$m" nft -f - <<EOF
table inet fw {
  chain input { type filter hook input priority 0; policy drop; iif lo accept; ct state established,related accept; }
}
EOF
  done
fi

"$OUT/coordinator" --udp 100.64.0.1:27900 --http 100.64.0.1:27900 --probe 100.64.0.1:0 --heartbeat 5s > "$OUT/coordinator.log" 2>&1 &
coordinator=$!
pids+=($coordinator)
mkdir -p "$OUT/home" "$OUT/xdg"
export HOME="$OUT/home" XDG_DATA_HOME="$OUT/xdg" GTA2_NET_RECORD=off GTA2_HEADLESS=1 GTA2_GAMEPAD=none SDL_AUDIODRIVER=dummy
export GTA2_NO_MESSAGEBOX=1 GTA2_COORDINATOR=http://100.64.0.1:27900 WINEDEBUG=-all
run() { # run <ns> <bin> args... &: a .exe under wine; exec, so that $! is the game's process
  local ns=$1 bin=$2 prefix
  shift 2
  case "$bin" in
    *.exe)
      prefix=${WINE_PLAYER:?a wine prefix for the player}
      [ "$ns" = "$HOST" ] && prefix=${WINE_HOST:?a wine prefix for the host}
      exec nsenter -t "$ns" -n env WINEPREFIX="$prefix" "${NICE[@]}" wine "$bin" "$@" ;;
    *) exec nsenter -t "$ns" -n "${NICE[@]}" "$bin" "$@" ;;
  esac
}

echo "host NAT $HOST_NAT, player NAT $PLAYER_NAT"
port=27920
[ -n "${COMFORT:-}" ] && export GTA2_NET_COMFORT=1 GTA2_NET_TESTARM="${ARM-1:99,2:30}"
run "$HOST" "$HOST_BIN" --data "$DATA" --server --port $port --map "${MAP:-mp1-6p}" --players 6 \
  --arena "${ARENA:-$([ "${REPEAT:-1}" -gt 1 ] && echo simple || echo hunter,soldier,rammer,simple)}" ${SEED:+--seed $SEED} --public > "$OUT/server.log" 2>&1 &
pids+=($!)
unset GTA2_NET_TESTARM
reach=
for _ in $(seq 60); do
  reach=$(grep -E "net: coordinator: (reachable|not reachable)" "$OUT/server.log" | tail -1)
  [ -n "$reach" ] && break
  sleep 1
done
[ -z "$reach" ] && { echo "no reachability from the host"; exit 1; }
echo "${reach#net: coordinator: }"
target=${TARGET:-$([ "$PLAYER_NAT" = same ] && echo 10.1.0.2:$port || echo 100.64.0.11:$port)}

if [ -z "${COMFORT:-}" ]; then
  joined=0
  repeat=${REPEAT:-1}
  for i in $(seq "$repeat"); do
    log="$OUT/client_$i.log"
    run "$PLAYER" "$CLIENT_BIN" --data "$DATA" --connect "$target" --name "join$i" --bot simple > "$log" 2>&1 &
    client=$!
    pids+=($client)
    result="no outcome"
    for _ in $(seq "${WAIT:-40}"); do
      grep -q "net: joined" "$log" && { result=joined; joined=$((joined + 1)); break; }
      kill -0 "$client" 2>/dev/null || { # a failed join prints its reason as its last "net: " line and exits
        msg=$(grep "^net: " "$log" | tail -1); result="failed: ${msg:-exited, no reason}"; break; }
      sleep 1
    done
    echo "player $i: $result"
    kill "$client" 2>/dev/null
    wait "$client" 2>/dev/null
    for _ in $(seq 15); do # its slot free again, as ENet takes few peers from one IP
      [ "$result" != joined ] || grep -q "(join$i) left" "$OUT/server.log" && break
      sleep 1
    done
  done
  sleep 1
  echo "joined $joined of $repeat"
  exit 0
fi

n=0
for b in ${CLIENTS:-hunter soldier}; do
  n=$((n + 1))
  run "$PLAYER" "$CLIENT_BIN" --data "$DATA" --connect "$target" --name "c${n}_$b" --bot "$b" ${LINK:---lag 100 --jitter 10} \
    > "$OUT/client_${n}_$b.log" 2>&1 &
  pids+=($!)
done
sleep $((${MINUTES:-3} * 60))
cleanup
pids=()
python3 "$HERE/comfort.py" "$OUT"
