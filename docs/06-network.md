# 06. Network

Status: draft 0, 2026-11-05. Design decided here, not built. Facts about RFCs are from memory and need checking before they become requirements.

## The position

The BSD socket API is from 1983, and it models a host with one address that dials another host with one address. A modern application wants something else: to reach a *service* by name, securely, over whichever paths exist at the moment, with the machine moving between networks underneath it. Every serious platform has rebuilt this above sockets, and each application carries the cost in a library.

| Socket-era assumption | Reality | Design response |
|---|---|---|
| A host has one address | Several interfaces, IPv4 and IPv6, changing | Connect to names. Paths are the system's problem (N.5) |
| Applications choose addresses and handle DNS | Happy Eyeballs, proxies, VPNs | One call, racing done once (N.6) |
| The network is trusted | It isn't | TLS 1.3 or Noise by default. Plaintext takes a stated right (N.7) |
| Any program may open any port | Ambient authority | Grants on destinations (N.2) |
| `root` for low ports, raw sockets | A hierarchy of users | Capabilities. Ports aren't special |
| One queue, interrupt per packet | Multi-queue NICs, 2.5 to 100 Gb/s | Rings, batching, per-core flows (N.10) |
| Copy to and from a socket buffer | Copies dominate at speed | Shared packet pools, zero copy where the hardware allows (N.11) |
| Kernel stack | A bug in it is a kernel bug | A restartable user-space server (N.1) |
| Firewall as a global table | Per-application trust | Grants replace the common case (N.3) |

## Architecture

```text
  app domain                                     app domain
  ┌───────────────────────┐                      ┌───────────────┐
  │ vcore::net            │                      │ vcore::net    │
  │  Connection, Listener │                      │               │
  │  TLS 1.3, QUIC        │ ◀─ plaintext stays   │               │
  │  here, in the app ─▶  │    in this domain    │               │
  └──────────┬────────────┘                      └───────┬───────┘
             │ session + packet pool (ciphertext)        │
  ┌──────────▼────────────────────────────────────────────▼───────┐
  │ netd        IP, TCP, UDP, flows, routes, policy, accounting    │
  │  resolved   DNS       ·       netcfg  DHCP, SLAAC, link policy │
  └──────────┬─────────────────────────────┬───────────────────────┘
             │ rings                       │
      ┌──────▼─────┐               ┌───────▼──────┐
      │ rtl8125    │               │ virtio-net   │    NIC drivers: qOS shape
      └────────────┘               └──────────────┘
```

- **N.1** The network stack MUST run in user space as a restartable domain, `netd`, in audited C23 with no capability reaching storage or the display.
- **N.2** A program MUST hold a **network grant** to reach the network at all. A grant names a selector: a destination, a domain pattern, a service, loopback, or "the Internet". Listening is a separate right, naming a port or service. Grants follow CDS 5.6 and 5.7, so they are listable and revocable. A program with no grant can't resolve a name.
- **N.3** There's no global packet filter in the base system. Grants handle per-application policy, and inbound traffic reaches only an existing listener or flow. A filter for routers and gateways is out of scope for now.

### TLS in the application's domain

This is the design's main security decision. *[Adapted]*

- **N.4** TLS and QUIC MUST run in the application's own domain, in `vcore::net`, not in `netd`. `netd` carries ciphertext. So a compromise of the shared stack, which parses hostile packets from every network, reveals no plaintext and no session keys, and one application's compromise doesn't reach another's traffic. The cost is that `vcore::net` links a TLS library, which rules out a tiny binary for a networked program. Certificate verification uses the system's trust anchors, read-only from a capability.

## The interface

Valance follows the model of the IETF's Transport Services work (RFC 9622, from memory) and Apple's Network framework, reduced to what it needs.

```rust
// Reach a service. Resolution, racing, TLS and path changes happen inside.
let conn = net.connect("example.org:443", Transport::tls())?;
loop_.submit(conn.send(request));
// Completion arrives in the one wait.
```

- **N.5** The primary object is a **Connection** to a named endpoint, with a chosen transport: `tls()`, `quic()`, `noise(key)`, or `plain()`. `Listener` and `Datagram` complete the set. They are all sessions, completions arrive through the one wait (C.12), and they carry no integer descriptors.
- **N.6** Name resolution and path selection MUST be done once, in `vcore::net` and `netd`: dual-stack racing (Happy Eyeballs), address preference and fallback. An application MUST NOT need to touch a `sockaddr`. It MAY request a specific interface or address for tools that need one.
- **N.7** `plain()` needs its own right in the grant. Secure transports are the default, and verification can't be disabled by a flag: a pinned key or a private anchor is passed as a capability.
- **N.8** A Connection MUST report path events: `PathChanged`, `Degraded`, `Lost`, `Restored`, plus a cost hint (metered, constrained). QUIC migrates across a change; TCP can't, and its Connection fails with a typed reason. The library MAY reconnect if the application declared the operation idempotent.
- **N.9** Flow control comes from bounded rings (principle 4). A slow receiver stops its own flow, and that exerts TCP back-pressure on the peer. `netd` buffers are charged to the session (CDS 5.11).

## Inside `netd`

- **N.10** Run to completion from NIC queue to session ring, batched, with no per-packet system call. One worker per core or queue, with flows steered to a worker by hash, and no shared lock on the data path (AbyssBSD NETWORKING §6 for the discipline). On a single-queue NIC, one worker receives and steers.
- **N.11** Packets live in **packet pools**: Memory shared between driver, `netd` and session, with fixed-size buffers, and ownership passed by ring descriptors. It's the pattern of CDS's Frame Pools, and it shares their rules: no `map`, `unmap`, `lend` or `retire` per packet, and a peer's data is copied out or validated once before use (qOS's copy-out rule). A receive pool can't be zero-copy into an application without exposing other flows' packets, so receive is one copy into a session's pool unless the NIC can demultiplex by flow.
- **N.12** Offloads are a driver capability, used when present: checksum, TSO, GRO in software. No protocol logic depends on them.
- **N.13** IPv6 is the primary protocol. IPv4 is supported as a peer, not a mode. Required: IPv4, IPv6, ICMP, ND, SLAAC, DHCPv4, DHCPv6 where needed, TCP with SACK, window scaling, timestamps, ECN and CUBIC, plus UDP, MTU discovery, and multicast for mDNS.
- **N.14** `netd` serves a `/net` tree (R.17), showing interfaces, routes and flows, filtered to what the caller's grant allows. `ip`, `ping`, `netstat`-like tools are small programs or rc scripts over it. Control writes need a right.

### TCP: start from what exists

**Measured:** AbyssBSD-Rust's `sys/tcp` is 9,073 lines of Rust, `no_std`, with no `unsafe` in any file, BSD-2-Clause. It holds the protocol alone: control block, input, output, timers, reassembly, SACK, NewReno and CUBIC, SYN cookies and host cache. Sockets, the clock and the network arrive through traits (`Sock`, `Ctx`). It runs under `cargo test` against a simulated network where a lost SYN-ACK replays exactly. Its behaviour is validated by captures against FreeBSD.

That's almost what `netd` needs, already shaped for it. Since V-27 it is Rust and the tree is C23, so it can't be lifted as it stands: it is ported, with the Rust as the reference. So:

| Component | Source | Measured |
|---|---|---|
| TCP | AbyssBSD-Rust `sys/tcp`, ported to C23 | 9,073 lines, 0 `unsafe` files |
| IP, ICMP, ND | AbyssBSD-Rust `sys/inet`, `sys/net`, reworked | 21,246 and 10,282 lines. Shaped by FreeBSD's kernel and sockets, so less of it transfers |
| Packet buffers | New: pools instead of `mbuf` | `sys/mbuf` is 2,007 lines, kernel-shaped |
| `smoltcp` | **Not chosen for `netd`** | 7 crates, depth 3, so it passes policy. Built for embedded use: a good fit for the bootloader or a recovery environment, and a test oracle |
| TLS | Trimmed C library (e.g. BearSSL / BoringSSL subset) | Audited C/assembly under X.8. See V-13 |
| QUIC | First-party C23 over the TLS library, later | |
| HTTP/1.1 parse | First-party C23 | |
| HTTP/2 | First-party C23, if needed | |
| DNS | First-party C23, small | |
| Noise | First-party C23 over audited X25519/ChaCha20-Poly1305/BLAKE2s | |
| WireGuard | First-party C23 on Noise primitives | |

- **N.15** Ported code MUST keep its testing: the deterministic simulator and differential captures come with it. "The wire is the specification" (AbyssBSD ADR-0019) applies. Valance has no socket-compatibility duty, so only wire behaviour is compared.
- **N.16** The stack MUST run on a host against a simulated network, in CI, with loss, reordering, duplication and hostile packets, and fuzz its parsers (AC-20).

### TLS provider

`rustls`'s default provider, `aws-lc-rs`, pulls in `aws-lc-sys` and `cmake`. With `ring` it is 13 crates, and `ring` itself carries C and assembly, which are auditable as a named C dependency. RustCrypto's pure-Rust crates are shallow individually, at 13 to 18 crates with common parents, but constant-time guarantees need care. Post-quantum key exchange (X25519MLKEM768) matters for long-lived secrecy, and whether `ring` offers it needs checking (from memory it didn't). `ml-kem` is 18 crates, depth 4. The choice is V-13. Crypto never gets written from scratch by default: it is a place for reviewed, tested code.

## Supporting services

- **N.17** `resolved` is the system's DNS client: caching, encrypted upstream where available (DoT or DoH), DNSSEC validation where feasible. Per-application cache isolation, so a query's timing can't reveal another program's activity. mDNS and DNS-SD for local discovery, reached through the same `connect`.
- **N.18** `netcfg` runs DHCP, SLAAC and link policy, with its state as settings (G.15), and it reports to the Shell. Only `netcfg` holds interface control rights.
- **N.19** Time sync (G.17), update checks (G.12) and the like use grants, and hold no special path.

## Link layers

| Link | Status | Notes |
|---|---|---|
| virtio-net | First | `AbyssBSD-Rust/drivers/virtio-net` is 875 lines with no `unsafe` |
| RTL8125 family | Second: Sky1 board | Spec `realtek-rtl8125-delta` in `chinese-wall` |
| TC956x 2.5 GbE | Q8B | Spec `tc956x` in `chinese-wall` |
| USB Ethernet | Useful for bring-up | Needs the USB stack |
| **Wi-Fi** | **Unplanned** | The largest gap here: chip firmware, 802.11 management, WPA3. A laptop-class desktop needs it (V-14) |
| Cellular, Bluetooth PAN | Not planned | |

- **N.20** NIC drivers follow qOS's `serve`/`session` shape, hold their queues as Rings over Streams, and know nothing of IP.

## Failure

| Failure | What clients see |
|---|---|
| `netd` crash | Connections fail with `Gone`. Listeners are re-established by `vcore::net`. QUIC can survive it. TCP can't |
| NIC driver crash | `Degraded`, then restored. TCP survives a short gap, since the state lives in `netd` |
| Path change | Path events (N.8) |
| Revoked grant | Connection fails with `Revoked`, per CDS 5.9 |

- **N.21** Each service MUST declare this behaviour (CDS 16.13).

## Open

- V-13 TLS provider. V-14 Wi-Fi.
- Does receive need zero copy on any target NIC? Desktop NICs at 2.5 Gb/s can afford a copy. Measure first.
- Does the single kernel lock (qOS 04) permit line rate on doorbells and Lines?
- Encrypted Client Hello, and whether `rustls` supports what we'd need.
- VPN: `netd` needs a tunnel interface concept.
- Can `quinn-proto`'s dependency count fall with features off and a smaller crypto provider? Remeasure before writing QUIC ourselves.
