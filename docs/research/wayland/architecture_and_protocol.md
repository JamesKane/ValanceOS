# Wayland core architecture: genuine strengths and structural protocol/library limits

Status as of 2026-11-05. Current releases: libwayland 1.26.0 (2026-07-16; main is at 1.26.90), wayland-protocols 1.50 (2026-10-29).

Provenance note: gitlab.freedesktop.org's web UI blocked automated fetching (Anubis), and lists.freedesktop.org and phoronix.com returned 403 on most direct fetches. Claims cited to `gitlab.freedesktop.org/.../blob/...` or `.../commit/...` were verified by reading git clones of wayland, wayland-protocols, wlroots and weston taken 2026-11-05 (the URLs are the canonical locations, not pages I loaded). Jay, wayland-rs and Smithay were cloned from GitHub the same day. Claims cited to Phoronix, the mailing lists, KDE bugs, and GitLab MRs/issues rest on search-result excerpts, not the full page, unless stated otherwise.

Labels: **[SPEC]** = the protocol definition. **[IMPL]** = libwayland behaviour. **[FIXED]** = true earlier, since fixed or mitigated.

## What are the real architectural wins over X11, and which are proven?

### Takeaway
The durable wins are: the compositor is the display server, clients render into their own buffers with no rendering API in the protocol, surface state is double-buffered with an atomic commit, object namespaces are per client, and object creation is asynchronous. All of these have run in production for years across many independent implementations. The content-update model (a queue plus readiness constraints) is the most valuable thing to copy, but it was only written into the core spec in 2026, so a new system should start from it instead of re-deriving it. Client isolation is real but is mostly the absence of an API plus compositor policy, not an enforced mechanism.

### Cited Findings
**Compositor is the display server**
- Official rationale: under X, "the X server is now just a middle man that introduces an extra step between applications and the compositor and an extra step between the compositor and the hardware"; X cannot correctly route input to transformed windows, and it still owned the front buffer and modesetting even after handing painting to a compositing manager. Wayland transfers "control of KMS and evdev to the compositor" — [Architecture.md](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/doc/book/src/Architecture.md)
- Memory management, command scheduling and mode setting moved into the kernel, and much of the rest into libraries, leaving little for a central server to do. Display server, window manager and compositor are one process — [Wayland FAQ](https://wayland.freedesktop.org/faq.html)
- The original 2008 tagline was "every frame is perfect": applications control rendering enough to avoid tearing, lag, redrawing or flicker. Høgsberg called it "just a prototype/playground for some ideas" — [Phoronix, 2008](https://www.phoronix.com/review/xorg_wayland)

**Client-side rendering, buffer sharing**
- Wayland deliberately has no rendering API. Clients render by whatever means into a shareable buffer and tell the server what changed — [Wayland FAQ](https://wayland.freedesktop.org/faq.html)
- Buffer management is "entirely under application control"; the client must declare damage even when exchanging buffers — [Architecture.md](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/doc/book/src/Architecture.md)
- dmabuf feedback tranches let the compositor steer clients per surface, for example toward a format and target device that allow scanout on a GPU the compositor isn't compositing with — [commit 8a5cd28](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/commit/8a5cd28)

**Double-buffered state and atomic commit**
- Surface state is double-buffered: requests change pending state, and `wl_surface.commit` "atomically creates a Content Update (CU)" that goes on a per-surface queue — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml)
- Extensions add to the same transaction: `wp_linux_drm_syncobj_surface_v1` acquire points, `wp_fifo_v1` barriers and `wl_surface.get_release` callbacks are all double-buffered state applied at commit — [fifo-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/fifo/fifo-v1.xml), [linux-drm-syncobj-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml)
- Synchronized subsurfaces apply atomically with their parent. Since [commit dd8afab](https://gitlab.freedesktop.org/wayland/wayland/-/commit/dd8afab) (2026-01-22, shipped in 1.25), the core defines per-surface queues of content updates forming a DAG. A DAG is applied atomically once no constraints remain. The old "merge into parent pending state" model is retained as an allowed simpler implementation when constraints aren't supported — [Content_Updates.md](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/doc/book/src/Content_Updates.md)
- Compositors latch a content update only when its readiness requirements are met ("fences of all buffers being signalled", time constraints, FIFO barrier). Updates still apply in order — [commit-timing-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/commit-timing/commit-timing-v1.xml)

**Client isolation**
- X11: reports differ in detail. Sources describe XInput-style snooping needing no special privilege ([LinuxSecurity](https://linuxsecurity.com/features/complete-guide-to-keylogging-in-linux-part-2)), while [LWN comments](https://lwn.net/Articles/1008703/) dispute whether all keyboard events reach all clients and say the real flaw is that a client can enumerate window IDs and snoop any window. Source quality here is weak (informal commentary); I did not check the XInput2 spec.
- Sandboxing depends on compositor policy, not on the protocol: `wp_security_context_v1` lets a sandbox engine tag a connection so that "the compositor can then restrict the features" — [security-context-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/security-context/security-context-v1.xml)

**Asynchronous object creation**
- Objects are created with client-chosen `new_id`s. Creation never fails and needs no reply, which keeps the protocol asynchronous — [Paalanen, "object lifespan", 2014](http://ppaalanen.blogspot.com/2014/07/wayland-protocol-design-object-lifespan.html)

**Breadth of implementation (evidence of proof)**
- wayland-protocols governance members span GTK/Mutter, KWin, Mesa, Mir, Qt, Smithay/COSMIC, Weston, wlroots/Sway and Chromium. `wp`/`xdg` protocols need 3 member ACKs, no NACK and at least 3 open-source implementations — [MEMBERS.md](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/MEMBERS.md), [GOVERNANCE.md](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/GOVERNANCE.md)

### Inferences
- **Keep:** compositor owns KMS and input; no rendering in the protocol; client-allocated buffers; damage declared by the client; pending/commit transactions that extensions can join; readiness-gated latching; client-chosen IDs that allow pipelined creation.
- **Start from the end state:** treat each commit as an immutable content update with typed readiness constraints (fence, time, barrier) from day one. Wayland reached this model through more than a decade of retrofitting, and its spec still has to carry the legacy merge model.
- Wayland's per-connection object table already resembles a capability list: a client can act only on objects in its own ID space. The ambient-authority problem sits almost entirely in the bootstrap (registry and socket), not in the object model. A capability OS can keep the shape and replace the bootstrap.
- Isolation is "no API exists" rather than "the mechanism forbids it". Privileged functions (capture, global hotkeys, foreign toplevel lists) came back as globals gated by each compositor's policy, which is why they fragmented.

### Gaps
- I found no quantitative studies (latency, tearing or attack-surface measurements) comparing X11 and Wayland. "Proven" here means long production deployment, not measurement.
- I did not find an authoritative account of how Xwayland isolates X clients from each other.
- Compositor-crash-kills-session is a known cost of merging server and compositor, but I did not research it.

## How does the wire protocol work, and what are its limits?

### Takeaway
The wire format is a compact, untyped, ordered, asynchronous stream of 32-bit words over a Unix socket, with fds carried out of band. Its structural weaknesses are: no flow control (the only outcomes are unbounded buffering or disconnect), no per-object error path (every protocol error is fatal to the whole connection), no reply primitive, a bootstrap that cannot be versioned, and an fd side channel that couples the transport to the schema. Several limits people attribute to "the protocol" are really libwayland limits that have become de facto spec, notably the 4096-byte message cap.

### Cited Findings
**Format [SPEC]**
- Unix stream socket; 32-bit words in host byte order; 2-word header: object ID, then 16-bit size (including header) and 16-bit opcode. Arguments carry no type tag; types come from the XML. Types are int, uint, 24.8 fixed, string, object, new_id, array, fd — [Protocol.md](https://wayland.freedesktop.org/docs/book/Protocol.html)
- There is no 64-bit type, so values are split by hand: DRM modifiers as `modifier_hi/lo`, timestamps as `tv_sec_hi/lo`, syncobj points as `point_hi/lo` — [linux-dmabuf-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/linux-dmabuf/linux-dmabuf-v1.xml), [commit-timing-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/commit-timing/commit-timing-v1.xml)

**Object IDs**
- [SPEC] Client range is [2, 0xfeffffff], server range is [0xff000000, 0xffffffff], 0 is null, 1 is `wl_display`. IDs are densely packed: N is not used until N-1 has been — [Protocol.md](https://wayland.freedesktop.org/docs/book/Protocol.html)
- [IMPL] `WL_MAP_MAX_OBJECTS` is 0x00f00000 (about 15.7M) per side, and `WL_CLOSURE_MAX_ARGS` is 20 — [wayland-private.h](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-private.h)
- [SPEC] Client-created IDs are recycled only after `wl_display.delete_id`; the event's text was clarified as late as [2026-07-03](https://gitlab.freedesktop.org/wayland/wayland/-/commit/a8972e8). A wayland-devel thread notes there is no `delete_id` in the server-to-client direction, so races on server-created objects are harder — [wayland-devel, 2023](https://lists.freedesktop.org/archives/wayland-devel/2023-September/043064.html)

**Message size: spec and implementation differ**
- [SPEC] The header allows 65535 bytes. Protocol.md states no lower limit.
- [IMPL] `WL_MAX_MESSAGE_SIZE` is 4096: "If a message size exceeds this value, the connection will be dropped" — [wayland-util.h](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-util.h). This is now independent of the buffer size, deliberately: "the maximum size of a message should not depend on the buffer size chosen by the compositor" — [commit adf8461](https://gitlab.freedesktop.org/wayland/wayland/-/commit/adf8461), 2025. That commit also fixed a CPU-spinning regression: 1.23 dropped the old check, so an oversized message filled the buffer forever under level-triggered epoll. wayland-rs mirrors the cap with `MAX_BYTES_OUT = 4096` — [socket.rs](https://github.com/Smithay/wayland-rs/blob/master/wayland-backend/src/rs/socket.rs)
- Bulk data therefore goes through fds. The dmabuf format list is a read-only mmapped table of 16-byte entries, not a stream of events — [linux-dmabuf-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/linux-dmabuf/linux-dmabuf-v1.xml)

**Buffer overflow and disconnect (partially fixed)**
- [FIXED, partly] Through 1.22 connection buffers were fixed at 4 KiB, so a slow peer killed the connection. Xwayland mapping many windows and high-rate mice were the named cases. [Commit d074d52](https://gitlab.freedesktop.org/wayland/wayland/-/commit/d074d52) (libwayland 1.23, 2024-05-30) made buffers resize dynamically.
- [IMPL, current] Client buffers are "unbounded by default" — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c) (`wl_connection_create(display->fd, 0)`).
- [IMPL, current] Server-side per-client buffers still default to a 4 KiB maximum (`display->max_buffer_size = WL_BUFFER_DEFAULT_MAX_SIZE`). Exceeding the limit logs "Data too big for buffer", returns E2BIG and marks the client errored — [connection.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/connection.c), [wayland-server.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-server.c)
- Compositors must opt in. Mutter 47 raises the limit to 1 MiB ([Mozilla bug 1890074](https://bugzilla.mozilla.org/show_bug.cgi?id=1890074)). KWin also uses 1 MiB, estimated at about 30 s of unprocessed motion events ([KWin MR 6016](https://invent.kde.org/plasma/kwin/-/merge_requests/6016)). A grep of current wlroots (0.21-dev) and Weston (16.0.90) trees finds no `max_buffer_size` call, so they keep the 4 KiB default.
- Field failures: KWin "Data too big for buffer (43708 > 4096)" kicking clients ([KDE bug 458469](https://bugs.kde.org/show_bug.cgi?id=458469)); a WebKitGTK report attributed to a client not reading its socket for too long ([WebKit bug 278728](https://bugs.webkit.org/show_bug.cgi?id=278728)).
- Disconnect for a stuck connection is deliberate — [wayland MR 276](https://gitlab.freedesktop.org/wayland/wayland/-/merge_requests/276)

**Fatal error model**
- [SPEC] `wl_display.error` is "a fatal (non-recoverable) error". It names an object and an interface-defined code, but the whole connection dies. There is no recoverable per-object error — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml)
- [IMPL] A failed `wl_closure_send` on the client calls `display_fatal_error`; after `last_error` is set, requests are silently dropped — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c)
- Benign races can be fatal. If a client binds a global as it is removed, "if things go bad, your application will crash". Timer-based mitigation failed, partly because the monotonic clock can advance during sleep. The 2026 fix needs every client to ack every removal, and one that never acks accumulates "zombie globals" — [Zahorodnii, 2026-03-24](https://planet.kde.org/vlad-zahorodnii-2026-03-24-addressing-global-removal-race-in-wayland/). `wl_global_remove` (2019) was an incomplete first attempt — [commit c048101](https://gitlab.freedesktop.org/wayland/wayland/-/commit/c048101)
- Specs must carve out exceptions: linux-dmabuf says that on failures such as device hot-unplug after buffer creation, the compositor "must not raise protocol errors" — [linux-dmabuf-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/linux-dmabuf/linux-dmabuf-v1.xml)

**No request/reply**
- [SPEC] The only barrier is `wl_display.sync`, "asynchronous roundtrip", which relies on in-order delivery of requests and events — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml)
- Fallible operations must hand-roll a reply. `zwp_linux_buffer_params_v1.create` answers with `created`/`failed` events; `create_immed` instead turns failure into a possible fatal error — [linux-dmabuf-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/linux-dmabuf/linux-dmabuf-v1.xml)
- Blocking `wl_display_roundtrip` patterns cause trouble in nested code: Weston [replaced one nested call](https://code.tokarch.uk/mainnika/weston/commit/ac20d4a29347f4cc238fac7780e8911d5683417f) with an asynchronous equivalent. Paalanen doubted its thread safety in [bug 83304](https://bugs.freedesktop.org/show_bug.cgi?id=83304)

**Registry as ambient authority**
- [SPEC] `wl_registry` lists "global objects that are available to all clients". Connecting to the socket is the only entry point — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml)
- [IMPL] Filtering was retrofitted: `wl_display_set_global_filter` dates from [2017](https://gitlab.freedesktop.org/wayland/wayland/-/commit/d915447). Until [commit 69aabec](https://gitlab.freedesktop.org/wayland/wayland/-/commit/69aabec) (2026-03-05), hidden globals could be probed: a client could bind names with deliberately wrong interfaces and read expected interfaces from the error messages.
- `wp_security_context_v1` (wayland-protocols 1.32, 2023) remains staging, and it requires the sandbox engine to create the listening socket. Its description warns that nested contexts "can potentially allow privilege escalation" — [security-context-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/security-context/security-context-v1.xml)
- Identity comes from socket peer credentials (`wl_client_get_credentials`), not from something the client holds. On Darwin, xucred has no pid, so it reports 0 — [commit 67c7044](https://gitlab.freedesktop.org/wayland/wayland/-/commit/67c7044)
- Zahorodnii suggests outputs might never have been modelled as globals — [blog](https://planet.kde.org/vlad-zahorodnii-2026-03-24-addressing-global-removal-race-in-wayland/)

**Versioning**
- [SPEC] The server advertises a maximum and `wl_registry.bind` chooses. Children inherit the version from their creator, the hierarchy must be a tree, and a child's version bump forces its parent's. `wl_display` and `wl_registry` never change version — [Protocol.md](https://wayland.freedesktop.org/docs/book/Protocol.html)
- Interfaces with several parents cannot evolve: the `frozen="true"` attribute (`wl_callback`, `wl_buffer`) means "forever stuck at version 1" — [Message_XML.md](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/doc/book/src/Message_XML.md)
- `wl_fixes` exists because of this: it "fixes problems with other core-protocol interfaces that cannot be fixed in these interfaces themselves". It provides a destructor for `wl_registry`, which never had one, and `ack_global_remove`. `wl_compositor` and `wl_data_device_manager` only gained destructors in 2026 — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml), [commit bb2fda5](https://gitlab.freedesktop.org/wayland/wayland/-/commit/bb2fda5). `wl_buffer.release` was superseded by per-commit `wl_surface.get_release` for the same class of reason ([commit 7e47803](https://gitlab.freedesktop.org/wayland/wayland/-/commit/7e47803)).

**fd passing**
- [SPEC] fds travel in ancillary data in message order, and may arrive attached to any byte, so receivers must queue — [Protocol.md](https://wayland.freedesktop.org/docs/book/Protocol.html)
- [IMPL] `MAX_FDS_OUT` is 28 per sendmsg. A workaround sends a single byte to force fds out first — [connection.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/connection.c)
- Since fds aren't tagged to messages, a receiver must know each message's signature to stay aligned. The client keeps per-event fd counts for destroyed objects so that it can consume their fds — [commit 239ba39](https://gitlab.freedesktop.org/wayland/wayland/-/commit/239ba39), 2018

### Inferences
- **Flow control is the deepest flaw.** There is no credit, coalescing or event-class concept, so a slow receiver yields either memory growth or death. Moving the client to unbounded and raising server caps moved the failure rather than solving it. Native IPC should define per-channel bounds plus coalescible event classes (latest pointer position wins, for example).
- **Replace fatal-only errors** with recoverable per-object failure, keeping "connection fatal" for real violations. The global-removal saga, a race discussed [since 2013](https://lists.freedesktop.org/archives/wayland-devel/2013-November/012076.html) whose 2026 fix still depends on client good behaviour, is what you get without typed, per-object failure.
- A real reply primitive would remove the hand-rolled created/failed event pairs and most roundtrip patterns. Keep pipelining: promise-style new IDs give this without sync waits.
- **Capabilities in the message.** Kernel-transferred handles inside the message body eliminate the fd/byte desync class and let generic proxies work without schema knowledge.
- **Bootstrap:** hand clients specific capabilities at spawn. Do not offer enumerate-and-bind. Make hot-pluggable things (outputs) ordinary objects with a revocation event, not globals.
- Design the versioning escape hatch into the root object, and require destructors everywhere. `wl_fixes` shows what happens otherwise. Pick a real 64-bit type too.

### Gaps
- MR 188's final discussion and any statement of an intended long-term flow-control design could not be read (Anubis). A forum claim that this work was abandoned is contradicted by the code, which merged.
- I found no measurement of how often clients are killed by buffer limits in the field.
- Whether fd-table exhaustion by a hostile client is defended against was not checked.

## What are the complaints about XML definitions and wayland-scanner, and what did alternatives do?

### Takeaway
The XML is a good interchange format and a poor semantic specification: it captures signatures, but the real contract (double-buffering, object lifetimes, ordering, when errors fire) is English prose. Implementations in other languages keep the XML as input but replace the C output. The one fully independent stack I examined, Jay, went further and uses its own schema format, with XML converters at the edge. Full client-side independence from libwayland is blocked by the graphics ABI, not by the protocol.

### Cited Findings
- Because the wire is untyped, tools need the XML of everything they touch. Waypipe says it cannot parse all messages that the programs it connects send, and it must understand messages in order to replicate fds — [Waypipe announcement, 2019](https://lists.freedesktop.org/archives/wayland-devel/2019-June/040687.html)
- Non-C scanners needed semantics the XML didn't state: `frozen="true"` was added in 2026 because zig-wayland carried a hardcoded list of frozen interfaces — [commit a58bcd7](https://gitlab.freedesktop.org/wayland/wayland/-/commit/a58bcd7). The scanner only began enforcing it then too — [commit c0a6e73](https://gitlab.freedesktop.org/wayland/wayland/-/commit/c0a6e73)
- Generated code is coupled to the library: `wl_proxy_marshal_flags` was added in 2021 (1.19.91) to fix a marshal-then-destroy race. The marshal functions are "intended to be used by language bindings and not in non-generated code" — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c)
- scanner.c is 2,263 lines of C on Expat — [scanner.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/scanner.c)
- **wayland-rs:** two interchangeable backends, a pure-Rust `rs` and a libwayland-backed `sys` (`client_system`/`server_system`). "If your code needs to do FFI" you enable the latter, and other crates then use it automatically — [wayland-backend docs](https://docs.rs/wayland-backend/latest/wayland_backend/). The XML becomes Rust via proc macros — [wayland-scanner](https://docs.rs/wayland-scanner/latest/src/wayland_scanner/lib.rs.html). The pure-Rust goal dates from [0.21](https://smithay.github.io/wayland-rs-v-0-21.html)
- **Smithay:** defaults to the Rust backend. `use_system_lib` switches to `wayland-backend/server_system`, and the EGL `wl_display` binding code in `backend/egl/display.rs` is gated on it — [Cargo.toml](https://github.com/Smithay/smithay/blob/master/Cargo.toml)
- **wlroots:** still links libwayland-server directly — [meson.build](https://gitlab.freedesktop.org/wlroots/wlroots/-/blob/master/meson.build)
- **Jay (Rust compositor):** no libwayland call sites in `src/` (grep) and no Wayland crates in Cargo.toml. It keeps 216 hand-format `.txt` schema files in `wire/` (`request attach { buffer: id(wl_buffer) (nullable), x: i32, y: i32 }`) with `xml-to-wire`/`wire-to-xml` tools. The same generator family handles D-Bus, EI and X (`wire-dbus`, `wire-ei`, `wire-xcon`). Its buffers use 4096-byte units — [Jay repository](https://github.com/mahkoh/jay). Note: an openSUSE spec for Jay 1.9 lists `pkgconfig(wayland-client)` as a build requirement ([spec](https://build.opensuse.org/projects/X11:Wayland/packages/jay/files/jay.spec?expand=0)). I did not resolve this; it may be for a non-core tool.
- **wl-proxy** (mahkoh): Rust proxy that filters globals and rewrites messages. Protocol code comes from XML, which itself is generated from a "wayland-db" database — [docs.rs](https://docs.rs/wl-proxy/latest/wl_proxy/)
- **The hard wall:** `VkWaylandSurfaceCreateInfoKHR` takes `struct wl_display*` and `struct wl_surface*` — [Vulkan reference](https://docs.vulkan.org/refpages/latest/refpages/source/VkWaylandSurfaceCreateInfoKHR.html). A client using a Vulkan driver's WSI must therefore present libwayland's C objects.

### Inferences
- Dropping XML costs nothing architecturally. Jay shows that a compact typed IDL generating Rust works, and that one generator can serve several protocols. What matters is encoding semantics Wayland left in prose: destructor rules, double-buffered membership, errors, reply types, event coalescibility.
- Generating a machine-checkable object state model would catch the lifetime mistakes Paalanen lists at IDL time.
- A new system owns its own Vulkan WSI, so it avoids the `wl_display*` trap. It needs a new `VK_*_surface` extension or equivalent, which means writing the driver-side WSI in Mesa/your own driver stack. The surface-creation struct should carry an OS handle or capability, not a pointer into a client library's private object.

### Gaps
- I found no authoritative write-up from a Wayland maintainer listing XML/scanner complaints; this section is assembled from commits and implementations, and "complaints" is partly my framing.
- I did not check whether the `rs` backend has known behavioural differences from libwayland.

## What are libwayland's design problems (threading, event queues, C ABI, errors, lifetime races)?

### Takeaway
libwayland-client grew its thread safety by accretion: a global per-display lock, then prepare/read, then proxy wrappers, then atomic marshal-and-destroy. The fixes are sound, but the API's correct usage is subtle and long-lived races stem from the protocol itself. Object destruction is structurally racy because both sides act asynchronously on the same ID. libwayland-server has no locking at all. Rust ownership helps with the local side, but it cannot fix the protocol-level race.

### Cited Findings
**Threading and event queues**
- All marshalling takes the single `display->mutex`; readers coordinate via `reader_cond` — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c). wayland-server.c contains no pthread usage (grep), which is consistent with a single-threaded event-loop design.
- `wl_event_queue` arrived in [2012](https://gitlab.freedesktop.org/wayland/wayland/-/commit/385fe30). `wl_display_prepare_read*` is needed so that no thread reads the fd while others are preparing, and it fails with EAGAIN if the queue is non-empty — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c)
- Paalanen: prepare_read/read_events is "the only API we even think as thread-safe", and all libraries including Mesa needed to adopt it — [bug 91273](https://bugs.freedesktop.org/show_bug.cgi?id=91273). A dispatch in another thread could slip between prepare and read, so events landed in wrong queues (since fixed) — [bug 91767](https://bugs.freedesktop.org/show_bug.cgi?id=91767). He recommended one queue per dispatching thread — [wayland-devel, 2017](https://lists.freedesktop.org/archives/wayland-devel/2017-November/035751.html)
- [FIXED] Creating a proxy and then setting its queue raced with dispatch — [bug 91273](https://bugs.freedesktop.org/show_bug.cgi?id=91273) — fixed by [proxy wrappers](https://gitlab.freedesktop.org/wayland/wayland/-/commit/6d29c0d), 2016.
- [FIXED] Marshal-then-destroy race, fixed by `WL_MARSHAL_FLAG_DESTROY` — [commit 23e4a70](https://gitlab.freedesktop.org/wayland/wayland/-/commit/23e4a70), 2021.
- Issues still surface: `WAYLAND_SOCKET` handling in `wl_display_connect` isn't thread-safe (unsetenv), and this was only [documented in August 2026](https://gitlab.freedesktop.org/wayland/wayland/-/commit/bd616d4).
- Libraries sharing a connection (toolkit plus Mesa) are the reason for all this machinery; destroying a queue that still has proxies triggers a warning — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c)

**C ABI and error handling**
- Dispatch goes through libffi (`ffi_call`) using signature strings. A NULL listener slot causes `wl_abort`: "listener function for opcode %u of %s is NULL" — [connection.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/connection.c). libffi is a mandatory dependency — [meson.build](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/meson.build)
- Request-send functions return no error. Failure is latched in `last_error`, discoverable through `wl_display_get_error`/`wl_display_get_protocol_error` — [wayland-client.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-client.c)
- Server event sends likewise only set `client->error` — [wayland-server.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/wayland-server.c)
- New libwayland symbols create hard packaging coupling: KWin built against 1.23 failed at startup on an older library — [Red Hat bug 2312499](https://bugzilla.redhat.com/show_bug.cgi?id=2312499)

**Lifetime races and zombies**
- [SPEC-level] Request-based destruction: the client "silently ignores events to destroyed objects, until the server confirms that the object is truly gone". Destructor events race with client requests: "pretty much the only safe way to use destructor events is if the interface does not define any requests at all". Server-created children can leak: "If the client ignored the event, it will never tell the server to destroy that new object, and you leak in the server". Paalanen's advice: "Always make sure there is a guaranteed way to destroy all objects" — [Paalanen, 2014](http://ppaalanen.blogspot.com/2014/07/wayland-protocol-design-object-lifespan.html)
- [IMPL, FIXED] Zombies were reworked in 2017-18, replacing a singleton with per-object zombies, plugging a dispatch race and consuming fds destined for them — commits [4485ed1](https://gitlab.freedesktop.org/wayland/wayland/-/commit/4485ed1), [9744de9](https://gitlab.freedesktop.org/wayland/wayland/-/commit/9744de9), [239ba39](https://gitlab.freedesktop.org/wayland/wayland/-/commit/239ba39) (1.15 era)
- Reported open race: an event to a zombie that carries `new_id` is dropped, so the child object is never created and later messages fail with invalid new ID — [wayland issue 74](https://gitlab.freedesktop.org/wayland/wayland/issues/74). [MR 339](https://gitlab.freedesktop.org/wayland/wayland/-/merge_requests/339) proposed moving zombie management into wl_map and adding a `delete_id` request; it was unmerged as of the search excerpt, and I could not confirm current state.
- Zombies are client-only: libwayland-server treats unknown IDs as a protocol error — [wayland-devel, 2023](https://lists.freedesktop.org/archives/wayland-devel/2023-September/043064.html). Independent implementers must reproduce this: [wayrs-client](https://docs.rs/crate/wayrs-client/0.10.2/source/src/object.rs) has explicit "zombie" state.

### Inferences
- The zombie problem is not a libwayland bug; it follows from shared IDs plus asynchronous destruction with an ack in one direction only. On a capability microkernel, per-object kernel handles with kernel-delivered "peer closed" semantics solve most of this: closing your handle is local and immediate, the kernel discards in-flight messages for a closed endpoint, and no ID recycling protocol is needed.
- Any model with one channel per object trades this against losing cross-object ordering, which Wayland relies on (`sync` as barrier; a commit's references to other objects). Decide explicitly: for example, one ordered channel per client or surface group, with handles carried inside.
- Rust: make event delivery a per-consumer queue owned by the library API (one receiver per component), so the Mesa-plus-toolkit shared-connection problem cannot arise. Better still, give each library its own connection or surface-scoped capability.
- A Rust client library should return `Result` on send, not latch errors, if the transport permits synchronous failure.

### Gaps
- The current state of issue 74 and MR 339 couldn't be read (Anubis).
- No source found for measured lock contention from the global display mutex.

## What is the frame pacing and latency model, how Linux-bound is dmabuf, and how portable is Wayland?

### Takeaway
Pacing began as a best-effort hint (frame callbacks) that stops firing for hidden surfaces. This could not support blocking Vulkan FIFO semantics, which was only fixed in 2024-26 with fifo-v1 and commit-timing-v1, both still "staging" and unevenly deployed. The libwayland core is reasonably portable to Unix-like systems; the accelerated path (dmabuf, modifiers, syncobj, dev_t) is Linux DRM by name and by semantics. Non-Linux ports either import Linux DRM wholesale (FreeBSD) or skip the compositor model altogether (Haiku).

### Cited Findings
**Pacing protocols**
- `wl_surface.frame` is a "frame throttling hint". The server "should avoid signaling the frame callbacks if the surface is not visible in any way" — [wayland.xml](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/protocol/wayland.xml)
- Consequence: with FIFO, an obscured window blocks `vkQueuePresent`, "which games typically do not like". SDL reverted Wayland as default for this reason; without fifo-v1, FIFO must stall for the frame callback — [SDL commit](https://github.com/libsdl-org/SDL/commit/d7b63cc71d94588a80994db2b88e228735c61f5c). The vulkan-wsi-layer project hit the same conflict: it disabled a presentation-thread FIFO path as non-conformant, while the conformant blocking path had "a significant performance impact" — [vulkan-wsi-layer MR 121](https://gitlab.freedesktop.org/mesa/vulkan-wsi-layer/-/merge_requests/121)
- `presentation-time` (stable, v3) provides realized presentation feedback. In wayland-protocols 1.50, October 2026, it gained `fixed_rate`/`variable_rate` flags — [presentation-time.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/presentation-time/presentation-time.xml)
- `fifo-v1` (merged 2024-10-11, wayland-protocols 1.38): `set_barrier` plus `wait_barrier` make a display refresh a readiness constraint. The compositor "may clear the condition early" for forward progress, and may ignore it when off-screen. "Clients must use an additional mechanism such as frame callbacks or timestamps to ensure throttling occurs under all conditions." The constraint is ignored on synchronized subsurfaces — [fifo-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/fifo/fifo-v1.xml)
- `commit-timing-v1` (same release): `set_timestamp` means "as closely as possible to, but not before" a time, in the presentation clock domain. In-order application is preserved — [commit-timing-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/commit-timing/commit-timing-v1.xml)
- Both remain in `staging/` at 1.50, with no substantive change since merge (git log).
- Mesa 24.3 uses them for Vulkan FIFO — [Phoronix](https://phoronix.com/news/Mesa-24.3-Vulkan-FIFO). Mutter merged both in January 2025 for GNOME 48 — [Phoronix](https://www.phoronix.com/news/GNOME-Mutter-Wayland-Timing). KWin: fifo-v1 in Plasma 6.4 — [KDE bug 491219](https://bugs.kde.org/show_bug.cgi?id=491219); commit-timing merged about 2026-09-08 and targeted at Plasma 6.8 — [Phoronix](https://phoronix.com/news/KDE-KWin-Wayland-Commit-Timing). Stable-release shipment unconfirmed. Weston has both in tree. wlroots main (2026-11-02) has neither (grep). Jay lists both — [features.md](https://github.com/mahkoh/jay/blob/master/book/src/features.md). NVIDIA added fifo-v1 for Vulkan in the 580 beta, August 2025 (Phoronix headline via [search](https://www.phoronix.com/search/KWin); not read in full).

**dmabuf and modifiers**
- `linux-dmabuf` was marked stable 2023-10-10 but retains `zwp_` names, now v6 — [linux-dmabuf-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/linux-dmabuf/linux-dmabuf-v1.xml)
- Linux leakage in the protocol: `dev_t` carried as an array, DRM fourcc and modifiers, a "kernel-side dma-buf implementation" dependency, and DRM syncobj naming.
- Multi-GPU was still being solved in 2026: without device advertisement, clients could only allocate and attempt import, retrying with other formats; imports might trigger kernel copies. Fixed in v6, wayland-protocols 1.49 — [commit 1571cf6](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/commit/1571cf6)
- `--no-gpu` in waypipe blocks protocols like linux-dmabuf because they need render nodes — [waypipe(1)](https://man.archlinux.org/man/waypipe.1.en.txt)

**Portability**
- libwayland: `sys/epoll.h`, `signalfd`, `timerfd` in event-loop.c; FreeBSD and OpenBSD use the `epoll-shim` userspace library — [meson.build](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/meson.build), [event-loop.c](https://gitlab.freedesktop.org/wayland/wayland/-/blob/main/src/event-loop.c)
- FreeBSD also had a broken MSG_CMSG_CLOEXEC until 13.x (build check in meson.build). Darwin portability commits (ppoll, CLOEXEC fallbacks, LOCAL_PEERCRED) landed only in [August 2026](https://gitlab.freedesktop.org/wayland/wayland/-/commit/eb098bc), by Apple's Jeremy Huddleston Sequoia.
- **FreeBSD:** ports Linux DRM drivers one Linux version at a time, AMD and Intel only, now at 6.12 LTS with instabilities in i915 and amdgpu — [status report Q2 2026](https://www.freebsd.org/status/report-2026-04-2026-06/drm-drivers/). `DRM_IOCTL_SYNCOBJ_EVENTFD` and `DMA_BUF_IOCTL_{EXPORT,IMPORT}_SYNC_FILE` were pending and "apparently required to allow the use of wlroots-based Wayland compositors with the Vulkan API", and "wlroots will need a patch as well because it only expects these features on Linux" — [status report Q3 2025](https://www.freebsd.org/status/report-2025-07-2025-09/drm-drivers/). I found no 2026 update on those.
- **Haiku:** X512's layer has no server process: the "compositor" loads as an add-on inside each client, with a modified libwayland-client that keeps ABI compatibility. `wl_surface_commit` maps to `BView::SetViewBitmap()` — [Haiku forum](https://discuss.haiku-os.org/t/my-progress-in-wayland-compatibility-layer/12373), [HaikuDepot](https://depot.haiku-os.org/__multipage/pkg/wayland_server). GTK3 used it from R1 Beta 4 — [Phoronix](https://www.phoronix.com/news/Haiku-R1-Beta-4)
- **Redox (Rust microkernel):** Smithay's Smallvil and GTK3 ported, but "performance on Redox is not adequate" — [This Month in Redox, Nov 2025](https://redox-os.org/news/this-month-251130/). No 2026 update found.
- **Fuchsia (capability OS):** a Rust Wayland bridge served Wayland messages over Zircon channels — [bridge main.rs](https://fuchsia.googlesource.com/garnet/+/66e1924c2a18c92594644cfa392bf02cb568984d/bin/wayland/bridge/src/main.rs), launched as a separate component — [dispatcher](https://fuchsia.googlesource.com/fuchsia/+/a8b1df8/sdk/lib/virtualization/scenic_wayland_dispatcher.cc). Older Garnet-era sources; current state not checked. It appears to have served guest VMs, not Fuchsia's native UI stack.

### Inferences
- Copy the pacing end state: FIFO, mailbox and timed presentation are constraints on content updates, with presentation feedback as the primary clock. Make "the surface is not visible" an explicit state that the WSI can react to, so that present never blocks indefinitely on a compositor heuristic. The forward-progress caveat in fifo-v1 shows that this has to be specified, not assumed.
- None of the protocols I read exposes a compositor latch deadline to clients. The frame-callback text merely says the server "should give some time". A new protocol could publish predicted deadlines and let clients schedule against them.
- For a non-Linux system, reuse the buffer concepts (fourcc-like format, modifier tuple, plane layout, allocation constraints, tranche feedback), but use your own handle types. Modifier/format lists are the portable idea; `dev_t`, render nodes and dma-buf fds are not.
- Porting evidence argues against adopting Wayland as the native protocol on a capability microkernel. Every non-Linux port either imports the Linux graphics stack or rewrites the bottom layer. Fuchsia's bridge suggests the sensible role: a compatibility shim, not the native interface.
- A compatibility bridge would need to synthesize fd semantics (`wl_shm` mmap fds, keymap fds, dmabuf) from native handles, which is non-trivial.

### Gaps
- OpenBSD, NetBSD and illumos experience was not researched. Darwin commits have no public rationale that I found.
- I found no first-hand 2026 report on the overall quality of FreeBSD Wayland desktops; a third-party guide exists but is unverified.
- I found no latency measurements comparing FIFO/commit-timing against frame-callback pacing.

## What was the implicit sync problem, what is the NVIDIA history, and what is the state in late 2026?

### Takeaway
Implicit sync let the kernel order GPU access through the buffer, which matched GL and dma-buf but not Vulkan, and which NVIDIA's proprietary driver never implemented. The protocol fix (linux-drm-syncobj-v1) landed in March 2024 and the NVIDIA driver side in mid-2024. By late 2026 it appears largely resolved on mainstream stacks (I could not confirm that every glitch is gone), though the protocol is still formally staging and Linux-specific, and NVIDIA is still tuning and fixing around it. For a new system, the lesson is simply to make explicit timeline sync the only model.

### Cited Findings
**The problem**
- Vulkan is explicit; Linux window systems relied on the kernel ordering jobs touching a shared buffer. Wayland assumed a surface was ready at `wl_surface.commit`. Vulkan drivers typically disable implicit sync because the kernel cannot tell which queues need ordering, cannot tell reads from writes, and cannot see through sub-allocation or bindless access — [Collabora (Ekstrand), 2022](https://www.collabora.com/news-and-blog/blog/2022/06/09/bridging-the-synchronization-gap-on-linux/)
- Interop bridge: dma-buf sync-file export/import ioctls let Vulkan drivers look implicit to the compositor. Rolled out this way because Linux components are versioned independently — [Collabora](https://www.collabora.com/news-and-blog/blog/2022/06/09/bridging-the-synchronization-gap-on-linux/), [kernel commit](https://gitlab.freedesktop.org/drm/misc/kernel/-/commit/594740497e998d30477ab26093bfb81c28cd3ff1)
- Compositor-side cost: implicit sync meant picking the newest buffer, possibly still busy, and dropping a frame. Most compositors fixed this using the interop mechanism about 2022-24 — [Hugl, 2024-04-05](https://zamundaaa.github.io/wayland/2024/04/05/explicit-sync.html)

**NVIDIA**
- The proprietary driver doesn't support implicit sync, and neither common compositors nor NVIDIA supported the first explicit protocol (`linux-explicit-synchronization-unstable-v1`, based on sync files). Results: flicker and frame-pacing problems. On Wayland the driver delayed commits until rendering finished, which conflicts with how Wayland graphics APIs should work and can cause serious issues in extreme cases; Xwayland copies still glitched. Being a race, it varied by app, hardware, driver, kernel and compositor — [Hugl, 2024](https://zamundaaa.github.io/wayland/2024/04/05/explicit-sync.html)
- The old protocol required submitting GPU work to the kernel before sharing a fence; the new one lets apps create and share sync primitives in advance — [Hugl, 2024](https://zamundaaa.github.io/wayland/2024/04/05/explicit-sync.html). Performance gains were expected to be small: the driver of this was correctness on NVIDIA.

**Protocol**
- `linux-drm-syncobj-v1` merged and released 2024-03-20 in wayland-protocols 1.34 — [commit ae9ed7a](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/commit/ae9ed7a). MR implementations included wlroots — [MR 90](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/90)
- Semantics: the client supplies an acquire timeline point (wait before sampling) and a release timeline point (signalled by the compositor), double-buffered with the attach. Compositor may then ignore implicit sync, and `wl_buffer.release` delivery "becomes undefined". Guaranteed for dmabuf buffers. Violations are fatal errors — [linux-drm-syncobj-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml)
- Timelines are imported as DRM syncobj fds, so the protocol is "tied to the Linux DRM synchronization object framework" — same source.
- Status: still `staging/`, still v1, and the file has had only a metadata change since merge (git log, 2026-11-05). In practice it's a stable ABI despite the "testing phase" warning text.
- Portable companion: `wl_surface.get_release` (core v7, libwayland 1.25) gives per-commit release events without needing Linux fences. It "supersedes wl_buffer.release" — [commit 7e47803](https://gitlab.freedesktop.org/wayland/wayland/-/commit/7e47803)

**Deployment**
- Mutter merged it right after the protocol — [Phoronix](https://www.phoronix.com/news/GNOME-Linux-DRM-Sync-Obj-v1). Explicit sync for DRI3/Present and Xwayland merged in the same period — [Phoronix](https://phoronix.com/news/Explicit-GPU-Sync-XWayland-Go). The Xwayland capability is exposed only when the compositor supports the protocol — [xserver MR 1567](https://gitlab.freedesktop.org/xorg/xserver/-/merge_requests/1567)
- NVIDIA 555.58 was the stable release with explicit sync on Wayland (mid-2024), via egl-wayland — [9to5Linux](https://9to5linux.com/nvidia-555-58-linux-graphics-driver-released-with-explicit-sync-on-wayland), [egl-wayland commit](https://github.com/NVIDIA/egl-wayland/commit/4f4544a40af659131d1a95c01250c20e6967b2b2)
- Current: NVIDIA 620.70.06 (first R620 release, 2026-11-04) improves explicit sync performance in high-frame-rate workloads and fixes Vulkan flicker on Wayland with device groups on multi-GPU systems — [Phoronix](https://www.phoronix.com/news/NVIDIA-620.70.06-Linux-Driver) (search excerpt), [TechniqWorld](https://www.techniqworld.com/software/nvidia-launches-version-6207006-linux-driver/)
- wlroots has `wlr_linux_drm_syncobj_v1.c`. A grep of current Weston's `libweston/` finds no syncobj support (Weston has the older explicit-sync work), which is worth a check before relying on it.
- Async waiting on timelines needs a kernel primitive: FreeBSD's port needed `DRM_IOCTL_SYNCOBJ_EVENTFD` — [FreeBSD Q3 2025](https://www.freebsd.org/status/report-2025-07-2025-09/drm-drivers/)

### Inferences
- The saga cost several years because three independently released parties (kernel, compositors, NVIDIA) needed a coordinated change and the protocol had baked implicit sync in as an unstated assumption. A vertically designed OS doesn't have this problem, as long as sync is in the first version.
- Design: timeline semaphores as first-class capabilities, with acquire/release points on every content update. This maps directly to Vulkan timeline semaphores. Compositor waits must be asynchronous, integrated in the event loop, so a client that never signals stalls only its own surface.
- `wl_surface.get_release` shows that release must be per-commit, not per-buffer. Adopt that from day one.
- Avoid two sync paths (Wayland now has implicit, sync-file, syncobj and plain release) if your driver stack is new.

### Gaps
- I could not read NVIDIA's own R620 release notes; the 620.70.06 details are from Phoronix (excerpt) and a secondary article.
- I could not confirm which Mutter/KWin/wlroots stable release first shipped syncobj, or whether all Xwayland/NVIDIA glitches are gone. The Hyprland and "Wayland vs X11 in 2026" pages surfaced were not assessed.
- wait-before-signal handling and hostile-client (never-signalled fence) behaviour across compositors was not found in any source; the "only stalls its own surface" point follows from readiness-gated latching but is unmeasured.
- Whether user-mode GPU queues change the dma-fence model was not resolved; searches returned only 2021-era RFCs.
