# Monocypher in reG2

Vendored copy of [Monocypher](https://monocypher.org) (BSD 2-clause or CC0, see `LICENCE.md`): the HMAC-SHA512 of the
coordinator's punch-to message (`port/net/session/coordinator_wire.hpp`), which the server checks.

Upstream version: 4.0.3 (tag `4.0.3`, `ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f`). Only upstream's `src/`:
`monocypher.c`/`.h` and `optional/monocypher-ed25519.c`/`.h` (SHA-512 and its HMAC). CMake settings in
`port/net/net.cmake`.

## Local changes

None.
