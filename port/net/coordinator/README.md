# reG2 coordinator

A small service that lists reG2 games, gives each a join code, checks whether players can reach it, and relays
WebRTC signalling between a host and its joiners. Game traffic never goes through it. One binary, state in memory
(a restart forgets every listing; servers register again with their next heartbeat), no database. The plan behind it
is "Setting up games (plan)" in [`../../docs/netcode.md`](../../docs/netcode.md).

## Running

```sh
CGO_ENABLED=0 go build -trimpath -o reg2-coordinator .
./reg2-coordinator -udp :27900 -http :27900
go test ./...
```

| Flag | Default | |
|---|---|---|
| `-udp` | `:27900` | UDP: STUN and heartbeats |
| `-probe` | `:0` | UDP address probes are sent from; a second IP of the host if it has one (see the probe) |
| `-http` | `:27900` | TCP: the HTTP API and the WebSocket signalling |
| `-real-ip-header` | none | Behind a reverse proxy (for TLS): the header holding the client's IP, e.g. `X-Real-IP` |
| `-trusted-proxy` | `127.0.0.1/32,::1/128` | The proxies whose `-real-ip-header` is believed; from any other address it is ignored |
| `-heartbeat` | `10s` | The heartbeat interval asked of servers, whole seconds from 1 s to 120 s |
| `-ttl` | `35s` | A listing without a heartbeat for this long goes, with its code |
| `-probe-interval` | `30s` | Time between probes of a listing |
| `-max-per-ip`, `-max-listings` | 4, 5000 | Listings per public IP, and in all |
| `-max-conns`, `-max-conns-per-ip` | 2000, 16 | HTTP connections in all, and per IP (not counted for `-trusted-proxy`) |

### Deployment

Copy the binary to `/usr/local/bin/reg2-coordinator` and `reg2-coordinator.service` to `/etc/systemd/system/`, then
`systemctl enable --now reg2-coordinator`. Open UDP and TCP 27900; probes go out from an ephemeral port, whose
replies a stateful firewall lets in.

UDP 27900 (STUN, heartbeats) always stays direct: a reverse proxy can't carry it, and the coordinator must see each
server's own address and port.

### Behind Caddy

Browsers on an `https` page need `wss://`, so the HTTP side goes behind a reverse proxy with TLS. With Caddy on the
same host and a domain name pointing at it:

```caddyfile
coordinator.example.org {
	@api path /servers /code/* /signal
	handle @api {
		reverse_proxy 127.0.0.1:27900 {
			header_up X-Real-IP {remote_host}
		}
	}
	handle {
		respond 404
	}
}
```

Caddy gets the certificate, and `reverse_proxy` carries the WebSocket upgrade of `/signal` as is. `header_up`
replaces any `X-Real-IP` a client sent with the address Caddy sees. The service passes `-real-ip-header X-Real-IP`,
which the coordinator believes only from `-trusted-proxy` (loopback by default), so the rate limits count each client
behind Caddy and a client talking to the port directly can't pick its IP. Caddy's connections count in `-max-conns`
but not per IP. Keep `-http :27900` while games still read the list over plain HTTP on that port, or make it
`-http 127.0.0.1:27900` once everything goes through Caddy.

## UDP wire format

Little-endian. Every message other than STUN starts with the 4 bytes `FF 52 47 32` (`\xFFRG2`) and a type byte.
ENet would read peer id 0xF52 from those bytes, beyond any peer count the game uses, so the game's ENet `intercept`
callback can claim every packet that starts with them. Strings are a length byte and that many bytes, printable
ASCII (anything else becomes `?`).

| Type | Name | Direction | Body after the type byte |
|---|---|---|---|
| 1 | Heartbeat | server to coordinator | version (u8, 1), nonce (u32), public port (u16: the router's port mapped to the server's, 0 for the heartbeat's source port), players (u8), max players (u8), flags (u8: 1 password, 2 unlisted, bits 2-3 the game type: 1 frags, 2 points, 3 tag), name (string, 32 at most), map (string, 20), build (string, 40), cookie (8 bytes, the last cookie message's, zeros before the first), then optionally the server's LAN addresses: a count (u8, 4 at most) and that many IPv4 addresses (4 bytes, port u16), then optionally the code it has (6 ASCII bytes) and the acks' host token (8 bytes) |
| 2 | Ack | coordinator to server | nonce (u32, the heartbeat's), code (6 ASCII bytes), flags (u8: 1 reachable), heartbeat interval in seconds (u8), host token (8 bytes) |
| 3 | Probe | coordinator to server | token (8 bytes) |
| 4 | Probe reply | server to coordinator | the probe's token: the probe sent back with byte 4 set to 4, to the address it came from |
| 5 | Info request | a game's server list to a server | nonce (u32), then zeros to 112 bytes |
| 6 | Info | server to the game | nonce (u32, the request's), players (u8), max players (u8), flags (u8), name, map, build (strings as the heartbeat's); never more bytes than the request |
| 7 | Punch request | a joining game to coordinator | version (u8, 1), nonce (u32), code (6 ASCII bytes), cookie (8 bytes, as the heartbeat's), its LAN addresses as the heartbeat's (3 at most), then zeros to 48 bytes |
| 8 | Punch reply | coordinator to the joining game | nonce (u32, the request's), status (u8: 0 ok, 1 no such code, 2 not IPv4), the server's address (4 bytes IPv4, port u16), then its LAN addresses as the heartbeat's (count and addresses) when the joining game has the server's public IP |
| 9 | Punch to | coordinator to server | the joining game's address (4 bytes IPv4, port u16), then its LAN addresses as the heartbeat's when it has the server's public IP |
| 10 | Punch | server to the joining game | nothing |
| 11 | Punch done | the joining game to coordinator | code (6 ASCII bytes), result (u8: 1 connected, 0 failed) |
| 12 | Cookie | coordinator to server or joining game | nonce (u32, the heartbeat's or punch request's), cookie (8 bytes) |
| 13 | Goodbye | server to coordinator | host token (8 bytes, the acks'): the listing of the source address goes at once |

- **The server** sends its heartbeats from its game socket, so the coordinator sees its public address and port (and
  its NAT keeps the mapping alive). It sends one at its start and then every interval the ack gives; bytes after the
  LAN addresses and the code are ignored. A new listing gets the code its heartbeat names when no other listing has
  it, so a game keeps its code across a coordinator restart, or when the listing that has it has the heartbeat's host
  token: a server whose NAT mapping or public IP changed keeps its code, and its old address goes. A server that ends sends a goodbye, which drops its
  listing at once. A heartbeat shorter than an ack (25 bytes) is dropped. The ack's code is the game's join
  code, its token proves to the signalling that a WebSocket is this server's host. Heartbeats come from IPv4 only.
- **The cookie** proves the heartbeat's source address is the server's own, as a source address can be spoofed. A
  heartbeat whose cookie isn't valid gets a cookie message only, 17 bytes, and changes nothing: no listing, no ack, no
  probe. The server stores the cookie and sends its heartbeat again at once with it. A cookie is an HMAC of the source
  IP and port and the minute, under a key drawn at the coordinator's start; it is valid that minute and the next, so
  every minute or two, or after the coordinator restarts, a heartbeat gets a new cookie and is sent again. A punch
  request needs one the same way, as the server's punches go to the address asking.
- **Info** (5 and 6) is between games and servers, not the coordinator: every server answers it, so the server list
  shows a real ping to the servers it lists with an address.
- **The public port**: a server whose router mapped a port to it (UPnP, or `--public-port` for a port forwarded by
  hand) names it, as its heartbeats leave from whatever port the NAT picks. The coordinator then probes and lists the
  heartbeat's IP with that port, else the heartbeat's source address; a change of it probes again.
- **The probe** comes from another UDP port than the heartbeats, so the NAT mapping the heartbeats opened doesn't let
  it in: it arrives only when the port is forwarded (UPnP or by hand) or the server has a public address. The first
  goes out with the first heartbeat's ack, then one per probe interval. A listing is reachable while one of its last
  two probes was answered. The server answers every probe at once, and a few a second at most, as a probe's source can be
  spoofed. On one IP the check
  can't catch an address-restricted NAT, which lets in any port of an IP it has sent to; `-probe` on a second IP can.
- **Hole punching** (7 to 11) joins a server its router keeps closed. The joining game sends the request from the
  socket it will connect from; the coordinator sends the server the joiner's address (9) to its heartbeat address,
  and the joiner the server's heartbeat address (8), after the server's LAN addresses when both have the same public
  IP (players in one house, whose router may not loop back to its public address); the server then gets the joiner's
  LAN addresses too, as its own firewall drops what it didn't send to first. The server sends punches (10)
  from its game socket every 150 ms for 3 s after each request, which opens its NAT to the joiner, and the joiner
  connects with ENet to each address at once, starting over (and asking again, so the server punches again) every
  2 s for 9 s. It works when at least one side's
  NAT keeps one mapping per socket (endpoint-independent mapping); two NATs that change ports per destination
  (symmetric NAT, often CGNAT) can't be punched, and there is no relay. The joiner reports the outcome (11), which the
  coordinator only logs and counts.
- **STUN**: a Binding request (RFC 5389) gets a Binding success with `XOR-MAPPED-ADDRESS`, 32 bytes for IPv4 and 44
  for IPv6, also to a bare 20-byte request as browsers and libjuice send.
- **Amplification**: to a source not proven by a cookie, the coordinator never answers with more bytes than it got,
  but for STUN, which the per-IP rate limit bounds (at most 2.2 times the bytes received from an IP, 10 a second). A
  heartbeat with a valid cookie gets the ack (25 bytes) and sometimes a probe (13 bytes), more than a short heartbeat,
  but its source has shown it is the one asking.

## HTTP API

Both answer JSON with `Access-Control-Allow-Origin: *`.

- `GET /servers`: the listed games (not the unlisted ones), the fullest first.
- `GET /code/<code>`: one game, listed or not, or 404. Unknown codes spend a budget per IP (an IPv6 /64), 30 that
  refill at one per 20 s; an IP past it gets 429 for every lookup, known codes too, so guessing from one IP finds an
  unlisted game's address about once in 40 days at worst (5000 games among 31^6 codes). A global ceiling of 200 unknown
  codes a second (bursts of 2000) answers 429 to unknown codes only, so it never stops a player whose code is right.
  Punch requests (7) with a valid cookie spend the same budgets: past an IP's, they get no answer.

```json
{"name": "Sunday game", "map": "downtown-6p", "players": 3, "max": 6, "version": "v0.9.0-abc1234",
 "code": "K7Q2MX", "address": "203.0.113.5:27920", "region": "", "reachable": true, "password": false, "mode": "frags"}
```

`address` is present only while the game is reachable. `region` is a placeholder for now.

## Signalling

A WebSocket at `GET /signal`, JSON text messages of the form
`{"type": ..., "code": ..., "token": ..., "peer": ..., "data": ..., "error": ...}`, fields left out when empty.
`data` (an SDP, an ICE candidate) is forwarded untouched.

| Type | From | |
|---|---|---|
| `host` | host | The first message: `code` and `token` (the ack's 8 bytes in hex). A second host connection for the code replaces the first |
| `join` | joiner | The first message: `code` |
| `ready` | coordinator | The host or join was accepted |
| `offer` | joiner | Forwarded to the host with the joiner's `peer` id |
| `answer` | host | With `peer`: forwarded to that joiner, without `peer` |
| `candidate` | either | As `offer` from a joiner, as `answer` from the host |
| `leave` | coordinator | To the host: joiner `peer` is gone |
| `error` | coordinator | `error` says why; after a refused hello, a lost host or an expired listing the connection closes |

The joiner makes the offer. The host connection lasts as long as the listing; a joiner's lasts 2 minutes at most, as
signalling is only needed while connecting.

## Limits

- UDP: 10 packets a second per IP (bursts of 20), answers to unproven sources no larger than requests but STUN's,
  4 listings per IP.
- HTTP: 2000 connections, 16 per IP, past which a connection is closed at once; 10 s to read and answer a request
  but the signalling's; the list encoded once a second at most.
- HTTP: 5 requests a second per IP (bursts of 20); 16 KB per signalling message, 20 a second per connection,
  500 signalling connections in all and 8 per IP, 16 joiners at once per host and 4 of them from one IP, 10 s to say
  `host` or `join`. Messages to a connection wait in its own queue; one that doesn't read is dropped once 128 KB wait
  or a write takes 5 s, without holding up the others.
- Every per-IP limit counts an IPv6 /64 as one IP. The rate limiters track 65536 IPs at most, so spoofed sources
  can't grow them without bound; past that a new IP takes the place of an arbitrary one.
