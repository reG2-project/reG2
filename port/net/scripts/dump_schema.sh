#!/bin/bash
# Writes port/net/testdata/net_schema.txt, the game's network schema (engine/schema.cpp) as the fuzz targets read it
# (tests/fuzz_net_stubs.cpp), from a Linux build of the game with debug info, through gdb (none of the game runs).
# usage: port/net/scripts/dump_schema.sh <reg2 binary>
set -eu
BIN=$(realpath "${1:?the game binary}")
cd "$(dirname "$0")/../testdata"
SCRIPT=$(mktemp --tmpdir=. dump_schema.XXXXXX.py)
EMPTY=$(mktemp -d --tmpdir=. dump_schema.XXXXXX) # should the game run after all: no game folder, no player's files
trap 'rm -rf "$SCRIPT" "$EMPTY"' EXIT
cat > "$SCRIPT" <<'EOF'
import gdb
gdb.execute("set breakpoint pending on")
gdb.execute("break __libc_start_main") # the libraries initialised, none of the game's constructors run yet
gdb.execute("run")
def vec(v):
    b = v["_M_impl"]["_M_start"]
    return [b[i] for i in range(int(v["_M_impl"]["_M_finish"] - b))]
with open("net_schema.txt", "w") as out:
    for t in vec(gdb.parse_and_eval("'net::engine::NetSchema'()")["types"]):
        out.write("type %s\n" % t["name"].string())
        for f in vec(t["fields"]):
            out.write("%s %d %d\n" % (f["name"].string(), int(f["bits"]), int(f["isSigned"])))
gdb.execute("kill")
EOF
HOME=$EMPTY XDG_DATA_HOME=$EMPTY XDG_CONFIG_HOME=$EMPTY GTA2_DIR=$EMPTY GTA2_NO_MESSAGEBOX=1 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  timeout 120 gdb -batch -x "$SCRIPT" "$BIN" > /dev/null
grep -c . net_schema.txt
