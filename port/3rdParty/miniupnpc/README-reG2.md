# miniupnpc in reG2

Vendored copy of [miniupnpc](https://github.com/miniupnp/miniupnp) (BSD, see `LICENSE`): opens a hosted game's port
on the router (`port/net/session/upnp.cpp`).

Upstream version: 2.3.5 (tag `miniupnpc_2_3_5`). Only the files of its static client library; CMake settings in
`port/net/net.cmake`.

## Local changes

- `src/miniupnpcstrings.h`: written by hand in place of the one upstream's build generates (`OS_STRING "reG2"`).
