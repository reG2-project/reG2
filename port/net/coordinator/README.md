# reG2 coordinator

A small service that lists reG2 games and checks whether players can reach them, as the master servers of Source or
Quake 3 do. Game traffic never goes through it, and it doesn't open routers (no hole punching, no relay): a host
opens its port with UPnP or by hand. One binary, state in memory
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
| `-udp` | `:27900` | UDP: heartbeats |
| `-probe` | `:0` | UDP address probes are sent from; a second IP of the host if it has one (see the probe) |
| `-http` | `:27900` | TCP: the HTTP API |
| `-real-ip-header` | none | Behind a reverse proxy (for TLS): the header holding the client's IP, e.g. `X-Real-IP` |
| `-trusted-proxy` | `127.0.0.1/32,::1/128` | The proxies whose `-real-ip-header` is believed; from any other address it is ignored |
| `-heartbeat` | `10s` | The heartbeat interval asked of servers, whole seconds from 1 s to 120 s |
| `-ttl` | `35s` | A listing without a heartbeat for this long goes |
| `-probe-interval` | `30s` | Time between probes of a listing |
| `-max-per-ip`, `-max-listings` | 4, 500 | Listings per public IP, and in all |
| `-deny` | none | A file of IP prefixes or addresses and name words (any case), one per line, `#` for comments: their listings are refused, and dropped when the file is read again on SIGHUP (`systemctl reload`) |
| `-max-conns`, `-max-conns-per-ip` | 2000, 16 | HTTP connections in all, and per IP (not counted for `-trusted-proxy`); an IPv6 /48 gets 4 times the per-IP cap. At the total cap a new connection takes the place of the oldest one without a request under way |

### Deployment

Copy the binary to `/usr/local/bin/reg2-coordinator` and `reg2-coordinator.service` to `/etc/systemd/system/`, then
`systemctl enable --now reg2-coordinator`. Open UDP 27900, and TCP 27900 (or Caddy's 443 instead, below); probes go
out from an ephemeral port, whose replies a stateful firewall lets in.

The log (`journalctl -u reg2-coordinator`) has a line per listing made or dropped (address, name). journald keeps it to its own limits: `SystemMaxUse=` or `MaxRetentionSec=` in
`/etc/systemd/journald.conf` bound it. To refuse a host or a name, add `-deny /etc/reg2-coordinator/deny` to
`ExecStart` with a drop-in (`systemctl edit reg2-coordinator`), then `systemctl reload reg2-coordinator` after each
change of the file.

To update: copy the old binary to `/usr/local/bin/reg2-coordinator.prev`, put the new one in its place with
`install -m 755 reg2-coordinator /usr/local/bin/` (`cp` can't write over a running binary: "Text file busy"), then
`systemctl restart reg2-coordinator`. Games list again at their next heartbeat, 10 s at most. To roll back,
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
	@api path /servers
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
field (2 here) is a minimum and the bytes past the known fields are ignored. Every message starts with the 4 bytes `FF 52 47 32` (`\xFFRG2`) and a type byte.
ENet would read peer id 0xF52 from those bytes, beyond any peer count the game uses, so the game's ENet `intercept`
callback can claim every packet that starts with them. Strings are a length byte and that many bytes, printable
ASCII (anything else becomes `?`). Types 7 to 11 (hole punching in version 1) are no longer used.

| Type | Name | Direction | Body after the type byte |
|---|---|---|---|
| 1 | Heartbeat | server to coordinator | version (u8, 2), nonce (u32), public port (u16: the router's port mapped to the server's, 0 for the heartbeat's source port), players (u8), max players (u8, 10 at most: more is taken as 10), flags (u8: bit 0 password, bit 1 private (not listed), bits 2-3 the game type: 1 frags, 2 points, 3 tag), name (string, 32 at most, trimmed; a blank one is dropped), map (string, 20), build (string, 40), cookie (8 bytes, the last cookie message's, zeros before the first) |
| 2 | Ack | coordinator to server | nonce (u32, the heartbeat's), flags (u8: bit 0 reachable, bit 1 listed), heartbeat interval in seconds (u8), host token (8 bytes), the server's public address as the coordinator sees it: IPv4 (4 bytes, network order) and port (u16, the one it probes and lists) |
| 3 | Probe | coordinator to server | token (8 bytes) |
| 4 | Probe reply | server to coordinator | the probe's token: the probe sent back with byte 4 set to 4, to the address it came from |
| 5 | Info request | a game's server list to a server | nonce (u32), then zeros to 112 bytes |
| 6 | Info | server to the game | nonce (u32, the request's), players (u8), max players (u8), flags (u8: bit 0 password), name, map, build (strings as the heartbeat's); never more bytes than the request |
| 12 | Cookie | coordinator to server | nonce (u32, the heartbeat's), cookie (8 bytes) |
| 13 | Goodbye | server to coordinator | host token (8 bytes, the acks'): the listing of the source address goes at once |

- **The server** sends its heartbeats from its game socket, so the coordinator sees its public address and port (and
  its NAT keeps the mapping alive). Every server heartbeats, public or private: the acks tell it its public address
  and whether players can reach it. It sends one at its start and then every interval the ack gives; a server waits
  only a few seconds for the ack after the first probe, so its host knows soon. A server that ends sends a goodbye,
  which drops its listing at once. A heartbeat shorter than an ack (25 bytes) is dropped. The ack's token proves a
  goodbye is this server's. Heartbeats come from IPv4 only.
- **Listed** games are the public (not private) and reachable ones: every row of the list can be joined and pinged.
- **The cookie** proves the heartbeat's source address is the server's own, as a source address can be spoofed. A
  heartbeat whose cookie isn't valid gets a cookie message only, 17 bytes, and changes nothing: no listing, no ack, no
  probe. The server stores the cookie and sends its heartbeat again at once with it. A cookie is an HMAC of the source
  IP and port and the minute, under a key drawn at the coordinator's start; it is valid that minute and the next. The
  ack to a heartbeat with the previous minute's is followed by the new cookie, so only a coordinator restart takes a
  heartbeat without a valid one. Packets with a valid cookie have their own per-IP rate limit, which spoofed ones
  can't spend.
- **Info** (5 and 6) is between games and servers, not the coordinator: every server answers it, so the server list
  shows a real ping to the servers it lists.
- **The public port**: a server whose router mapped a port to it (UPnP, or `--public-port` for a port forwarded by
  hand) names it, as its heartbeats leave from whatever port the NAT picks. The coordinator then probes and lists the
  heartbeat's IP with that port, else the heartbeat's source address; a change of it probes again.
- **The probe** comes from another UDP port than the heartbeats, so the NAT mapping the heartbeats opened doesn't let
  it in: it arrives only when the port is forwarded (UPnP or by hand) or the server has a public address. The first
  goes out with the first heartbeat's ack, then one per probe interval. A listing is reachable while one of its last
  two probes was answered. The server answers every probe at once, and a few a second at most, as a probe's source can be
  spoofed. On one IP the check
  can't catch an address-restricted NAT, which lets in any port of an IP it has sent to; `-probe` on a second IP can.
- **Amplification**: to a source not proven by a cookie, the coordinator never answers with more bytes than it got. A
  heartbeat with a valid cookie gets the ack (25 bytes) and sometimes a probe (13 bytes), more than a short heartbeat,
  but its source has shown it is the one asking.

## HTTP API

- `GET /servers`: the listed games (public and reachable), the fullest first, as JSON with
  `Access-Control-Allow-Origin: *`.

```json
[{"name": "Sunday game", "map": "downtown-6p", "players": 3, "max": 6, "version": "v0.9.0-abc1234",
  "mode": "frags", "password": false, "address": "203.0.113.5:27920"}]
```

`mode` is `frags`, `points`, `tag` or empty; `password` tells whether the game asks for one.

## Limits

- UDP: 10 packets a second per IP (bursts of 20), answers to unproven sources no larger than requests, 4 listings per
  IP.
- HTTP: 2000 connections, 16 per IP and 64 per IPv6 /48, past which a connection is closed at once; 10 s to read and answer a request;
  the list encoded once a second at most; 5 requests a second per IP (bursts of 20).
- Every per-IP limit counts an IPv6 /64 as one IP. The rate limiters track 65536 IPs at most, so spoofed sources
  can't grow them without bound; past that a new IP takes the place of one whose budget is whole again. When none is,
  the limiters of sources that can't be spoofed (HTTP, UDP with a valid cookie) refuse the new IP, so nobody gets a
  fresh budget by filling the table, and the one of unproven UDP evicts an arbitrary IP, so a spoofed flood can't
  lock out a new server.
