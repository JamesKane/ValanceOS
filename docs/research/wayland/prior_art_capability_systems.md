# Prior Art: Display and GUI Systems on Capability-Based, Microkernel and Non-Linux Architectures

Status as of 2026-11-05. Target context: a Vulkan-accelerated desktop for a capability-based microkernel OS, in Rust, with native IPC instead of XML-generated protocol code.

Method note: many web pages were read through a summarising fetch tool; repository state, Vulkan registry data, the EROS and Nitpicker papers and the Android, Genode and Fuchsia source or docs were read directly with curl/pdftotext. Anything not traced to a source is in Inferences or Gaps. Lines marked "background, not re-verified" are from prior knowledge.

## What is each system's architecture, authority model, IPC and buffer-sharing mechanism?

### Takeaway
Only Fuchsia combines kernel-handle capabilities with a production GPU compositor. Genode has the best authority decomposition but CPU-oriented pixel paths. EROS EWS and Nitpicker both explicitly deferred GPU acceleration, and that deferred problem is exactly what this project must solve.

### Cited Findings

#### Fuchsia (Scenic, Flatland, sysmem, Magma)
- Status: fuchsia.git is active, with a commit on 2026-11-05 ([log](https://fuchsia.googlesource.com/fuchsia/+log/refs/heads/main)), and release notes run through F31 ([release notes](https://fuchsia.dev/whats-new/release-notes)).
- Gfx is gone from Scenic at HEAD. `src/ui/scenic/lib/` holds allocation, display, flatland, focus, input, scheduling, screen_capture, screenshot and view_tree, with no gfx directory ([tree](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/ui/scenic/lib/)). The concepts page still calls Gfx "deprecated", so it is stale ([Scenic docs](https://fuchsia.dev/fuchsia-src/concepts/ui/scenic)).
- Scenic owns a global scene graph, decides per frame between direct scanout and GPU composition, renders with Vulkan only "if necessary", and is the sole display controller client ([Scenic overview](https://fuchsia.googlesource.com/fuchsia/+/a99efc17ab190b6e11ba3eb198e19c427ddb09aa/docs/concepts/ui/scenic/index.md)).
- Flatland is a 2D layer protocol: commands enqueue on the server and `Present()` commits them. Each session runs on its own dispatcher so sessions cannot affect each other's submissions ([Flatland doc](https://fuchsia.googlesource.com/fuchsia/+/e669633b7e3f70baf97732fccdfa43f4de4ce64d/docs/concepts/ui/scenic/flatland/index.md)).
- Flow control is credit-based: one implicit present credit, `OnNextFrameBegin` returns a credit delta, and Present without credit yields `NO_PRESENTS_REMAINING`. Any error closes the channel ([flatland.fidl](https://fuchsia.googlesource.com/fuchsia/+/main/sdk/fidl/fuchsia.ui.composition/flatland.fidl)).
- View*Tokens are non-clonable kernel objects used only to pair a parent Viewport with a child View at creation ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md)).
- ViewRef and ViewRefControl are the two ends of an eventpair. The ViewRef is freely clonable with signal rights removed. ViewRefControl is unique and shares fate with the View, so destroying the View sends `ZX_EVENTPAIR_PEER_CLOSED` to all ViewRef holders. Two ViewRefs to one View share a KOID ([view_ref.fidl](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/sdk/fidl/fuchsia.ui.views/view_ref.fidl)).
- sysmem: an initiator creates a token and duplicates it per participant. Allocation happens only after all participants bind and set constraints, one VMO per buffer. Buffers are freed only after VMO handles, mappings, child VMOs, hardware pins and channels are gone ([sysmem overview](https://fuchsia.googlesource.com/fuchsia/+/main/docs/development/graphics/sysmem/concepts/sysmem.md)).
- Scenic's Allocator adds an eventpair export/import token pair. Flatland joins the negotiation with Vulkan and display constraints, so buffers can be used directly by either ([Life of a Flatland image](https://fuchsia.dev/fuchsia-src/concepts/ui/scenic/life_of_a_flatland_image)). A stolen token only lets the thief present the image, not read or modify it ([RFC-0161](https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0161_scenic_allocator)).
- Magma splits a per-app client driver (compiles IR, builds command buffers) from a privileged system driver (msd) that programs hardware. Two Zircon channels per connection give a feed-forward primary path and a notification path; buffers are VMOs and semaphores are Zircon events ([Magma design](https://fuchsia.googlesource.com/fuchsia/+/main/docs/development/graphics/magma/concepts/design.md)).
- Magma display support is a non-goal, shared objects are referenced by KOID, each connection gets a private GPU address space managed by the client, and hardware is expected to be resilient because client programs are not validated ([RFC-0198](https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0198_magma_api_design)).
- Drivers at HEAD: msd-arm-mali, msd-arm-mali-csf, msd-intel-gen, msd-virtio-gpu, msd-vsi-vip, plus gfxstream-vulkan ([tree](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/graphics/drivers/)). Magma supports only UMA devices per the porting guide ([search summary of porting guide](https://fuchsia.dev/fuchsia-src/development/graphics/magma/concepts/porting)).
- FIDL churn is real: in `fuchsia.ui.composition`, several Flatland methods are marked deprecated at API level 33 and others are added at HEAD ([FIDL reference](https://fuchsia.dev/reference/fidl/fuchsia.ui.composition)).
- Product status is weakly sourced. Fuchsia shipped on the first-gen Nest Hub, but the available 2025-26 commentary is low quality ([googlewatchblog, 2025](https://www.googlewatchblog.de/2025/03/fuchsia-ist-tot-googles-neues-betriebssystem-wird-nicht-mehr-gebraucht-verliert-alle-geraete-und-plattformen/)).

#### Genode and Sculpt
- Status: Sculpt OS 26.10 (2026-10-30) is the first to default to Genode's own microkernel, drops XML, and moves Linux-based driver components from 6.12 to 6.18 ([Genode news](https://genode.org/news/sculpt-os-release-26.10); [OSNews](https://www.osnews.com/story/146275/sculpt-os-26-10-releases/)). It ships for PC, PinePhone and MNT Reform ([Sculpt download](https://genode.org/download/sculpt)).
- Nitpicker has two object types, buffers and views. Buffers are client-provided shared memory; there is no window concept. Clients have private name spaces, and only Nitpicker knows the global stacking order. The 2005 implementation was 1,500 lines ([Feske and Helmuth 2005](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)).
- The 2020 rework inverted dependencies. Nitpicker provides Gui, Capture and Event services, and drivers are its clients, because the Intel framebuffer driver had over 122,000 lines against about 3,000 for nitpicker. A goal was that applications survive driver failures ([release notes 20.08](https://genode.org/documentation/release-notes/20.08)).
- Policy is label-driven: session labels select a `<policy>` by longest match, which assigns a domain with layer, label visibility, focus policy and origin ([nitpicker README](https://raw.githubusercontent.com/genodelabs/genode/master/repos/os/src/server/nitpicker/README)).
- The GUI session aggregates a dataspace framebuffer, an input stream and views. Backing store must be provided as session quota ([Genode Foundations 25.05](https://genode.org/documentation/genode-foundations-25-05.pdf)).
- The window manager is a Nitpicker client that also implements the Nitpicker interface. It delegates to a sandboxed layouter (never sees app input or pixels) and decorator (draws through a virtualised session). Both window manager and nitpicker are under 3,000 lines each ([release notes 14.08](https://genode.org/documentation/release-notes/14.08)).
- 24.08 moved view IDs to client allocation to reduce client/server error conditions ([release notes 24.08](https://genode.org/documentation/release-notes/24.08)).
- 24.11 added atomic blit and panning, a tickless driver, and label-based panorama assignment; vsync-driven capture was still being added to the Intel driver at that time ([release notes 24.11](https://genode.org/documentation/release-notes/24.11)).
- GPU multiplexer (17.08): clean-slate Intel Gen8 render-engine driver of about 4,200 lines versus about 78,000 for client-side Mesa i965. Each session gets a hardware context, PPGTT and aperture slice, and clients donate memory and capability quota. It was labelled experimental and handled only rendering ([release notes 17.08](https://genode.org/documentation/release-notes/17.08)).
- Later GPU history: Vivante and Intel Gen9+ in 21.11, 12th-gen Intel in 22.11, Mali-400 in 22.08, Alder Lake in 25.11 ([release notes index](https://genode.org/documentation/release-notes/index)). Current Mesa is 24.0.8 with the Iris driver ([25.11](https://genode.org/documentation/release-notes/25.11)). The 26.04 Sculpt docs still call GPU support very recent and not intensively tested ([Sculpt 26.04](https://genode.org/documentation/articles/sculpt-26-04)).

#### Arcan
- Status: 0.7.1 (2025-12-27) is the latest tagged release, with no 1.0 yet. NLnet funds part of the work and the author is reducing the remaining roadmap ([arcan-fe.com](https://arcan-fe.com/)).
- SHMIF is a shared page with metadata, two event rings, and dynamically sized audio/video regions. Sockets carry only signalling and handles; semaphores handle blocking. The server polls queues to avoid priority inversion and merges or drops low-value events under saturation ([SHMIF wiki](https://www.github.com/letoram/arcan/wiki/Shmif)).
- Stahl frames SHMIF as a privilege barrier built only from shared memory and synchronisation primitives, with a static, lock-stepped event data model derived from single-user desktop needs and checked against X11 and Android clients ([Arcan as OS design](https://arcan-fe.com/2021/09/20/arcan-as-operating-system-design/)).
- Clients start with reduced capabilities. Subsegment requests are rejected by default to prevent DoS and UI redressing, and each named connection point can have different rules ([SHMIF wiki](https://www.github.com/letoram/arcan/wiki/Shmif)).
- A12 is the network protocol. Recent work covers ML-KEM key exchange, connection resumption, casting and directory links ([arcan-fe.com](https://arcan-fe.com/)).
- Durden is a Lua window manager ("appl"); the Lua VM can be rebuilt while clients persist ([crash-resilient compositing](https://arcan-fe.com/2017/12/24/crash-resilient-wayland-compositing/)).
- Stahl's Wayland critiques: the protocol has no way to tell a client what to do after compositor loss, and wayland-server is unsuitable for privileged processes because it is memory- and thread-unsafe ([2017 post](https://arcan-fe.com/2017/12/24/crash-resilient-wayland-compositing/)). In 2021 he called the spec "woefully incomplete, then seriously confused" ([2021 post](https://arcan-fe.com/2021/09/20/arcan-as-operating-system-design/)). These are opinionated claims from a competing project.
- He also criticises generic IDL approaches, listing MIDL, CORBA, Fuchsia IDL, D-Bus, Wayland and Binder together ([2026 post](https://arcan-fe.com/2026/01/26/arcan-explained-a-browser-for-different-webs/)). A wlroots/sway maintainer's rebuttal treats common Wayland complaints as misconceptions ([secondary summary](https://engineered.at/articles/wayland-misconceptions-debunked)).

#### Redox OS Orbital
- Orbital bundles display server, window manager and compositor. It was chosen over Wayland and X11 for simplicity on an immature API. GUI programs cannot read other windows' input or contents ([Redox book](https://doc.redox-os.org/book/graphics-windowing.html)).
- There is no hardware acceleration. vesad uses the firmware framebuffer, ihdgd does Intel modesetting, and rendering is LLVMpipe/Lavapipe through a Redox backend in a Mesa fork. Orbital also supports the libdrm API to reduce porting effort ([Redox book](https://doc.redox-os.org/book/graphics-windowing.html)).
- 2026 progress: Intel modesetting driver begun in January ([Phoronix](https://phoronix.com/news/Redox-OS-Own-Intel-GPU-Driver)); X11 work ([Phoronix](https://www.phoronix.com/news/Redox-OS-Implementing-X11)); GTK3 backend and fractional scaling in June ([Phoronix](https://phoronix.com/news/Redox-OS-June-2026)). The book says Tiger Lake and later, whereas the search summary of Phoronix's January report says Kaby Lake and Tiger Lake.

#### seL4, CAmkES, sDDF, Qubes
- sDDF now has a GPU device class: `include/sddf/gpu/{events,gpu,queue}.h`, `drivers/gpu/virtio`, and `gpu/components`. Its requests mirror virtio-gpu 2D (resource create, attach backing, set scanout, transfer, flush) plus blob resources ([gpu.h](https://raw.githubusercontent.com/au-ts/sddf/main/include/sddf/gpu/gpu.h); [repo](https://github.com/au-ts/sddf)). The design doc is a stub pointing at an issue ([docs/gpu/gpu.md](https://raw.githubusercontent.com/au-ts/sddf/main/docs/gpu/gpu.md)).
- The 2025 seL4 Summit deck lists "GPU (2D)" and describes the firewall as having a "rudimentary GUI" ([TS 2025 deck](https://sel4.systems/Summit/2025/slides/trustworthy-systems.pdf)). A 2024 talk proposed a MaaXBoard display driver with a notify-to-draw API, as a proposal only ([deck](https://sel4.systems/Summit/2024/slides/sel4-infrastructure.pdf)).
- Qubes: gui-agent in each VM redirects per-window composition buffers; gui-daemon mirrors them in the GuiVM. Pixels are not streamed: the buffer is mapped via grant references, restricted to the daemon's domain ID. Messages are mostly fixed size and `untrusted_len` is not trusted ([Qubes GUI docs](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).
- The Qubes GUI domain exists in hybrid (`sys-gui`), GPU passthrough (`sys-gui-gpu`) and VNC (`sys-gui-vnc`) forms ([GUI domain docs](https://doc.qubes-os.org/en/latest/user/advanced-topics/gui-domain.html)). Its motivation was removing GUI power from dom0, and it required changing the protocol from memory addresses to explicit per-page grants ([Qubes blog](https://www.qubes-os.org/news/2020/03/18/gui-domain/)).
- Qubes 4.3 lists better GUIVM support and only initial, session-level Wayland in the GUIVM ([4.3 release notes](https://current-qubes-docrtd.readthedocs.io/en/latest/developer/releases/4_3/release-notes.html)).

#### QNX Screen
- Client/server with hardware plug-in modules ([QNX 7.1 docs](https://www.qnx.com/developers/docs/7.1/com.qnx.doc.screen/topic/manual/cscreen_appDevelopment.html)). Permissions are POSIX-style across owner, manager and other classes ([QNX 8.0 permissions](https://qnx.com/developers/docs/8.0/com.qnx.doc.screen/topic/manual/cscreen_permissions.html)).
- Window managers run in a `SCREEN_WINDOW_MANAGER_CONTEXT` ([window management](https://qnx.com/developers/docs/8.0/com.qnx.doc.screen/topic/manual/cscreen_windowing-management.html)).
- `screen_share_window_buffers()` lets a window read an owner's buffers; only the owner posts updates, and later buffers are not shared until the call is repeated ([QNX 7.0](http://www.qnx.com/developers/docs/7.0.0/com.qnx.doc.screen/topic/screen_share_window_buffers.html)).
- QNX has its own registered Vulkan surface and memory extensions, `VK_QNX_screen_surface` and `VK_QNX_external_memory_screen_buffer` ([vk.xml](https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/xml/vk.xml)).

#### Android
- BufferQueue connects producer and consumer, and buffers always pass by handle ([BufferQueue and Gralloc](https://source.android.com/docs/core/graphics/arch-bq-gralloc)). Gralloc handles cross processes through Binder ([same](https://source.android.com/docs/core/graphics/arch-bq-gralloc)).
- HWC marks each layer device or client composition. Devices typically have four overlay planes, and excess layers fall back to GLES ([HWC docs](https://source.android.com/docs/core/graphics/hwc)).
- Three fence types: acquire (pending write), release (pending read of the previous buffer), present (one per frame). Fences allow the compositor to start work before the GPU finishes ([sync docs](https://source.android.com/docs/core/graphics/sync)).
- AOSP guidance is "Don't allow userspace to explicitly create or signal a fence", because that enables denial of service that halts the pipeline ([sync docs](https://source.android.com/docs/core/graphics/sync)).
- Binder handles are per-process integers translated by the kernel when objects cross processes ([LKML patch](https://lkml.iu.edu/hypermail/linux/kernel/1505.3/03505.html)). Strong references keep objects alive, and death notifications build on weak references ([Levin slides](https://newandroidbook.com/files/Andevcon-Binder.pdf)).

#### Apple
- Mach port rights can travel as message attachments, which is a prerequisite for sending IOSurface handles, per a third-party codebase ([Ladybird commit log](https://remotebranch.eu/Stowage/ladybird/commits/branch/master/Libraries/LibIPC/AttachmentMachPort.cpp)).
- Screen Recording authority is a TCC grant tied to code signature identity ([Apple DTS forum answer](https://developer.apple.com/forums/thread/695689)).
- Background, not re-verified: `IOSurfaceCreateMachPort` / `IOSurfaceLookupFromMachPort` are the capability path, and global IDs are the older ambient path. Apple's page returned no readable body.

#### Windows
- The GPU scheduler in Dxgkrnl detects timeouts, with a default TDR timeout of 2 seconds ([TDR](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/timeout-detection-and-recovery)). See the GPU reset section below.
- Apps draw into offscreen surfaces that DWM composes; DirectComposition sends data to dwm.exe through a shared section ([HITB 2023 deck](https://conference.hitb.org/hitbsecconf2023ams/materials/D1T1%20-%20The%20Lost%20World%20of%20DirectComposition-%20Hunting%20Windows%20Desktop%20Window%20Manager%20Bugs%20-%20Zhang%20WangJunjie,%20YiSheng%20He%20&%20Wenyue%20Li.pdf)).

#### Haiku
- Each client BWindow talks to a ServerWindow; Desktop manages windows and clipping ([Haiku docs](https://haiku-os.org/documents/dev/windows_and_views_in_the_haiku_app_server)). app_server restarts a missing Input Server ([app_server docs](https://haiku-os.org/docs/develop/servers/app_server/toc.html)).
- GPU work is community-driven. X512 ported NVIDIA's open kernel modules with NVK, for Turing and newer ([Phoronix, 2025](https://phoronix.com/news/NVIDIA-Haiku-OS-NVRM)), and a v0.0.1 driver is reported by a secondary source ([WebProNews](https://www.webpronews.com/haiku-os-releases-first-open-source-nvidia-graphics-driver-v0-0-1)). RADV porting relied on a libdrm shim ([Phoronix](https://www.phoronix.com/news/RADV-Port-WIP-For-Haiku)).

#### Plan 9
- 8½ is a multiplexed file service in which per-process name spaces give each client its own `/dev/cons`, `/dev/mouse` and so on ([Pike 1991](https://plan9.io/sys/doc/8%C2%BD/8%C2%BD.pdf)). rio replaced it ([rio(1)](https://9p.io/magic/man2html/1/rio)).
- `/dev/draw` has per-client `ctl`/`data` files and a binary drawing message protocol with client-chosen 32-bit IDs. Sharing uses public screens and named images ([draw(3)](https://9p.io/magic/man2html/3/draw)).

#### EROS Trusted Window System
- EWS is an object server invoked through capabilities with synchronous RPC. It omits authentication because possession of a Session capability is sufficient proof. The implementation, including two display drivers, is under 4,500 lines, a claimed factor of ten smaller than earlier trusted window systems ([Shapiro et al. 2004](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Device helpers post events through distinct capabilities, requests must be prompt, and incoming requests are generally not queued. Waiting clients block on a kernel stall queue via RETRY so wakeups honour OS scheduling ([same](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Client bitmaps are shared memory. Clients can rescind that memory, so the single bitblt routine is wrapped in a handler, and a fault means the client has reneged on its contract ([same](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).

### Inferences
- The cleanest composite model takes Fuchsia's handle patterns and GPU path, Genode's service inversion and resource donation, and Arcan's recovery contract. No single system has all three.
- EWS's bitblt handler has a GPU analogue: if a client revokes a buffer while the compositor or GPU is using it, you need either pinning (sysmem's hardware pins) or a defined fault path.

### Gaps
- Fuchsia shipping device list as of late 2026 could not be confirmed from a primary source.
- The replacements for Flatland methods deprecated at API 33 were not identified.
- CAmkES-specific GUI work: none found, including in the repository search. This is an absence in searches, not proof.

## How does each handle buffer transfer, fences, input and focus, embedding, capture authority, trusted path, compositor crash and GPU reset?

### Takeaway
Buffer capabilities and input focus are well solved. Capture authority is solved where routing is structural. Compositor crash recovery is the weakest area: Arcan alone has a designed client contract, and the mainstream production systems tend to lose the session. Windows has the only well-documented GPU reset story.

### Cited Findings

#### Capability transfer of buffers
- Fuchsia: tokens plus VMOs, with constraint negotiation before allocation ([sysmem](https://fuchsia.googlesource.com/fuchsia/+/main/docs/development/graphics/sysmem/concepts/sysmem.md)).
- Genode: shared dataspace with quota paid by the client ([Foundations](https://genode.org/documentation/genode-foundations-25-05.pdf)).
- Android: gralloc handles over Binder ([AOSP](https://source.android.com/docs/core/graphics/arch-bq-gralloc)).
- Qubes: grant references restricted to one domain ([Qubes](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).
- Arcan: handles where supported, with the shared video buffer as a guaranteed fallback ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)).
- Plan 9 is the negative contrast: public or named images rather than handles ([draw(3)](https://9p.io/magic/man2html/3/draw)).

#### Sync fences
- Flatland: up to 16 acquire and 16 release fences per Present, as events. Unsignalled acquire fences block that Present and later ones, while `present_fences` and `release_counters` are added at HEAD ([flatland.fidl](https://fuchsia.googlesource.com/fuchsia/+/main/sdk/fidl/fuchsia.ui.composition/flatland.fidl)).
- Android: kernel-implemented explicit fences, with userspace fence creation discouraged ([sync docs](https://source.android.com/docs/core/graphics/sync)).
- Genode: synchronous refresh RPC plus sync signals; `Framebuffer::Session::sync_source` chooses a source ([Foundations](https://genode.org/documentation/genode-foundations-25-05.pdf); [24.11](https://genode.org/documentation/release-notes/24.11)).
- Arcan: blocking signal as rate limit, not a clock ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)).

#### Input routing and focus
- Nitpicker: only the user selects focus, by mouse click. No client can set it, and keys go only to the focused client ([2005 paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)).
- Modern nitpicker: per-domain `focus` policy, external focus from a ROM, a hover policy for decorators, and `<global-key>` routing ([README](https://raw.githubusercontent.com/genodelabs/genode/master/repos/os/src/server/nitpicker/README)).
- Fuchsia: one focused View; keyboard follows focus and pointer follows location; parents may control focus in their subtree; injection is limited to a client's own subtree; focus policy belongs to system UI ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md)). Gestures stay with their original target ([Scenic overview](https://fuchsia.googlesource.com/fuchsia/+/a99efc17ab190b6e11ba3eb198e19c427ddb09aa/docs/concepts/ui/scenic/index.md)).
- EWS: MouseDown captures the stream to that window until MouseUp, with direct server support for drag ([Shapiro et al.](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Qubes: input goes only to the VM with focus ([Qubes](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).

#### Window-to-window embedding
- Flatland: Viewport and View with matching tokens, recursive embedding, `ChildViewWatcher` and `ParentViewportWatcher`, and a limit of one View per client ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md); [flatland.fidl](https://fuchsia.googlesource.com/fuchsia/+/main/sdk/fidl/fuchsia.ui.composition/flatland.fidl)). Parents can clip descendants' rendering and input, which helps against clickjacking ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md)).
- Genode: `child_view` ([24.08](https://genode.org/documentation/release-notes/24.08)), and the window manager implements the same interface as Nitpicker, so stacking is transparent ([14.08](https://genode.org/documentation/release-notes/14.08)).
- EWS: a Session holder can create a SessionCreator capability bound to a parent window ([Shapiro et al.](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Arcan: subsegments, rejected by default ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)).
- Plan 9: `rio` starts a new window system instance and `window -m` mounts namespaces ([rio(1)](https://9p.io/magic/man2html/1/rio)).

#### Screen capture authority
- Genode: capture is an ordinary routed session, and a remote desktop server uses the same interface as a display driver ([Foundations](https://genode.org/documentation/genode-foundations-25-05.pdf)). Label policies assign clients panorama regions ([README](https://raw.githubusercontent.com/genodelabs/genode/master/repos/os/src/server/nitpicker/README)).
- Fuchsia: `ScreenCapture` is a separate protocol on client-allocated buffers, with the client's call rate driving the frame rate ([screen_capture.fidl](https://fuchsia.googlesource.com/fuchsia/+/main/sdk/fidl/fuchsia.ui.composition/screen_capture.fidl)). The FIDL states no access control, and RFC-0147 says UI security depends on Component Framework routing ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md)).
- macOS: a user-mediated TCC grant, not a held capability ([Apple forum](https://developer.apple.com/forums/thread/695689)).
- QNX: `screencmd` connects as a privileged context ([screencmd](https://qnx.com/developers/docs/8.0/com.qnx.doc.screen/topic/manual/screencmd.html)).

#### Secure attention key and trusted path
- Nitpicker reserves Kill and X-ray keys that clients never see. X-ray dims unfocused clients and shows borders and floating labels. A dimmed view cannot reach maximum brightness, so it cannot mimic a label, although the paper concedes dark-coloured fakes remain possible. Flat mode keeps only a bar for productivity ([2005 paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)).
- The label is split into trusted and untrusted parts, with the trusted part first so it survives truncation ([2005 paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)).
- EWS: no label on a window border is unforgeable. It uses a bright focus border, a reserved band at the display bottom, and a red overlay on all other windows during a "trusted client session" ([Shapiro et al.](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- EWS "protection by guardianship": a fake SaveAs dialog cannot forge the file system capability, so trusted path shrinks to password prompts, key pass phrases and login ([same](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- EWS draws title bars in the server with a compiled-in font, since client-chosen fonts allow forgery ([same](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)). EWS also treats minimise as a directive, not a request ([same](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Qubes: distinct per-VM colour frames from the trusted side, a VM name prefix, and a two-pixel frame on `override_redirect` windows. Clipboard moves only on user-triggered Ctrl-Shift-C and Ctrl-Shift-V ([Qubes](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).

#### Compositor crash recovery
- Arcan has four layers: WM script failure rebuilds the Lua VM with an adopt handler; protocol bridges run outside the server; a server crash makes clients reconnect to a fallback primitive and renegotiate; display system crash was only partly implemented in 2017. Trusted-launch privileges are lost on restart ([2017 post](https://arcan-fe.com/2017/12/24/crash-resilient-wayland-compositing/)).
- SHMIF has `arcan_shmif_migrate`, but only the primary segment migrates and subsegments must renegotiate ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)). In 2026 Xwayland tolerated RESET and PipeWire did not ([Fall hackathon](https://arcan-fe.com/2026/10/21/arcan-fall-hackathon-report/)).
- Android: `onrestart restart zygote` means a SurfaceFlinger death restarts the framework, per an older blog ([2014 blog](https://debuggingisfun.blogspot.com/2014/08/android-surface-flinger-triggered.html)). A driver-caused loop can prevent boot ([NXP thread](https://community.nxp.com/t5/i-MX-Processors/Surfaceflinger-SIGSEGV-error/m-p/826387)).
- macOS: forum reports say WindowServer crash drops the session to login ([MacRumors](https://forums.macrumors.com/threads/sudden-logging-out.2333794)). This is anecdotal.
- Windows: event logs show DWM exits with a restart count ([Microsoft Q&A](https://learn.microsoft.com/en-us/answers/questions/3955759/the-desktop-window-manager-process-has-exited-proc)), and a security deck has a "DWM Process Restart Recovery" slide ([HITB](https://conference.hitb.org/hitbsecconf2023ams/materials/D1T1%20-%20The%20Lost%20World%20of%20DirectComposition-%20Hunting%20Windows%20Desktop%20Window%20Manager%20Bugs%20-%20Zhang%20WangJunjie,%20YiSheng%20He%20&%20Wenyue%20Li.pdf)). I found no official description.
- Genode: 20.08 targets surviving driver restarts rather than GUI server restarts ([20.08](https://genode.org/documentation/release-notes/20.08)). Sculpt 26.10 restarts the USB host driver without disrupting clients ([search summary](https://genode.org/news/sculpt-os-release-26.10)).
- Fuchsia: sysmem closes all collection channels on participant failure, and `AttachToken` or dispensable tokens isolate subtrees ([sysmem](https://fuchsia.googlesource.com/fuchsia/+/main/docs/development/graphics/sysmem/concepts/sysmem.md)).

#### GPU reset
- Windows: preempt, then reset within the 2-second TDR window. Video memory is purged, and apps must release and recreate the device. Five or more hangs in a minute leads to a bugcheck on the sixth ([TDR](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/timeout-detection-and-recovery)).
- Windows 8 and later reset per engine, promote to adapter reset on failure or when a paging packet is affected, and block the offending process with 0x142 ([TDR in Windows 8](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/tdr-changes-in-windows-8); [TDR](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/timeout-detection-and-recovery)).
- Magma: Intel msd has a 1000 ms default hangcheck, per-engine reset, and returns `MAGMA_STATUS_CONTEXT_KILLED` ([msd_intel_device.cc](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/graphics/drivers/msd-intel-gen/src/msd_intel_device.cc)). The Mali msd counts hardware and semaphore hang timeouts ([msd_arm_device.cc](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/graphics/drivers/msd-arm-mali/src/msd_arm_device.cc)).
- Arcan: `TARGET_COMMAND_BUFFER_FAIL` falls back to shared-memory transfer, and `DEVICE_NODE` events signal a GPU change ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)). The author calls client-side recreation of lost device resources hard ([2017 post](https://arcan-fe.com/2017/12/24/crash-resilient-wayland-compositing/)).
- Vulkan has ratified `VK_EXT_device_fault` for fault diagnostics ([vk.xml](https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/xml/vk.xml)).

### Inferences
- Android's rule against userspace fences conflicts with Flatland's plain events. Flatland's containment works because a stuck fence blocks only that session. A new design should either use kernel-owned signal-only-by-GPU objects or guarantee per-client blast radius plus a timeout.
- Combine three things: Nitpicker's "server owns keys", EWS's "guardianship" to shrink trusted path, and Qubes's user-gesture clipboard. In a capability OS, most portal-style dialogs do not need trusted-path treatment.
- The Windows 6th-hang bugcheck policy is a poor fit, but the idea of a per-process block after repeated hangs is directly reusable as capability revocation of the GPU session.
- Treat compositor loss as a normal event in the session protocol from day one. Arcan shows retrofitting across sideband services fails (PipeWire example).

### Gaps
- Scenic crash behaviour was not found. `on_terminate` routing and reboot policy were not confirmed.
- Genode's behaviour on nitpicker crash, and GPU hang handling in its multiplexer, were not found in the notes I read. The 25.11 notes do not mention reset.
- Windows SAS and secure desktop: no primary source retrieved. Background, not re-verified: Ctrl+Alt+Del is handled by Winlogon on a separate desktop.
- Android GPU reset behaviour for apps (device lost, context lost) was not sourced. Arcan A12 details beyond the blog summary were not fetched, since several older post URLs returned nothing.
- Whether Fuchsia routes `ScreenCapture` narrowly in production was not confirmed. The file `scenic_routes.shard.cml` exists, but I did not trace clients.

## How would Vulkan, WSI, external memory, modifiers and Mesa port to a non-Linux kernel, and what are the GPU driver reuse options?

### Takeaway
Vulkan's API does not require dma-buf: the external memory, semaphore and surface mechanisms are explicitly per-platform, and Fuchsia, QNX, OHOS and Apple-related extensions exist as precedent. The real coupling is in Mesa, which assumes DRM uAPI and file descriptors, and in timeline semaphores, for which Fuchsia itself has no sharing story.

### Cited Findings
- `VK_EXT_external_memory_dma_buf` "provides exactly one new feature", depends on `VK_KHR_external_memory_fd`, and leaves layout to a layered extension ([Khronos](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_external_memory_dma_buf.html)).
- `VK_EXT_image_drm_format_modifier` uses 64-bit vendor-prefixed layout values and works with `VkFormat`, so translation is needed ([Khronos](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_image_drm_format_modifier.html)).
- Platform precedents registered in vk.xml: `VK_FUCHSIA_external_memory`, `VK_FUCHSIA_external_semaphore`, `VK_FUCHSIA_buffer_collection`, `VK_FUCHSIA_imagepipe_surface`, `VK_QNX_screen_surface`, `VK_QNX_external_memory_screen_buffer`, `VK_OHOS_surface`, `VK_OHOS_external_memory`, `VK_EXT_external_memory_metal`, `VK_SEC_ubm_surface` ([vk.xml](https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/xml/vk.xml)).
- `VK_FUCHSIA_external_memory` adds a Zircon VMO handle type with export and import calls ([Khronos](https://docs.vulkan.org/refpages/latest/refpages/source/VK_FUCHSIA_external_memory.html)).
- `VK_FUCHSIA_buffer_collection` exposes sysmem negotiation: set constraints, then a blocking query returns the chosen `createInfoIndex`, with failure if constraints conflict ([Khronos](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetBufferCollectionPropertiesFUCHSIA.html)).
- Spec semaphore handle semantics: Zircon event handles carry `ZX_RIGHTS_BASIC` and `ZX_RIGHTS_SIGNAL`, and Vulkan uses only `ZX_EVENT_SIGNALED`. Opaque FD must match driver and device, whereas sync FD and Zircon event have no such restriction ([capabilities.adoc](https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/chapters/capabilities.adoc)).
- Timeline semaphores: Magma does not implement them, and the RFC says support may need a new kernel object type ([RFC-0198](https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0198_magma_api_design)). The porting guide describes binary semaphores only ([porting guide](https://fuchsia.dev/fuchsia-src/development/graphics/magma/concepts/porting)).
- Background, not re-verified: sync_fd handles are binary-only with copy transference, and only opaque handles can share timelines.
- `VK_KHR_display` is independent of any windowing system and addresses planes by index. Hotplug and hardware cursor are deferred, and EDID is not exposed ([Khronos](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_display.html)).
- Newer presentation extensions exist: `VK_EXT_present_timing`, `VK_KHR_present_wait2`, `VK_KHR_present_id2`, `VK_KHR_swapchain_maintenance1` ([vk.xml](https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/xml/vk.xml)).
- Mesa WSI backend interface: `struct wsi_interface` has `get_support`, `get_capabilities2`, `get_formats`, `get_formats2`, `get_present_rectangles`, `create_swapchain`; swapchains add `acquire_next_image` and `queue_present`. Backends are x11, wayland, win32, metal, display and headless ([wsi_common_private.h, Fuchsia's 25.3.4 fork](https://fuchsia.googlesource.com/third_party/mesa/+/refs/heads/main/src/vulkan/wsi/wsi_common_private.h)).
- Mesa WSI common code is FD-shaped: `wsi_device_init` takes `display_fd`, `can_present_on_device(pdevice, fd)`, and sync_fd helpers ([wsi_common.h](https://fuchsia.googlesource.com/third_party/mesa/+/refs/heads/main/src/vulkan/wsi/wsi_common.h)).
- Mesa's `platforms` option lists x11, wayland, haiku, android, windows, macos. Fuchsia is not listed ([meson.options](https://fuchsia.googlesource.com/third_party/mesa/+/refs/heads/main/meson.options)).
- Fuchsia does WSI outside the driver, as a Vulkan layer: `VkLayer_image_pipe_swapchain` speaks Flatland and Allocator, with a direct display variant ([src/lib/vulkan/swapchain](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/lib/vulkan/swapchain/)). Arm has a similar generic WSI layer ([XDC 2019](https://lpc.events/event/5/contributions/313/attachments/414/664/xdc_2019_wsi_layer.pdf)).
- Fuchsia carries a Mesa fork at 25.3.4 with `fuchsia-build/` and branches `magma-dev` (last commit 2026-03-25) and `sandbox/zink-magma` ([third_party/mesa](https://fuchsia.googlesource.com/third_party/mesa/+refs)). Phoronix reported Magma as a proposed cross-platform Mesa syscall library not ready for 25.2 ([Phoronix via search](https://www.phoronix.com/news/Mesa-Magma-Cross-Platform)).

#### Driver reuse options
- Emulate libdrm or DRM uAPI: Haiku's RADV work needed a DRM kernel driver and libdrm shim ([Phoronix](https://www.phoronix.com/news/RADV-Port-WIP-For-Haiku)). Redox supports the libdrm API for porting ([Redox book](https://doc.redox-os.org/book/graphics-windowing.html)).
- Vendor kernel module port: Haiku runs NVK on NVIDIA's open modules, limited to Turing and newer because of GSP dependence ([Phoronix](https://phoronix.com/news/NVIDIA-Haiku-OS-NVRM)).
- Clean-slate multiplexer plus Mesa client: Genode, with a 4.2k-line driver for one generation ([17.08](https://genode.org/documentation/release-notes/17.08)), and the Linux driver cited as about 100k lines.
- Linux driver in user space: Genode's Linux-based driver components, now 6.18 ([Sculpt 26.10](https://genode.org/news/sculpt-os-release-26.10)).
- LinuxKPI: FreeBSD's drm-kmod reached Linux 6.12 in 2026, for FreeBSD 15.1 and later ([Phoronix](https://phoronix.com/news/FreeBSD-drm-kmod-Linux-6.12)). It lagged, and in 2025 was still porting two sync ioctls needed by wlroots Vulkan ([FreeBSD status report](https://www.freebsd.org/status/report-2025-04-2025-06/drm-drivers)).
- virtio-gpu: Venus serialises Vulkan to a host renderer and needs `VIRTGPU_PARAM_*` features; Mesa documents only Linux guests ([Mesa Venus](https://docs.mesa3d.org/drivers/venus)). Fuchsia's `msd-virtio-gpu` and `gfxstream-vulkan` show a non-Linux guest path exists ([tree](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/graphics/drivers/)).
- Software: Lavapipe works on Redox ([Redox book](https://doc.redox-os.org/book/graphics-windowing.html)) and Haiku ([forum](https://discuss.haiku-os.org/t/vulkan-lavapipe-software-rendering-is-working-on-haiku/11363?page=2)).

### Inferences
- Bring-up order: lavapipe, then virtio-gpu (gfxstream or Venus) under QEMU, then one real GPU. This gives a WSI and compositor before any hardware driver exists.
- Do WSI as a Vulkan layer first, in the Fuchsia style. It works with unmodified ICDs and needs only an external memory import path.
- Define OS-native memory and semaphore handle types as a registered extension modelled on the Fuchsia set. Keep modifiers as an opaque u64 and borrow the DRM namespace, since Mesa's drivers already reason in it.
- A sysmem-like allocator is worth building. It solves what modifiers plus Wayland's feedback solve, but with one authority and failure propagation. It adds a system service and a blocking negotiation step.
- A timeline-capable kernel object is a kernel design decision worth making early. Fuchsia's RFC shows retrofitting needs a new object type.
- An FD compatibility shim in the ICD process is cheaper than rewriting Mesa's WSI. The Fuchsia fork is ongoing maintenance, so upstreamability is the main cost.
- GSP-era NVIDIA and firmware-heavy GPUs reduce kernel driver size, which favours microkernel user-space drivers.

### Gaps
- Mainline Mesa could not be read directly because GitLab's bot protection blocked it, so Mesa findings come from Fuchsia's 25.3.4 fork. Whether Magma merged upstream by November 2026 is unconfirmed.
- How the fork's Intel and Mali client drivers bind to Magma was not established: its `src/` listing shows no magma directory. Whether Fuchsia's Mali client is Mesa or vendor code is also unknown.
- No primary doc on writing a new Mesa WSI backend was found. Interfaces are read from headers.
- Genode: the release notes I read do not mention Vulkan, and repository search was unavailable. This means no evidence of a Vulkan port, not proof of absence.
- Post-2025 FreeBSD status of the sync ioctls was not confirmed. A secondary guide's amdgpu claims were not trusted.

## What exists in the Rust ecosystem and what would need a new backend?

### Takeaway
The Vulkan bindings and windowing abstractions are usable with modest patches. Smithay and cosmic-comp are Wayland compositors at heart, so their backends can be mined but the frontend does not transfer. Expect to write the compositor core and client protocol, and to add one variant each to raw-window-handle, wgpu-hal and winit.

### Cited Findings
- Smithay: version 0.7.0 on crates.io (June 2025), with master active as of 2026-11-04 ([crates.io](https://crates.io/crates/smithay); [GitHub](https://github.com/Smithay/smithay)).
- In Smithay's feature layout, `drm`, `gbm`, `libseat`, `udev` and `input` are optional, `backend_vulkan` uses ash, and `wayland_frontend` is a separate feature, while `rustix` is unconditional ([Cargo.toml](https://raw.githubusercontent.com/Smithay/smithay/master/Cargo.toml)).
- Issue #481 "Enchance non-Linux support for code in drm backend" remains open, and an OpenBSD build fix landed in #2256 ([issues](https://github.com/Smithay/smithay/issues/481)).
- cosmic-comp is at version 1.0.0 and depends on smithay, calloop and libcosmic ([Cargo.toml](https://raw.githubusercontent.com/pop-os/cosmic-comp/master/Cargo.toml)).
- libcosmic has `wayland`, `winit`, `wgpu` and `xdg-portal` features, with Wayland through cctk ([Cargo.toml](https://raw.githubusercontent.com/pop-os/libcosmic/master/Cargo.toml)).
- winit is split into `winit-core` and per-platform crates, including `winit-orbital`; v0.31.0-beta.4 shipped 2026-10-24 ([repo](https://github.com/rust-windowing/winit)).
- raw-window-handle is an enum with variants including Orbital, Haiku, Drm and Gbm ([lib.rs](https://raw.githubusercontent.com/rust-windowing/raw-window-handle/master/src/lib.rs)).
- wgpu is at v30.0.1 (2026-08-22). Its Vulkan `create_surface` matches Wayland, Xlib, Xcb, Drm, AndroidNdk, OhosNdk, Win32, AppKit and UiKit handles, and Orbital and Haiku did not appear in the portion inspected (the listing was truncated, so confirm before relying on this). It has `VK_KHR_display` support ([instance.rs](https://raw.githubusercontent.com/gfx-rs/wgpu/trunk/wgpu-hal/src/vulkan/instance.rs)).
- wgpu-hal uses timeline semaphores 1:1 with fences when available ([docs.rs](https://docs.rs/crate/wgpu-hal/27.0.4/source/src/vulkan/mod.rs)).
- ash: last release 0.38.0 (April 2024), but master was updated on 2026-11-04 ([GitHub](https://github.com/ash-rs/ash)). Its extension wrappers include `ohos` and `nn` but no `fuchsia` directory ([tree](https://github.com/ash-rs/ash/tree/master/ash/src/extensions)).
- vulkano: last release 0.35.0 (February 2025), master active ([GitHub](https://github.com/vulkano-rs/vulkano)).

### Inferences
| Component | Reuse | Work needed |
|---|---|---|
| ash | Direct | Add own extension bindings via vk.xml or hand wrappers |
| vulkano | Possible, but heavier and slower-moving | Unknown effort for new handle types |
| wgpu | Yes for clients | New surface arm plus raw-window-handle variant, or a fork |
| winit | Yes for clients | New crate on `winit-core` |
| raw-window-handle | Yes | Upstream a new variant, as Orbital and Haiku did |
| libcosmic and iced | Partial | Use winit path; drop `wayland` and portal features |
| Smithay | Parts only | Renderer and input abstractions may be reusable; wayland frontend and rustix-based assumptions are not |
| cosmic-comp | Reference only | Tied to Smithay and Wayland |

- Because the target OS is non-POSIX, Smithay's unconditional `rustix` and calloop's fd-based polling are likely the first real blockers, not DRM.
- wgpu's closed match on window handles argues for a small upstream patch rather than an out-of-tree HAL.

### Gaps
- Whether Smithay's renderer traits work without `wayland_frontend` or Linux-specific fd types was not tested.
- vulkano's external memory coverage was not checked; the probe did not complete.
- Whether winit's new split supports truly out-of-tree backends was not confirmed in its docs.

## Which ideas are proven in production and which are research-only?

### Takeaway
Explicit fences, handle-passed buffers, hardware composition with GPU fallback, and per-engine reset are mainstream production. Capability-routed compositing has production evidence on Fuchsia only, and Genode's is real but small-scale. Full crash transparency and strong visual labelling remain niche or research.

### Cited Findings
| Idea | Evidence | Maturity |
|---|---|---|
| Explicit acquire/release/present fences | [Android sync](https://source.android.com/docs/core/graphics/sync) | Production at massive scale |
| Handle-passed buffers, no copies | [Android](https://source.android.com/docs/core/graphics/arch-bq-gralloc); [Flatland](https://fuchsia.googlesource.com/fuchsia/+/e669633b7e3f70baf97732fccdfa43f4de4ce64d/docs/concepts/ui/scenic/flatland/index.md) | Production |
| Overlay vs GPU composition per frame | [HWC](https://source.android.com/docs/core/graphics/hwc); [Scenic](https://fuchsia.googlesource.com/fuchsia/+/a99efc17ab190b6e11ba3eb198e19c427ddb09aa/docs/concepts/ui/scenic/index.md) | Production |
| GPU reset and device-lost recovery | [TDR](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/timeout-detection-and-recovery) | Production since WDDM; per-engine since Windows 8 |
| Token-negotiated allocation (sysmem), Flatland, Magma | [Fuchsia tree](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/ui/scenic/lib/) | Shipped on limited Google devices; desktop use not evidenced |
| Layouter/decorator split, Capture/Event inversion | [Sculpt 26.10](https://genode.org/news/sculpt-os-release-26.10) | Shipping OS releases; user base unquantified |
| Client-paid server resources | [Foundations](https://genode.org/documentation/genode-foundations-25-05.pdf) | Niche production |
| Per-VM colour labelling, grant-based window sharing | [Qubes](https://doc.qubes-os.org/en/latest/developer/system/gui.html) | Production for a security audience |
| Disaggregated GUI domain | [Qubes docs](https://doc.qubes-os.org/en/latest/user/advanced-topics/gui-domain.html) | Available, not the default per docs |
| Client reconnect after server crash | [Arcan](https://arcan-fe.com/2017/12/24/crash-resilient-wayland-compositing/) | Working, pre-1.0, small user base |
| X-ray mode and floating labels | [Nitpicker paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf); [14.08](https://genode.org/documentation/release-notes/14.08) | Research origin, carried into Genode |
| EWS trusted session and guardianship | [EWS paper](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf) | Research only |
| sDDF GPU class | [sDDF](https://github.com/au-ts/sddf) | Early, 2D, stub docs |
| Orbital | [Redox book](https://doc.redox-os.org/book/graphics-windowing.html) | Hobby to early, CPU rendering |

### Inferences
- Hardware-accelerated GUIs under a strict minimal-TCB compositor remain unproven. Nitpicker said so in 2005, and Genode still has CPU-style capture and framebuffer semantics.
- Fuchsia's stack proves feasibility, but Scenic is a large trusted component and not a Nitpicker-sized one.

### Gaps
- No user-count or deployment figures were found for Sculpt, Qubes GUI domain or Arcan.
- QNX's production scope was not sourced in this round.

## What failed, and why?

### Takeaway
Failures cluster around four things: deferring GPU from a security design, relying on visual labels, ecosystem starvation, and protocol or API churn. Most of these are organisational or ecosystem failures, not failures of capability security.

### Cited Findings
- EROS EWS: 3D was future work, and the paper itself notes the immaturity of the EROS runtime and difficulty of bringing up common applications ([Shapiro et al.](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)).
- Nitpicker deferred hardware acceleration as "a challenging problem" ([2005 paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)). Genode took 12 years to reach an experimental GPU multiplexer ([17.08](https://genode.org/documentation/release-notes/17.08)), and that was limited to one Intel generation.
- Visual labels: EWS says no border label is unforgeable ([EWS](https://usenix.org/event/sec04/tech/full_papers/shapiro/shapiro.pdf)), and Nitpicker concedes dark-coloured fakes ([paper](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)). X-ray also cost up to 25 percent load in the paper's evaluation and required a Flat mode for usability ([same](https://genode-labs.com/publications/nitpicker-secure-gui-2005.pdf)).
- Fuchsia's Gfx: a 3D-capable scene graph was judged no longer suitable on product and performance grounds and replaced by a 2D layer API ([Flatland roadmap](https://fuchsia.googlesource.com/fuchsia/+/6813b0870934b4190a586e3d4907a5da9c12d657/docs/contribute/roadmap/2021/flatland.md)), then removed ([tree](https://fuchsia.googlesource.com/fuchsia/+/refs/heads/main/src/ui/scenic/lib/)). Clients had to migrate, as in Flutter's Gfx deletion ([commit](https://chromium.googlesource.com/external/github.com/flutter/engine/+/refs/heads/flutter-3.14-candidate.4%5E%21)).
- Fuchsia's generic desktop ambition did not materialise, as far as weak sources show ([2025 blog](https://www.googlewatchblog.de/2025/03/fuchsia-ist-tot-googles-neues-betriebssystem-wird-nicht-mehr-gebraucht-verliert-alle-geraete-und-plattformen/)).
- Arcan's Wayland bridge: "nobody wants to work on the wayland implementation", and Xarcan or a Gamescope backend carry compatibility ([2025 report](https://arcan-fe.com/2025/09/15/arcan-september-hackathon-report-1/)). Stahl says the bridge strategy was demoted from first choice to a distant third ([2021](https://arcan-fe.com/2021/09/20/arcan-as-operating-system-design/)). A decade of work has no 1.0 and a shrinking roadmap ([site](https://arcan-fe.com/)).
- SHMIF had no ABI commitment, which is why Stahl declines to call it a protocol, as of a 2017 source ([search summary](https://www.osnews.com/story/30021/arcan-053-durden-03-released/)).
- Android's restart coupling means compositor loss equals framework restart ([blog](https://debuggingisfun.blogspot.com/2014/08/android-surface-flinger-triggered.html)). Reliability there depends on not crashing, and GPU hangs can put it into restart loops ([freedesktop bug](https://bugs.freedesktop.org/show_bug.cgi?id=106433)).
- Qubes `MFNDUMP` needed dom0-level trust and had to be replaced with grants before a GUI domain was possible ([Qubes blog](https://www.qubes-os.org/news/2020/03/18/gui-domain/); [docs](https://doc.qubes-os.org/en/latest/developer/system/gui.html)). `WINDOW_DUMP` costs a copy into gntalloc memory ([docs](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).
- Plan 9's 8½ was rewritten as rio due to implementation limits ([mirror](https://ipfs.ssi.eecc.de/ipns/en.wikipedia-on-ipfs.org/wiki/8%C2%BD_(Plan_9))), and `Refmesg` was left not fully implemented ([draw(3)](https://9p.io/magic/man2html/3/draw)).
- Genode's pre-20.08 design made the GUI server depend on huge drivers, and this required a reversal ([20.08](https://genode.org/documentation/release-notes/20.08)). Its GUI API warnings show continued churn ([24.08](https://genode.org/documentation/release-notes/24.08)).

### Inferences
- Plan 9's server-side drawing protocol fits poorly with modern GPU-rendered clients. The file interface's lasting value is namespace-as-authority, not the drawing commands.
- Do not build a secure GUI that assumes a future GPU. Nitpicker and EWS show that retrofit costs years.
- Compatibility is the top ecosystem risk. Arcan's history suggests one strong bridge strategy (Xwayland-like or Wayland-in-a-box) beats perfect bridges, and that the bridge should be sandboxed per client.

### Gaps
- "Why Fuchsia's desktop plans ended" has no primary source; only inference from weak sources.
- There is no rigorous evidence on how often users notice labels in X-ray or Qubes colours. No usability studies were found.

## What lessons apply to a new Vulkan desktop for a capability microkernel in Rust with native IPC?

### Takeaway
Adopt Fuchsia's token and fence shapes, Genode's service inversion and resource accounting, EWS's guardianship argument, and Arcan's recovery contract. Reject visual labelling as a primary defence, hard-wired compositor-to-driver dependency, and any assumption of Linux file descriptors.

### Cited Findings
- Fuchsia's View System puts UI security on capability routing and Scenic's sole ownership of the view tree ([RFC-0147](https://fuchsia.googlesource.com/fuchsia/+/main/docs/contribute/governance/rfcs/0147_view_system.md)).
- Genode keeps security-critical components small by pushing complexity into sandboxes ([14.08](https://genode.org/documentation/release-notes/14.08)).
- Qubes keeps parsing minimal with fixed-size messages and a version bump for message changes ([docs](https://doc.qubes-os.org/en/latest/developer/system/gui.html)).
- Arcan's design statement is that "the display server should be hard to write, clients should be easy" ([SHMIF](https://www.github.com/letoram/arcan/wiki/Shmif)).

### Inferences
Positive lessons, ordered by leverage:
1. **Separate session, surface and display authority as distinct capabilities.** Genode's Gui, Capture and Event split is the template. Display drivers and screen recorders both become Capture clients, so capture authority is structural, and there is no ambient API to gate.
2. **Use one-shot pairing tokens plus a shared-fate identity handle.** Model on View tokens and ViewRef/ViewRefControl. Lifetime signals come free from the kernel.
3. **Put buffer allocation in a negotiating broker** that feeds Vulkan and display constraints, with failure propagation and isolated subtrees, and expose it through a Vulkan extension.
4. **Apply credit-based presents, batched commits and "error closes the session".** This gives flow control and small state spaces. It suits native Rust typed IPC, since no XML generator is needed.
5. **Have clients pay for server state.** Nitpicker donation and Genode quotas apply to compositor heaps and GPU sessions. Clients allocate IDs (Genode 24.08).
6. **Split policy out of the compositor.** The compositor is mechanism, while layouter and decorator are sandboxed and restartable, which also gives Arcan-style WM crash survival.
7. **Make compositor loss part of the protocol** with reconnect capability, persistent surface IDs, and resubmitted state. Treat GPU loss as the same path, with a CPU fallback buffer, as in Arcan.
8. **Make the GPU reset policy per context, then per engine, then adapter**, with repeat offenders losing their GPU capability.
9. **Reserve SAK at the input layer**, before any client, and keep trusted UI to login, passphrases and keys. Use capability guardianship for file pickers.
10. **Use a static typed protocol.** Stahl's IDL scepticism and Qubes's fixed messages agree with the native-IPC goal. Fuchsia's FIDL shows the value of schema, versioning and API levels, so keep a version and evolution story even with no generator.

Negative lessons:
- Do not make the compositor depend on a driver service (Genode pre-20.08).
- Do not depend on visual labels alone (EWS, Nitpicker).
- Do not let clients create global names for shared objects (Plan 9 named images; background: legacy IOSurface IDs).
- Do not couple compositor death to session death (Android, reportedly macOS).
- Do not start with a rich scene graph (Fuchsia Gfx); start with 2D layers plus viewports.
- Do not rely on sideband services surviving reset unless their protocol says so (Arcan and PipeWire).

Open design tension: small TCB versus GPU composition. A Vulkan compositor links a large driver client into a trusted process. Options include a tiny scanout/label process above an untrusted GPU compositor, with direct plane use for labels, or accepting Scenic-sized trust. Nothing surveyed proves the former.

### Gaps
- No system surveyed demonstrates a verified or minimal-TCB compositor with hardware Vulkan composition.
- No quantitative IPC or latency comparison among SHMIF, FIDL/Flatland and Genode RPC was found.
- Protected content, HDR and colour management were outside what was researched here.
