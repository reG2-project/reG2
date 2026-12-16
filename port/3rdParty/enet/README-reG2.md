# ENet in reG2

Vendored copy of [ENet](https://github.com/lsalzman/enet) (MIT, see `LICENSE`): the network game's transport.

Upstream version: 1.3.18, master at `5a9c537`. Only the library's sources; CMake settings in `port/net/net.cmake`.

## Local changes

Keep this list up to date: each one must be applied again on a newer upstream.

- `protocol.c`, `enet_protocol_handle_incoming_commands`: a datagram from a connecting client with the peer ID and
  session of our verify completes the connection, as the lost verify ack would have. Marked `reG2:`.
