# reG2 coordinator

A small service that lists reG2 games, gives each a join code, checks whether players can reach it, and introduces
players to hosts their router keeps closed (hole punching). Game traffic never goes through it. One binary, state in memory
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
| `-udp` | `:27900` | UDP: heartbeats and punch requests |
| `-probe` | `:0` | UDP address probes are sent from; a second IP of the host if it has one (see the probe) |
| `-http` | `:27900` | TCP: the HTTP API |
| `-real-ip-header` | none | Behind a reverse proxy (for TLS): the header holding the client's IP, e.g. `X-Real-IP` |
| `-trusted-proxy` | `127.0.0.1/32,::1/128` | The proxies whose `-real-ip-header` is believed; from any other address it is ignored |
| `-heartbeat` | `10s` | The heartbeat interval asked of servers, whole seconds from 1 s to 120 s |
| `-ttl` | `35s` | A listing without a heartbeat for this long goes, with its code |
| `-probe-interval` | `30s` | Time between probes of a listing |
| `-max-per-ip`, `-max-listings` | 4, 500 | Listings per public IP, and in all |
| `-key-file` | none | The key of the codes' proofs, made at the first start; without it, a new key each start and every game gets a new code after a restart |
| `-deny` | none | A file of IP prefixes or addresses and name words (any case), one per line, `#` for comments: their listings are refused, and dropped when the file is read again on SIGHUP (`systemctl reload`) |
| `-max-conns`, `-max-conns-per-ip` | 2000, 16 | HTTP connections in all, and per IP (not counted for `-trusted-proxy`); an IPv6 /48 gets 4 times the per-IP cap. At the total cap a new connection takes the place of the oldest one without a request under way |

### Deployment

Copy the binary to `/usr/local/bin/reg2-coordinator` and `reg2-coordinator.service` to `/etc/systemd/system/`, then
`systemctl enable --now reg2-coordinator`. Open UDP 27900, and TCP 27900 (or Caddy's 443 instead, below); probes go
out from an ephemeral port, whose replies a stateful firewall lets in.

The log (`journalctl -u reg2-coordinator`) has a line per listing made, taken over or dropped (code, name, IP) and
a punch summary a minute. journald keeps it to its own limits: `SystemMaxUse=` or `MaxRetentionSec=` in
`/etc/systemd/journald.conf` bound it. To refuse a host or a name, add `-deny /etc/reg2-coordinator/deny` to
`ExecStart` with a drop-in (`systemctl edit reg2-coordinator`), then `systemctl reload reg2-coordinator` after each
change of the file.

To update: copy the old binary to `/usr/local/bin/reg2-coordinator.prev`, put the new one in its place with
`install -m 755 reg2-coordinator /usr/local/bin/` (`cp` can't write over a running binary: "Text file busy"), then
`systemctl restart reg2-coordinator`. Games keep their codes (the key in `/var/lib/reg2-coordinator/key`) and list
again at their next heartbeat, 10 s at most. To roll back,
`install -m 755 /usr/local/bin/reg2-coordinator.prev /usr/local/bin/reg2-coordinator` and restart.

UDP 27900 always stays direct: a reverse proxy can't carry it, and the coordinator must see each
server's own address and port.

### Behind Caddy

For HTTPS on the HTTP API, it goes behind a reverse proxy with TLS. With Caddy on the same host and a domain name
pointing at it:

```caddyfile
{
	servers {
		timeouts {
			read_header 3s
			read_body 10s
			write 10s
			idle 15s
		}
		max_header_size 4KB
	}
}

coordinator.example.org {
	@api path /servers /code/*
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

Caddy gets the certificate. `header_up`
replaces any `X-Real-IP` a client sent with the address Caddy sees. The service passes `-real-ip-header X-Real-IP`,
which the coordinator believes only from `-trusted-proxy` (loopback by default), so the rate limits count each client
behind Caddy and a client talking to the port directly can't pick its IP. Caddy's connections count in `-max-conns`
but not per IP, and Caddy has no connection cap of its own: the timeouts above bound slow clients, and the firewall
caps the connections per IP (as the coordinator does, 16 per IP or IPv6 /64, 64 per /48), with nftables for example:

```
tcp dport 443 ct state new meter https4 { ip saddr ct count over 16 } reject with tcp reset
tcp dport 443 ct state new meter https6 { ip6 saddr and ffff:ffff:ffff:ffff:: ct count over 16 } reject with tcp reset
```

Keep `-http :27900` while games still read the list over plain HTTP on that port, or make it
`-http 127.0.0.1:27900` once everything goes through Caddy.

## UDP wire format

Little-endian, append-only for good: a later wire version only adds fields at the end of a message, so a version
field (1 here) is a minimum and the bytes past the known fields are ignored. Every message starts with the 4 bytes `FF 52 47 32` (`\xFFRG2`) and a type byte.
ENet would read peer id 0xF52 from those bytes, beyond any peer count the game uses, so the game's ENet `intercept`
callback can claim every packet that starts with them. Strings are a length byte and that many bytes, printable
ASCII (anything else becomes `?`).

| Type | Name | Direction | Body after the type byte |
|---|---|---|---|
| 1 | Heartbeat | server to coordinator | version (u8, 1), nonce (u32), public port (u16: the router's port mapped to the server's, 0 for the heartbeat's source port), players (u8), max players (u8, 10 at most: more is taken as 10), flags (u8: bit 0 unused, 2 unlisted, bits 2-3 the game type: 1 frags, 2 points, 3 tag), name (string, 32 at most, trimmed; a blank one is dropped), map (string, 20), build (string, 40), cookie (8 bytes, the last cookie message's, zeros before the first), then optionally the server's LAN addresses: a count (u8, 4 at most) and that many IPv4 addresses (4 bytes, port u16), then optionally the code it has (6 ASCII bytes) and the acks' proof of it (8 bytes) |
| 2 | Ack | coordinator to server | nonce (u32, the heartbeat's), code (6 ASCII bytes of 23456789ACDEFGHJKMNPQRTUWXY: no 0, 1, B, I, L, O, S, V, Z), flags (u8: 1 reachable), heartbeat interval in seconds (u8), host token (8 bytes), the code's proof (8 bytes) |
| 3 | Probe | coordinator to server | token (8 bytes) |
| 4 | Probe reply | server to coordinator | the probe's token: the probe sent back with byte 4 set to 4, to the address it came from |
| 5 | Info request | a game's server list to a server | nonce (u32), then zeros to 112 bytes |
| 6 | Info | server to the game | nonce (u32, the request's), players (u8), max players (u8), flags (u8), name, map, build (strings as the heartbeat's); never more bytes than the request |
| 7 | Punch request | a joining game to coordinator | version (u8, 1), nonce (u32), code (6 ASCII bytes), cookie (8 bytes, as the heartbeat's), its LAN addresses as the heartbeat's (3 at most), then zeros to 48 bytes |
| 8 | Punch reply | coordinator to the joining game | nonce (u32, the request's), status (u8: 0 ok, 1 no such code, 2 not IPv4), the server's address (4 bytes IPv4, port u16), then its LAN addresses as the heartbeat's (count and addresses) when the joining game has the server's public IP |
| 9 | Punch to | coordinator to server | the joining game's address (4 bytes IPv4, port u16), then its LAN addresses as the heartbeat's (none unless it has the server's public IP), a sequence number (u32, from 1 for each listing) and a MAC (8 bytes: HMAC-SHA512 of everything before it, keyed by the listing's token, its first 8 bytes) |
| 10 | Punch | server to the joining game | nothing |
| 11 | Punch done | the joining game to coordinator | code (6 ASCII bytes), result (u8: 1 connected, 0 failed): counted once per punch-to its IP had for the code in the last 30 s |
| 12 | Cookie | coordinator to server or joining game | nonce (u32, the heartbeat's or punch request's), cookie (8 bytes) |
| 13 | Goodbye | server to coordinator | host token (8 bytes, the acks'): the listing of the source address goes at once |

- **The server** sends its heartbeats from its game socket, so the coordinator sees its public address and port (and
  its NAT keeps the mapping alive). It sends one at its start and then every interval the ack gives; bytes after the
  LAN addresses, the code and its proof are ignored. A server that ends sends a goodbye, which drops its listing at
  once. A heartbeat shorter than an ack (33 bytes) is dropped. The ack's code is the game's join code, its token
  proves a goodbye is this server's. Heartbeats come from IPv4 only.
- **The proof** of a code is an HMAC of it under the `-key-file` key, which the server echoes after the code in its
  heartbeats. A heartbeat naming a code with its proof gets that code back after a coordinator restart, or takes its
  listing over from another address (the server's NAT mapping or public IP changed). Without the proof, a code a
  heartbeat names is ignored, so nobody else can claim a game's code once its listing is gone.
- **The cookie** proves the heartbeat's source address is the server's own, as a source address can be spoofed. A
  heartbeat whose cookie isn't valid gets a cookie message only, 17 bytes, and changes nothing: no listing, no ack, no
  probe. The server stores the cookie and sends its heartbeat again at once with it. A cookie is an HMAC of the source
  IP and port and the minute, under a key drawn at the coordinator's start; it is valid that minute and the next. The
  ack to a heartbeat with the previous minute's is followed by the new cookie, so only a coordinator restart takes a
  heartbeat without a valid one. A punch request needs one the same way, as the server's punches go to the address
  asking. Packets with a valid cookie have their own per-IP rate limit, which spoofed ones can't spend.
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
  LAN addresses too, as its own firewall drops what it didn't send to first. The server takes a punch-to only from the
  coordinator's address, with the MAC of its listing's token and a sequence number past the last it took, so it can't
  be spoofed or replayed into punching others, and of its LAN addresses punches only a LAN's (10/8, 172.16/12,
  192.168/16, 100.64/10, 169.254/16). One joiner IP gets one punch-to per code every 2 s, and a server keeps two punch
  targets per IP at most (a new one replaces the IP's oldest), so one IP can't have a server punch many of its ports.
  The server sends punches (10) from its game socket for a few seconds after each request, which opens its NAT to
  the joiner, and the joiner connects with ENet to each address at once, asking again while it connects (so the
  server punches on) until it gives up (the timings are `enet_transport.cpp`'s and `listing.cpp`'s). It works when
  at least one side's NAT keeps one mapping per socket (endpoint-independent mapping); two NATs that change ports per
  destination (symmetric NAT, often CGNAT) can't be punched, and there is no relay. The joiner reports the outcome
  (11), which the coordinator only counts, once per punch-to: a line of totals each minute they changed, and at its
  end.
- **Amplification**: to a source not proven by a cookie, the coordinator never answers with more bytes than it got. A
  heartbeat with a valid cookie gets the ack (25 bytes) and sometimes a probe (13 bytes), more than a short heartbeat,
  but its source has shown it is the one asking.

## HTTP API

Both answer JSON with `Access-Control-Allow-Origin: *`.

- `GET /servers`: the listed games (not the unlisted ones), the fullest first.
- `GET /code/<code>`: one game, listed or not, or 404. Unknown codes spend a budget per IP (an IPv6 /64), 30 that
  refill at one per 20 s; an IP past it gets 429 for every lookup, known codes too, so guessing from one IP finds an
  unlisted game's address about once in 6 months at worst (500 games among 27^6 codes). An IPv6 /48 has 120 that refill
  at one per 5 s, so the 65536 /64s of one customer's prefix don't multiply that. Past a global ceiling of 200 unknown
  codes a second (bursts of 2000), every lookup gets 429 too, so many IPs together can't tell known codes from unknown
  ones either. Punch requests (7) with a valid cookie spend the same budgets: past one, they get no answer.

```json
{"name": "Sunday game", "map": "downtown-6p", "players": 3, "max": 6, "version": "v0.9.0-abc1234",
 "code": "K7Q2MX", "address": "203.0.113.5:27920", "reachable": true, "mode": "frags"}
```

`address` is present only while the game is reachable.

## Limits

- UDP: 10 packets a second per IP (bursts of 20), answers to unproven sources no larger than requests, 4 listings per
  IP.
- HTTP: 2000 connections, 16 per IP and 64 per IPv6 /48, past which a connection is closed at once; 10 s to read and answer a request;
  the list encoded once a second at most; 5 requests a second per IP (bursts of 20).
- Every per-IP limit counts an IPv6 /64 as one IP. The rate limiters track 65536 IPs at most, so spoofed sources
  can't grow them without bound; past that a new IP takes the place of one whose budget is whole again. When none is,
  the limiters of sources that can't be spoofed (HTTP, unknown codes, UDP with a valid cookie) refuse the new IP, so
  nobody gets a fresh budget by filling the table, and the one of unproven UDP evicts an arbitrary IP, so a spoofed
  flood can't lock out a new server.
