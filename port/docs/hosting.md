# Hosting a reG2 game

When you host from **Multiplayer > Host a game**, the page tells you how other players can reach your game:

- **On your network at 192.168.x.y**: players on your home network (same router, same Wi-Fi) can always join with this
  address, from **Join by address**.
- **From the internet at <IP> port <port>**: everyone can join. A public game shows in the game list, a private one is
  joined with this address.
- **Not reachable from the internet**: your router or your firewall blocks the game's port. Players on your network
  can still join. Read on to open it. When the page says your router opened its port, only the firewall is left
  (step 3).
- **No public address (CGNAT or mobile)**: your internet provider shares one address between many customers, so
  nobody can reach a game you host. Another player must host, or play on a dedicated server.

reG2 uses UDP port **27920** (27921 to 27929 when you host more than one game on the same computer: the page shows
the port).

## 1. Turn on UPnP on your router

reG2 asks your router to open the port by itself (UPnP). Most routers have it on. If the page says the game is not
reachable, open your router's settings page (often http://192.168.1.1 or http://192.168.0.1, the login is on a
sticker under the router) and turn on **UPnP** (sometimes called "UPnP IGD", "automatic port forwarding" or found
under "NAT" or "Advanced"). Then host again.

## 2. Or forward the port by hand

If your router has no UPnP, add a **port forwarding** rule in its settings (also called "virtual server" or "NAT
rule"):

| Setting | Value |
|---|---|
| Protocol | UDP |
| External port | 27920 |
| Internal port | 27920 |
| Device / internal IP | your computer's address, the one the page shows after "On your network at" |

Giving your computer a fixed address on the network (a "DHCP reservation" in the router) keeps the rule working after
a restart. [portforward.com](https://portforward.com/router.htm) has guides for most routers.

## 3. Allow reG2 in your firewall

- **Windows**: the first time you host, Windows asks whether reG2 may communicate on networks. Tick **Private** and
  **Public** networks and click **Allow access**. If you clicked Cancel, open **Windows Security > Firewall & network
  protection > Allow an app through firewall**, click **Change settings** and tick reG2 (both columns).
- **Linux**: most desktops have no firewall on. With ufw: `sudo ufw allow 27920/udp`. With firewalld:
  `sudo firewall-cmd --add-port=27920/udp --permanent && sudo firewall-cmd --reload`.
- **macOS**: if the firewall is on, allow incoming connections for reG2 when macOS asks.

## 4. Check

Host again: the page should now say **From the internet at ...**. If it still says not reachable:

- Restart the router after changing its settings.
- Check that the forwarded IP is your computer's current address.
- Some routers come behind another router (a box from your provider plus your own router): both need the port, or put
  the first one in "bridge" mode.

## CGNAT and mobile data

On 4G or 5G, many fibre and cable offers, and some apartment or campus networks, your provider gives you no public
address of your own (carrier-grade NAT). No setting on your side can open a port then. You can:

- let a friend with a reachable connection host,
- ask your provider for a public IPv4 address (some give one on request, sometimes for a fee),
- or run a [dedicated server](../packaging/server/README.md) on a rented server (a VPS).

## Questions

Ask on our [Discord](https://discord.gg/BTdbHvQWsd) or open an
[issue](https://github.com/reG2-project/reG2/issues).
