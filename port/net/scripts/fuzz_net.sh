#!/bin/bash
# Builds the libFuzzer targets of the network messages (port/net/tests/fuzz_net.cpp, fuzz_enet.cpp) with clang,
# AddressSanitizer and UndefinedBehaviorSanitizer, into <dir> (objects in <dir>/obj, rebuilt when their source is newer).
# usage: port/net/scripts/fuzz_net.sh <dir>
#   then: <dir>/fuzz_net -jobs=4 -workers=4 -max_total_time=900 <corpus dir>   (the same for fuzz_enet)
# A seed corpus: FUZZ_SEEDS=<corpus dir> <dir>/fuzz_net (the messages the encoders make), and real ones from recordings:
#   GTA2_NET_RECORD=<file> on a server and a client, then FUZZ_RECORDING=<file> FUZZ_SEEDS=<corpus dir> <dir>/fuzz_net
set -eu
OUT=$(realpath -m "${1:?the output folder}")
cd "$(dirname "$0")/../../.."
ROOT=$PWD
NET=$ROOT/port/net
CXX=${CXX:-clang++}
CC=${CC:-clang}
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
CXXFLAGS="-g -O1 $SAN -fsanitize=fuzzer-no-link -std=gnu++20 -fms-extensions -fshort-wchar -fsigned-char -fno-strict-aliasing -w
  -include $ROOT/port/compat/prelude.hpp -DGTA2_NET_PLAY -DGTA2_PORT -DGTA2_PORT_SDL -D__NT__ -DNET_TESTDATA=\"$NET/testdata\"
  -I$ROOT/port/compat/include -I$ROOT/port/include -I$ROOT/Source -I$ROOT -I$NET -I$NET/../3rdParty/enet/include -I$NET/../3rdParty/cjson"
CFLAGS="-g -O1 $SAN -fsanitize=fuzzer-no-link -w -I$NET/../3rdParty/enet/include -DHAS_OFFSETOF=1 -DHAS_SOCKLEN_T=1 -DHAS_POLL=1 -DHAS_FCNTL=1
  -DHAS_MSGHDR_FLAGS=1 -DHAS_GETADDRINFO=1 -DHAS_GETNAMEINFO=1 -DHAS_INET_PTON=1 -DHAS_INET_NTOP=1"
mkdir -p "$OUT/obj"

# <source>: its object in $OUT/obj, compiled if missing or older than the source (headers: delete $OUT/obj)
obj() {
  local src=$1 o=$OUT/obj/$(echo "${1#$ROOT/}" | tr / _).o
  if [ ! -f "$o" ] || [ "$src" -nt "$o" ]; then
    case $src in
      *.c) nice -n 19 $CC $CFLAGS -c "$src" -o "$o" ;;
      *) nice -n 19 $CXX $CXXFLAGS -c "$src" -o "$o" ;;
    esac
  fi
  echo "$o"
}

core="$(for f in "$NET"/core/*.cpp; do obj "$f"; done) $(obj "$NET/../3rdParty/cjson/cJSON.c")"
enet=$(for f in "$NET"/../3rdParty/enet/*.c; do obj "$f"; done)
session=$(for f in session/server session/client session/round_flow session/listing session/recording session/pacing session/link_warning \
  session/env session/bot session/bot_human session/bot_nav session/bot_nn dev/arena dev/client_probe dev/server_probe cmdline engine/schema engine/sanitize \
  tests/fuzz_net_stubs; do obj "$NET/$f.cpp"; done)
nice -n 19 $CXX $CXXFLAGS -fsanitize=fuzzer -Wl,--wrap=_ZNSt13random_device9_M_getvalEv "$(obj "$NET/tests/fuzz_net.cpp")" $session $core $enet \
  -o "$OUT/fuzz_net"
echo "$OUT/fuzz_net"

# fuzz_enet: ENet's socket reads, sends and waits, its clock and its random numbers are the target's
wrap=$(for f in enet_socket_bind enet_socket_get_address enet_socket_destroy enet_socket_send enet_socket_receive \
  enet_socket_wait enet_time_get enet_host_random_seed enet_host_create; do printf -- "-Wl,--wrap=%s " $f; done)
nice -n 19 $CXX $CXXFLAGS -fsanitize=fuzzer $wrap "$(obj "$NET/tests/fuzz_enet.cpp")" $(for f in "$NET"/transport/enet_transport.cpp; do obj "$f"; done) \
  $core $enet -o "$OUT/fuzz_enet"
echo "$OUT/fuzz_enet"
