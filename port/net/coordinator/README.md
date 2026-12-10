# reG2 coordinator

A small service that lists public reG2 games and checks whether players can reach them. Every hosted server, public or
private, sends it heartbeats over UDP: it answers each with the server's public address and whether a probe from
another port got through, and lists the public servers that are reachable at `GET /servers`. Game traffic never goes
through it. State lives in memory: a restart forgets every listing, and servers register again with their next
heartbeat. The plan behind it is "Setting up games (plan)" in [`../../docs/netcode.md`](../../docs/netcode.md).

TypeScript run directly by Node (24 or later, which strips the types itself: no build step).

| Dependency | Why |
|---|---|
| `fastify` | HTTP server: routing, timeouts, `trustProxy` for the client IP behind nginx, `inject` for tests |
| `@fastify/rate-limit` | Per-IP request limit (an IPv6 /64 as one IP) |
| `@fastify/cors` | `Access-Control-Allow-Origin: *`, so web pages can read the list |
| `pino` | JSON logs, written asynchronously with a bounded buffer |
| `lru-cache` | The UDP per-IP limits: a hard cap on the IPs tracked, whatever a spoofed flood sends |
| `ipaddr.js` | IPv4-mapped addresses and IPv6 /64 keys |
| `ms` | Durations in flags (`10s`, `1m`) |
| dev: `typescript`, `@types/node` | `npm run typecheck` (`tsc --noEmit`) |
| dev: `fast-check` | Property-based fuzz tests |

## Running

```sh
npm ci
npm start -- -udp :27900 -http :27900     # or ./src/main.ts -udp :27900 ...
npm test                                  # FUZZ_RUNS=20000 npm test for a longer fuzz
npm run typecheck
```

| Flag | Default | |
|---|---|---|
| `-udp` | `:27900` | UDP: heartbeats and goodbyes (IPv4) |
| `-probe` | `:0` | UDP address probes are sent from; a second IP of the host if it has one (see the probe) |
| `-http` | `:27900` | TCP: `GET /servers` |
| `-trusted-proxy` | `127.0.0.1,::1` | The proxies whose `X-Forwarded-For` is believed; from any other address it is ignored |
| `-heartbeat` | `10s` | The heartbeat interval asked of servers, whole seconds from 1 s to 120 s |
| `-ttl` | `35s` | A listing without a heartbeat for this long goes |
| `-probe-interval` | `30s` | Time between probes of a listing |
| `-max-per-ip`, `-max-listings` | 4, 500 | Servers per public IP, and in all (public and private) |
| `-deny` | none | A file of IPv4 addresses or prefixes and name words (any case), one per line, `#` for comments: their servers are refused, and dropped when the file is read again on SIGHUP (`systemctl reload`) |

Flags take one dash or two (`-udp :27900`, `--udp=:27900`). An address is `host:port`, `:port` for every address,
`[v6]:port`.

## Deployment (VPS, systemd and nginx)

Node 24 LTS from the distribution or NodeSource, at `/usr/bin/node`. The service runs from `/opt/reg2-coordinator`:

```sh
sudo mkdir -p /opt/reg2-coordinator
sudo cp -r package.json package-lock.json src /opt/reg2-coordinator/
cd /opt/reg2-coordinator && sudo npm ci --omit=dev
sudo cp deploy/reg2-coordinator.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now reg2-coordinator
```

Open UDP 27900 in the firewall, and TCP 80 and 443 for nginx. Probes go out from an ephemeral port, whose replies a
stateful firewall lets in. UDP 27900 always stays direct: a reverse proxy can't carry it, and the coordinator must see
each server's own address and port.

The log (`journalctl -u reg2-coordinator`) has a JSON line per server added or dropped (name, IP, port, why).
journald bounds it (`SystemMaxUse=` or `MaxRetentionSec=` in `/etc/systemd/journald.conf`). To refuse a host or a
name, add `-deny /etc/reg2-coordinator/deny` to `ExecStart` with a drop-in (`systemctl edit reg2-coordinator`), then
`systemctl reload reg2-coordinator` after each change of the file. For an abusive IP the firewall is better still (it
drops everything from it, not only its heartbeats), for example an nftables set:

```
nft add set inet filter reg2_ban '{ type ipv4_addr; flags interval; }'
nft insert rule inet filter input ip saddr @reg2_ban drop
nft add element inet filter reg2_ban '{ 203.0.113.0/24 }'
```

### Updating

```sh
sudo cp -a /opt/reg2-coordinator /opt/reg2-coordinator.prev
sudo cp -r package.json package-lock.json src /opt/reg2-coordinator/
cd /opt/reg2-coordinator && sudo npm ci --omit=dev && sudo systemctl restart reg2-coordinator
```

Servers list again at their next heartbeat, 10 s at most. To roll back, put `/opt/reg2-coordinator.prev` back in place
and restart.

### Behind nginx

nginx serves the list over HTTPS (certificate from certbot) and takes what a public HTTP server needs and the
coordinator leaves out: TLS, connection caps per IP, slow clients, header and body sizes. The example site
[`deploy/nginx-reg2-coordinator.conf`](deploy/nginx-reg2-coordinator.conf) does that:

```sh
sudo cp deploy/nginx-reg2-coordinator.conf /etc/nginx/sites-available/reg2-coordinator   # set server_name
sudo ln -s ../sites-available/reg2-coordinator /etc/nginx/sites-enabled/
sudo certbot --nginx -d coordinator.example.org
sudo nginx -t && sudo systemctl reload nginx
```

It passes only `GET /servers` to `127.0.0.1:27900`, sets `X-Forwarded-For` (and `X-Real-IP`) to the client's address,
overwriting what the client sent, and caps each IP at 16 connections and 5 requests a second (bursts of 20). The
coordinator believes `X-Forwarded-For` from `-trusted-proxy` only (loopback by default), so its own rate limit counts
each client behind nginx, and a client reaching the port directly can't pick its IP. The unit listens on
`127.0.0.1:27900` for that; use `-http :27900` instead while games still read the list over plain HTTP on that port.

## UDP wire format (v2)

Little-endian, append-only: a later wire version only adds fields at the end of a message, so the version field is a
minimum and the bytes past the known fields are ignored. Every message starts with the 4 bytes `FF 52 47 32`
(`\xFFRG2`) and a type byte. ENet would read peer id 0xF52 from those bytes, beyond any peer count the game uses, so
the game's ENet `intercept` callback can claim every packet that starts with them. Strings are a length byte and that
many bytes, printable ASCII (anything else becomes `?`). The byte vectors are in
[`test/wire_v2.txt`](test/wire_v2.txt).

| Type | Name | Direction | Body after the type byte |
|---|---|---|---|
| 1 | Heartbeat | server to coordinator | version (u8, 2), nonce (u32), public port (u16: the router's port mapped to the server's, 0 for the heartbeat's source port), players (u8), max players (u8, 10 at most: more is taken as 10), flags (u8: bit 0 password, bit 1 private (not listed), bits 2-3 the game type: 1 frags, 2 points, 3 tag), name (string, 32 at most, trimmed; a blank one is dropped), map (string, 20), build (string, 40), cookie (8 bytes, the last cookie message's, zeros before the first) |
| 2 | Ack | coordinator to server | nonce (u32, the heartbeat's), flags (u8: bit 0 reachable, bit 1 listed), heartbeat interval in seconds (u8), host token (8 bytes, for the goodbye), the server's public address as the coordinator sees it: IPv4 (4 bytes, network order) and port (u16, the one probes and the list use) |
| 3 | Probe | coordinator to server | token (8 bytes) |
| 4 | Probe reply | server to coordinator | the probe sent back with byte 4 set to 4, to the address it came from |
| 5 | Info request | a game's server list to a server | nonce (u32), then zeros to 112 bytes |
| 6 | Info | server to the game | nonce (u32, the request's), players (u8), max players (u8), flags (u8, the heartbeat's password bit), name, map, build (strings as the heartbeat's); never more bytes than the request |
| 12 | Cookie | coordinator to server | nonce (u32, the heartbeat's), cookie (8 bytes) |
| 13 | Goodbye | server to coordinator | host token (8 bytes, the acks'): the listing of the source address goes at once |

Types 7 to 11 (hole punching in v1) are gone and never reused.

- **The server** sends its heartbeats from its game socket, so the coordinator sees its public address and port (and
  its NAT keeps the mapping alive). It sends one at its start and then every interval the ack gives. A server that
  ends sends a goodbye. Heartbeats come from IPv4 only.
- **The cookie** proves the heartbeat's source address is the server's own, as a source address can be spoofed. A
  heartbeat whose cookie isn't valid gets a cookie message only, 17 bytes (a heartbeat is 27 at least), and changes
  nothing: no listing, no ack, no probe. The server stores the cookie and sends its heartbeat again at once with it. A
  cookie is an HMAC of the source IP and port and the minute, under a key drawn at the coordinator's start; it is valid
  that minute and the next. The ack to a heartbeat with the previous minute's is followed by the new cookie, so only a
  coordinator restart takes a heartbeat without a valid one. Heartbeats with a valid cookie have their own per-IP rate
  limit, which spoofed ones can't spend.
- **Info** (5 and 6) is between games and servers, not the coordinator: every server answers it, so the server list
  shows a real ping to each listed server.
- **The public port**: a server whose router mapped a port to it (UPnP, or `--public-port` for a port forwarded by
  hand) names it, as its heartbeats leave from whatever port the NAT picks. The coordinator probes and lists the
  heartbeat's IP with that port, else the heartbeat's source address; a change of it probes again.
- **The probe** comes from another UDP port than the heartbeats, so the NAT mapping the heartbeats opened doesn't let
  it in: it arrives only when the port is forwarded (UPnP or by hand) or the server has a public address. The first
  goes out with the first ack, so the host knows within a few seconds, then one per probe interval. A server is
  reachable while one of its last two probes was answered, from its IP (any port). The server answers every probe at
  once, and a few a second at most, as a probe's source can be spoofed. On one IP the check can't catch an
  address-restricted NAT, which lets in any port of an IP it has sent to; `-probe` on a second IP can.
- **Listed** means public (flag bit 1 clear) and reachable: exactly the servers `GET /servers` shows.
- **Amplification**: to a source not proven by a cookie, the coordinator never answers with more bytes than it got. A
  heartbeat with a valid cookie gets the ack (25 bytes), sometimes a cookie (17) and a probe (13), but its source has
  shown it is the one asking.

## HTTP API

`GET /servers`, with `Access-Control-Allow-Origin: *`: a JSON array of the public and reachable servers, the fullest
first, made again once a second at most. Anything else is a 404.

```json
[{"name": "Sunday game", "map": "downtown-6p", "players": 3, "max": 6, "version": "v0.9.0-abc1234",
  "mode": "frags", "password": false, "address": "203.0.113.5:27920"}]
```

`mode` is `frags`, `points`, `tag` or `""` when the server didn't say.

## Limits

- UDP: per IP, 20 packets every 2 s without a valid cookie (cookie answers, goodbyes) and 20 every 2 s with one
  (acks). Each limiter tracks 65536 IPs at most (an LRU), so spoofed sources can't grow it; past that the least
  recently seen IP is forgotten, which at worst gives that IP a fresh window. 4 servers per IP, 500 in all.
- HTTP: 20 requests every 4 s per IP (an IPv6 /64), 65536 IPs tracked at most; 10 s to read and answer a request.
  Connection caps, slow clients and TLS are nginx's (above).
