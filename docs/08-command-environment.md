# 08. The command environment

Status: draft 0, 2026-11-05. Decided here, built nowhere.

Valance doesn't reimplement the 1970s terminal protocols, and its shell follows Plan 9 (O-10). This document says what that means, and what replaces each thing a Unix developer takes for granted.

"Shell" is ambiguous in this project. **Desktop shell** means CDS's Shell component (CDS 4.6). **Command shell** means this document.

## Why

A terminal emulator pretends to be a DEC VT100 attached to a serial line, which itself pretended to be a teletype. To honour that pretence a system needs:

- a line discipline in the kernel or a server, with modes (`termios`);
- pseudo-terminal pairs, with a session and controlling-terminal model;
- in-band control codes, so that data can move the cursor, change the title, or on some terminals do worse;
- job control, built from signals and process groups, which exists because a teletype had one screen;
- `terminfo`, a database of the differences between hardware that no longer exists.

Plan 9 dropped all of it in the 1990s, and kept a better text environment. A window holds editable text. A program reads and writes UTF-8 lines. Because the window is a text editor, there is no line-editing library, no scrollback buffer, no copy mode. VectraOS has already walked this path: D77 removed the pty, D80 confined POSIX's shapes, and D97 put `rc` straight on the console.

## The environment

```text
 ┌ text window (a CDS client) ────────────────────────┐
 │ % ls /net                                          │  an editable text buffer.
 │ tcp  udp  dns                                      │  output is text you can select,
 │ % make test                                        │  search, edit, and run again.
 │    Compiling vcore v0.0.0                          │
 └──────┬──────────────────────────────────────┬──────┘
   cons │  Stream, plain UTF-8, line-at-a-time │ a11y tree, IME: as any CDS client
        ▼
       rc  ──spawn──▶  programs, joined by Streams
```

### Text windows

- **R.1** The system's text interface is a **text window**: an ordinary CDS client, holding an editable buffer, with a `cons` session to the program inside it.
- **R.2** A `cons` session carries UTF-8 text. Output appends at the output point. The window's input is held until a line is complete, and it's editable until then, with the keyboard, the mouse and the input method. No program does line editing.
- **R.3** Bytes are data. The window MUST NOT interpret any control sequence. `\n` ends a line and `\t` is a tab. Other C0 and C1 characters and escape sequences MUST be shown visibly, as replacement glyphs, and have no effect. So no output can move a cursor, retitle a window or forge a prompt.
- **R.4** A program MAY ask for unbuffered input and for echo off, through a control message on the session: `rawon` and `rawoff`, as Plan 9's `/dev/consctl`. Those are the only modes. There are no baud rates, parity or flow control, because there is no serial line.
- **R.5** Password entry MUST NOT use a text window. It goes through the Key service's trusted UI (G.16).
- **R.6** Full-screen text programs aren't a category. A program that wants to place things on the screen is a window, drawn with the SDK. The SDK provides a monospaced text grid for those who want one ([07](07-sdk.md), U.13), and it is drawn by API calls, not by escape codes.
- **R.7** Text windows MUST publish their text to the accessibility tree and take IME input like any CDS client (CDS 12, 13). Unix terminals are a poor citizen of both. Here they come for free, because this is a document and not a character grid.

**Colour.** Output is plain text. Tools that want structure emit it as data, and something else renders it. `gcc -fdiagnostics-format=json` and `clang` diagnostic output can be rendered richly by a build window with no in-band control. Decided for now: no styled-text side channel on `cons`. If one proves necessary, it is a separate typed session, and in-band styling remains forbidden.

### rc

- **R.8** The command shell is **rc**: the language of Tom Duff's rc, compatible with 9front's where practical. It's written first-party in C23, from the published paper and manual. NeoVectra's `lib/vx-rc` shows the approach.
- **R.9** Programs are joined by Streams. Pipelines, `$status`, here documents, and lists as the one data type all work as in rc. Commands running concurrently are ordinary, and there is no job control, because a new window is cheaper and clearer than `^Z`.
- **R.10** rc is the only scripting language the base system requires. Like every program, it stands on `vcore` alone (C.23).

### Notes

Plan 9 replaced signals with **notes**: short text messages to a process. Valance keeps the idea with native delivery.

- **R.11** A note is a short UTF-8 string delivered to a domain as a loop event (C.13). It travels one way on a `Link` the parent funds and keeps (V-22), so posting never blocks, whatever the target is doing. Unhandled `interrupt` or `hangup` ends the domain. A domain that never reaches its loop isn't interrupted politely, and its parent can end it. Only a parent can kill, and a kill reaches all descendants (qOS 04), so closing a text window ends everything started in it. Anyone else who wants a domain ended asks its parent.
- **R.12** The interrupt key in a text window posts `interrupt` to that window's note group. A note group is a set of domains held by their creator. There are no sessions, process groups or controlling terminals. Valance's own secure attention key is unrelated, and is reserved at the Input Arbiter (CDS 5.12).
- **R.13** A program's exit is a **string**, with empty meaning success, as in Plan 9. rc's `$status` holds it. There is no integer form.

### Namespaces

Plan 9's deepest idea fits capabilities remarkably well. A namespace is a private view, built by a parent and changed only by its owner. Nothing about that requires a global tree.

- **R.14** Each domain has its own namespace (C.19). A name resolves to a capability the domain was given. `bind` and `mount` edit the caller's own table, including union directories. There is no global mount table, and no root user who can see every namespace.
- **R.15** A namespace confers no authority of its own, so CDS 5.1 and 1.3 stand: a name that a domain's table doesn't contain doesn't exist for it. A well-known *spelling* such as `/bin` is a convention inside each domain's table, not a global object.
- **R.16** rc runs with `bind`, `mount` and `rfork`-style namespace copying as builtins, so a script can build a confined environment for a child in a few lines.

```rc
# Run a build that can see only this project and the toolchain.
rfork n
bind -c $home/src/app /work
bind /pkg/clang/bin /bin
unmount /net            # and no network at all
cd /work
make test
```

### The tree projection

The owner chose position **b** (V-2, closed).

Plan 9's shell is powerful because everything has a file interface: `cat /net/tcp/clone`, `echo kill > /proc/N/ctl`. Valance's services speak typed sessions (CDS §6), which rc can't reach with `cat`. There are three positions:

| Position | Meaning | Assessment |
|---|---|---|
| **a. Shell only** | rc and text windows, with commands for each service (`netctl`, `procctl`) | Smallest. Loses the point of Plan 9's shell: every service needs a command |
| **b. Typed sessions, plus a tree projection** | Services speak typed sessions. Any service MAY also serve a small `Tree` session of walkable, readable and writable names. The same authority rules apply to both | **Chosen.** Keeps CDS's typing on hot paths, and scripts can reach everything |
| **c. Everything is a file** | 9P is the system's protocol, as in NeoVectra | Coherent, proven in-house, and contradicts CDS's decisions on typed sessions, flow-control classes and typed interfaces (CDS 1.3, §6) |

- **R.17** `Tree` is one interface, in `vcore::session`: walk, open, read, write, stat, list, on names within one capability. A text-window-friendly projection is how a service exposes itself to scripts. It MUST NOT grant anything its typed interface wouldn't. Text formats are one record per line, as rc's tools expect.
- **R.18** Trees in the base system: `/proc` (domains the holder has rights over), `/net` ([06](06-network.md), N.14), `/dev/cons`, and the settings tree (G.15). `/env` is a per-namespace tree of plain data.
- **R.19** Real 9P is an adapter, not the system's protocol. A `9gate`-style server can export a `Tree` to, or import one from, another machine. This gives interoperability with 9front and Linux's `v9fs`.

### Plumbing

- **R.20** A **plumber** routes text that looks like a reference, such as `kernel/qk-arch-aarch64/main.c:42:7` or a URL, to the program that handles it, by rules the user controls. Right-clicking a compiler error in a text window opens that line in the editor. It is a session service, and a message carries an activation token (CDS 10.14), so a plumbed application may raise a window. A plumb message conveys data, never authority.

### Remote use

SSH assumes a pty, and brings in a lot of protocol. The Plan 9 equivalent is smaller.

- **R.21** A remote session is **`cpu`**: a `cons` session and namespace export carried over an encrypted transport, Noise IK, as VectraOS's D77 designed. The local machine's files appear under `/mnt/term` on the remote side, so copying, editing and logs need no second protocol. This also serves as the bring-up link to a board.
- **R.22** A host tool MUST run `cpu` from Linux and macOS during bring-up, so a developer needs only the tool and a board on the network. The host's own terminal is then simply a line-oriented client, in cooked mode.
- **R.23** An SSH *client*, for version-control remotes, needs no pty. It would be a native program, since nothing can be ported as a guest (O-5), and none is planned. An SSH server isn't provided (V-15).

### The serial console

- **R.24** A board's UART is a `cons` stream: lines of UTF-8 in and out, with no escape interpretation on our side. Developers attach with whatever is on their host. In early bring-up, rc runs on it directly, as in D97.

## What a Unix developer loses, and what replaces it

| Unix habit | On Valance |
|---|---|
| `vim`, `emacs -nw`, `nano` | A native editor window (V-19). rc's text windows suit `ed` and `sam`-style use too |
| `tmux`, `screen` | Windows. For remote persistence, a `cpu` session reattaches to a live text window (open) |
| `less`, `more` | Unnecessary: the window scrolls and searches. rio's hold mode stops a fast writer |
| `top`, `htop` | A window, or `/proc` from rc |
| `^Z`, `fg`, `bg` | A new window, or `&` |
| `readline`, history | The window edits. Earlier commands are text, and can be edited and re-sent |
| Coloured `ls`, `grep`, `clang` | Plain text, or JSON rendered by a tool |
| Progress bars | None in a text window. A tool can offer a window, or a progress object on a session |
| `ssh host` | `cpu host` |
| `sudo` | No such thing. A grant, through the powerbox (CDS 5.4) |

These are real costs and they fall on the people who will use this system, the developers, first. The trade is deliberate and owner-decided. The mitigation is doing the replacement windows well, early, and treating anything a developer reaches for daily as a first-class deliverable ([13](13-roadmap.md), M7).

## Consequences elsewhere

| Document | Consequence |
|---|---|
| [02](02-kernel-contract.md) | No terminal in the kernel. Notes need no new kernel object |
| [04](04-posix-shim.md) | Retired. There is no `isatty` and no pty symbol to be absent |
| [11](11-display-system.md) | 17.7 and 17.8 added: no emulator, even in the bridge |
| [12](12-toolchain.md) | The native debugger works in a text window (T.14). A target's stdio is Streams |
| [07](07-sdk.md) | A text-grid surface exists for those who want cells |
| [09](09-system-services.md) | Passwords are the Key service's trusted UI, not `getpass` |

## Open

- V-15: no SSH server.
- V-19: the native editor. Acme's model, a Helix-like modal window, or both?
- Does `cons` need a typed side channel for structured output? Assumed not.
- `rc`'s handling of `Stream` types other than bytes: can a pipeline carry typed records? Plan 9 says no, and rc stays with bytes for now.
