# Wayland complaint register: display output, capture, resilience and governance (status at 2026-11-05)

Reading conventions used throughout:

- **Verdicts:** VALID = live and structural. PARTLY VALID = true for a subset, or mitigated but not solved. OUTDATED = true once, fixed now. INVALID = never accurate.
- **Root cause tags:** SPEC (protocol gap), GOV (process or politics), IMPL (implementation), MISUNDERSTANDING.
- **Dependency tags:** [DBUS], [PORTAL], [PIPEWIRE], [SYSTEMD], [LINUX] mark a fix that relies on that infrastructure.
- **Compatibility tables:** the wayland.app tables are the only cross-compositor matrix I found, and they are a snapshot of pinned versions (Sway 1.11, Hyprland 0.52.1, niri 26.04, KWin 6.7, Mutter 51, Weston 15.0.1). Some rows are already stale, and those are corrected where I found newer evidence. The tables have no legend, so reading "1/2/3" as supported (the number appears to be the version) and "x" as unsupported is an inference.
- **Protocol tree:** "wayland-protocols tree" means the `main` branch of the GitHub mirror, read directly on 2026-11-05. Latest tag there is 1.49, and the newest commits are from October 2026.

## Summary register: which complaints are live and which are stale?

### Takeaway
Stale complaints are mostly "feature does not exist": no HDR, no fractional scaling, no VRR on GNOME, no screen sharing, a guaranteed latency penalty. Live complaints are mostly structural: no single capture API, compositor-crash fragility outside Qt, no multi-user headless on KDE, monolithic compositors, implementation-level vetoes, and systemd/D-Bus/PipeWire coupling.

### Cited Findings

| # | Complaint | Root cause | Verdict | Depends on |
|---|---|---|---|---|
| 1a | "Screen sharing does not work on Wayland" | IMPL (historic) | OUTDATED as a blanket claim. Client-specific bugs persist | [PORTAL][PIPEWIRE][DBUS] |
| 1b | No single capture API, so tools are compositor-specific | GOV + SPEC | VALID | - |
| 1c | Repeated permission prompts, restore tokens | SPEC + IMPL | PARTLY VALID | [PORTAL][DBUS] |
| 1d | Capture stack is too heavy (PipeWire + portal + D-Bus) | GOV (design choice) | VALID as a design critique | [PORTAL][PIPEWIRE][DBUS] |
| 2a | No network transparency | SPEC, part MISUNDERSTANDING | PARTLY VALID | - |
| 2b | Remote desktop needs a logged-in, consenting user; no headless | IMPL + SPEC | VALID on KDE, mostly fixed on GNOME | [PORTAL][PIPEWIRE][SYSTEMD via GDM] |
| 3a | Fractional scaling is blurry or missing for native apps | SPEC + IMPL | OUTDATED for toolkits, PARTLY VALID at the edges | - |
| 3b | Xwayland apps blurry on fractional/mixed DPI | SPEC (X11 has no per-window scale) | PARTLY VALID (improved, inherently imperfect) | - |
| 4a | No HDR/colour management | SPEC + GOV (5-year process) | OUTDATED for existence, PARTLY VALID for coverage | - |
| 4b | Professional ICC calibration workflow is weak | SPEC + IMPL | VALID | colord (being dropped in Mutter prototype) |
| 5a | No VRR/tearing on GNOME | IMPL + GOV | VRR OUTDATED, tearing VALID | - |
| 5b | Wayland has inherent input lag | IMPL, part MISUNDERSTANDING | OUTDATED on current measurements, Xwayland caveat | - |
| 5c | Frame-pacing/FIFO stalls | SPEC | PARTLY VALID (fixed in spec, uneven rollout) | - |
| 6a | Compositor crash kills everything | SPEC + IMPL | VALID outside Qt | - |
| 6b | No session restore | SPEC + GOV (6 years) | PARTLY VALID (protocol landed 2026, behaviour not yet) | [PORTAL][SYSTEMD] on GNOME path |
| 7 | Every desktop re-implements WM + display server | Architecture (SPEC) | VALID | - |
| 8a | Protocol process is slow, single-NACK veto | GOV | PARTLY VALID (reformed 2024, xdg/wp veto stands) | - |
| 8b | Big compositors have an effective veto | GOV | VALID (via non-implementation, not NACK) | - |
| 8c | X11 removed before parity | GOV | PARTLY VALID | - |
| 9a | Wayland requires systemd | MISUNDERSTANDING for the protocol, true for GNOME | INVALID for the protocol, VALID for GNOME | [SYSTEMD] |
| 9b | Desktop integration needs D-Bus + portals | Design choice | VALID | [DBUS][PORTAL] |

Details and sources are in the sections below.

### Inferences
- The strongest design signal is a pattern across capture, session restore and portals: Wayland standardised the window-to-compositor channel but left privileged and session-level services outside it, so each desktop filled them differently. A new system should treat capture, input injection, session identity and consent as first-class, versioned parts of the core design.
- "Staging" is effectively production. The `stable/` directory holds only linux-dmabuf, presentation-time, tablet, viewporter and xdg-shell, while colour management, fractional scale, tearing control, fifo, commit timing, image capture and session management are all in `staging/` ([wayland-protocols tree](https://github.com/wayland-mirror/wayland-protocols)). The stability label has stopped carrying information.

### Gaps
- No up-to-date, authoritative cross-compositor matrix exists. All table-based claims inherit snapshot staleness.

## 1. Screen capture and screen sharing

### Takeaway
Basic sharing works on every major desktop, so "it doesn't work" is outdated. The live problem is that two incompatible capture worlds exist. wlroots-family compositors expose a Wayland protocol, while GNOME and KDE deliberately expose only portal/PipeWire/D-Bus, and persistence semantics in the portal remain unfinished.

### Cited Findings

**1a. "Screen sharing is broken" (who: end users of conferencing apps)**
- Zoom's Linux client gained Wayland sharing in 5.11.0 — [OMG! Linux](https://www.omglinux.com/zoom-linux-can-now-screenshare-wayland/). Users still report that sharing works once, then shows black until Zoom restarts — [Zoom community](https://community.zoom.com/meetings-2/sharing-in-wayland-works-only-the-first-time-18287). A request for native PipeWire/portal sharing was filed in 2026 — [Zoom community](https://community.zoom.com/meetings-2/feature-request-native-wayland-support-and-optimization-for-linux-79485).
- A regression class also comes from apps: VS Code 1.122.0 triggered a ScreenCast portal dialog on startup — [microsoft/vscode #319132](https://github.com/microsoft/vscode/issues/319132).
- Root cause: IMPL, largely in clients. **Verdict: OUTDATED as a blanket claim; client bugs live.**

**1b. No common capture protocol (who: tool authors, small-compositor users)**
- ext-image-copy-capture was drafted in October 2021 as ext-screencopy. Andri Yngvason names the hard parts: "getting reviews and updating the wlroots implementation after each architectural change". It merged by August 2024. On big-compositor adoption he wrote "I wouldn't hold my breath on that one" — [Yngvason](https://hn.jakechampion.name/reader/https://andri.yngvason.is/making-a-wayland-screen-capturing-protocol.html).
- Support snapshot: COSMIC, Jay, Labwc, Mir, phoc, river, Sway, Treeland yes; KWin 6.7, Mutter 51, Hyprland 0.52.1, niri 26.04, Weston 15, Wayfire, Cage, gamescope no — [wayland.app](https://wayland.app/protocols/ext-image-copy-capture-v1).
- Table is already stale for niri: output and cursor capture merged 12 Sep 2026, with no window capture yet. The same PR notes xdg-desktop-portal-wlr ignores metadata cursors — [niri #4554](https://github.com/niri-wm/niri/pull/4554).
- Sway 1.12 added individual window capture — [Sway 1.12](https://github.com/swaywm/sway/releases/tag/1.12).
- KDE refused it explicitly. Bug closed RESOLVED INTENTIONAL. David Edmundson: "Our priority is portals and improving this experience... Supporting two methods fragments this, we won't be adding this", and "Us supporting anything else is increasing an ecosystem split not fixing it". The reporter argued that portal capture forces PipeWire and adds latency, and noted the screenshot portal always saves to disk — [KDE bug 513785](https://bugs.kde.org/show_bug.cgi?id=513785).
- Mutter 50 advertises neither wlr-screencopy nor ext-image-copy-capture; capture goes over D-Bus — [third-party PR registry dump](https://github.com/allodia-eu/mail-calendar/pull/104). Low-authority source, but consistent with the wayland.app table.
- GNOME 49+ removed gnome-screenshot-style access to Shell's private API for at least one third-party tool, leaving the portal as the route — [issue](https://github.com/nicholas-sbx/screenshot/issues/1).
- Practical cost: grim fails on KDE and GNOME, and Flameshot had to drop its grim adapter for GNOME — [Fedora discussion](https://discussion.fedoraproject.org/t/i-cant-take-screenshot-with-slurp-and-grim/117680); [Flameshot #3018](https://github.com/flameshot-org/flameshot/pull/3018).
- Root cause: GOV (no authority to require one path) plus a real philosophical split. **Verdict: VALID.**

**1c. Repeated prompts and restore tokens (who: OBS users, remote-control tools)**
- Spec: `persist_mode` and `restore_token`. Tokens are single-use, and each `Start()` returns a new one — [ScreenCast portal docs](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html).
- Window capture restores only if the window already exists at launch, so OBS users must re-grant. The reporter relays that OBS developers say no portal handles this and the standard has not settled — [xdg-desktop-portal-cosmic #276](https://github.com/pop-os/xdg-desktop-portal-cosmic/issues/276).
- Multiple OBS sources re-prompt after restart with no hint about which prompt matches which source — [xdg-desktop-portal-hyprland #350](https://github.com/hyprwm/xdg-desktop-portal-hyprland/issues/350).
- Some cases are client bugs. Kando discarded KDE tokens because of a length check that matched GNOME's UUID format — [kando #1607](https://github.com/kando-menu/kando/issues/1607). screenpipe never persisted its token — [screenpipe #5519](https://github.com/screenpipe/screenpipe/issues/5519).
- Root cause: SPEC (token bound to a live session outcome, opaque to the user, backend-defined format) plus IMPL. **Verdict: PARTLY VALID.**

**1d. Stack weight and colour fidelity**
- Portal screen capture requires PipeWire, and KDE's position is that portals have to exist anyway for non-Wayland functions such as file open — [KDE bug 513785](https://bugs.kde.org/show_bug.cgi?id=513785).
- Capture was defined for sRGB/gamma 2.2 until `xx-image-capture-color-management-v1` (experimental, Sept 2026) was added "to allow clients to capture frames in color spaces other than srgb/gamma22" — [protocol XML](https://raw.githubusercontent.com/wayland-mirror/wayland-protocols/main/experimental/xx-image-capture-color-management/xx-image-capture-color-management-v1.xml). This applies to the ext path only.
- Dependency note: on GNOME and KDE every capture fix depends on [PORTAL][PIPEWIRE][DBUS]. On wlroots-family compositors a native client can avoid all three. Video-call apps still use the portal.

### Inferences
- Design consequence 1: one capture primitive, in the display protocol, gated by capability. Both camps are right about something. Protocol advocates want low overhead and no daemons, while portal advocates want mediated consent and sandbox identity. A capability handle delivers both without a daemon chain.
- Design consequence 2: consent should bind to a stable object identity (app identity + target-window identity or rule), including targets that do not exist yet. Grants should be listable and revocable, and their format should be defined in the spec, which removes the Kando-type bug.
- Design consequence 3: damage tracking, cursor-as-metadata, colour space and HDR must be part of capture v1, since they arrived as retrofits here.

### Gaps
- I could not confirm Hyprland's current ext-image-copy-capture status beyond the pinned 0.52.1 row.
- I found no upstream xdg-desktop-portal issue resolving "restore a window that doesn't exist yet"; the OBS position is second-hand through a COSMIC issue.
- Teams and Discord claims in search results came from low-authority sources and are excluded.

## 2. Remote desktop

### Takeaway
Single-user "share my running session" works through RDP on GNOME and KDE. GNOME has a real greeter-to-session remote login path. KDE still lacks multi-user headless RDP, and this is on KDE's own significant-issues list after dropping X11. Protocol-level network transparency is absent, and waypipe is the practical substitute.

### Cited Findings

**2a. No network transparency (who: sysadmins, `ssh -X` users)**
- Waypipe proxies Wayland messages and supports shared memory and DMA-BUF; its developer described it as suited to mostly static apps and too slow for games — [Phoronix](https://www.phoronix.com/news/Waypipe-Wayland-Proxy). Later work added compression and VA-API video — [Phoronix](https://www.phoronix.com/news/Waypipe-Successful-GSoC-2019).
- KDE says X11 forwarding still works through Xwayland, with Waypipe filling the role for native apps — [KDE Blogs](https://blogs.kde.org/2025/11/26/going-all-in-on-a-wayland-future/).
- Limitation: a Waypipe client side needs a local Wayland compositor — [KDE Discuss](https://discuss.kde.org/t/do-kde-developers-expect-everyone-to-just-use-waypipe-and-forget-about-using-vnc-rdp-if-kwin-is-running-in-headless-mode/27406).
- Disagreement: an LWN commenter argues modern X apps often bypass the network path via shared memory and DRI, so Wayland is more transparent in practice, while conceding `ssh -X` is what people mean — [LWN comment](https://lwn.net/Articles/1053883/).
- Root cause: SPEC by design (fd and shared-buffer passing), plus MISUNDERSTANDING over how well modern X worked remotely. **Verdict: PARTLY VALID.** Per-window forwarding exists, but it is an out-of-tree tool rather than a system property.

**2b. Headless, unattended, multi-user (who: enterprise admins, lab and server users)**
- Listed by KDE as a current significant issue: "No multi-user headless RDP" — [KDE wiki, edited 27 Oct 2026](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues).
- User complaint, April 2025: "I find it bizarre that headless kwin VNC/RDP is still unsupported on Wayland". No identified KDE developer replied in the thread; the only workaround given was Wayfire + WayVNC nesting a Plasma session — [KDE Discuss](https://discuss.kde.org/t/do-kde-developers-expect-everyone-to-just-use-waypipe-and-forget-about-using-vnc-rdp-if-kwin-is-running-in-headless-mode/27406).
- KRdp shares the active logged-in session and is not a headless or pre-login solution — [FOSSLinux](https://www.fosslinux.com/158237/linux-remote-desktop-rdp-vnc-wayland.htm) (secondary).
- GNOME Remote Desktop integrates with GDM (GNOME 46+) for greeter-through-session RDP — [FOSSLinux](https://www.fosslinux.com/158237/linux-remote-desktop-rdp-vnc-wayland.htm); [Redaelli, Feb 2026](https://monodes.com/predaelli/2026/02/25/remote-desktop-on-wayland-in-2026/2/).
- Reported operational failures: black screens at RDP login (NVIDIA mixed-GPU fleets flagged), no input until control is re-granted, clipboard sync failures, portal backend mismatch, and support sessions that need someone present to click through prompts — [Redaelli](https://monodes.com/predaelli/2026/02/25/remote-desktop-on-wayland-in-2026/2/). This post carries vendor promotion, so weight it accordingly.
- wayvnc works on wlroots compositors including headless ones — [AlternativeTo](https://alternativeto.net/software/wayvnc/?p=2). `ext-transient-seat` is in staging — [wayland-protocols tree](https://github.com/wayland-mirror/wayland-protocols).
- On FreeBSD, wayvnc works but there is no mature RDP option — [freebsdsoftware.org](https://freebsdsoftware.org/blog/freebsd-wayland-2026.html) (low authority).
- Root cause: IMPL (per-desktop servers) and SPEC (no standard virtual output or login-handoff model). **Verdict: VALID for KDE and for cross-desktop use; PARTLY VALID for GNOME.**
- Dependency note: the GNOME path depends on GDM [SYSTEMD], and all portal paths on [PORTAL][PIPEWIRE][DBUS].

### Inferences
- Design consequence: a headless output, a synthetic seat and a login handoff should be core concepts, so that a remote session is the same as a local one with a different output and seat. This makes RDP/VNC/custom front-ends thin adapters, and unattended access becomes an admin-granted capability, not a user click.
- Design for remoting at the surface level: compressed buffer transport as a defined transport, not a third-party proxy.

### Gaps
- A Phoronix index lists an `ext-transient-output` merge request dated 25 Oct 2026, which could address virtual outputs. I could not read it or confirm its status.
- xrdp with Wayland status not confirmed beyond the KDE wiki link to [xrdp #2637](https://github.com/neutrinolabs/xrdp/issues/2637).

## 3. Fractional scaling and mixed DPI

### Takeaway
The protocol is near-universal and GNOME's experimental label is gone, so the classic complaint is outdated for modern toolkits. What remains is the Xwayland tail, pixel-exactness edge cases, and evidence the spec itself is being reworked.

### Cited Findings
- `wp-fractional-scale-v1` (staging) is supported by COSMIC, Hyprland, Jay, KWin, Labwc, Louvre, Mir, Mutter, niri, phoc, river, Sway, Treeland, Wayfire. Unsupported: Cage, gamescope, Muffin, Weston — [wayland.app](https://wayland.app/protocols/fractional-scale-v1).
- GNOME 50 removed the experimental status of fractional scaling and VRR (`!4863`, `!4877`) — [mutter 50.beta notes](https://newreleases.io/project/gnome-gitlab/GNOME/mutter/release/50.beta); [9to5Linux](https://9to5linux.com/gnome-50-tokyo-desktop-environment-officially-released-this-is-whats-new).
- Xwayland mechanism: X11 clients cannot be told a fractional scale, so they render at integer scale and get resampled — [Linux Junkies](https://linuxjunkies.org/guides/fix-fractional-scaling-on-wayland) (secondary).
- Mitigations: GNOME 47+ can overscale Xwayland apps and then downscale — [Shuhao Wu](https://shuhaowu.com/blog/2025/01-fractional-scaling.html). KDE cites Xwayland fractional scaling support as part of its X11 story — [KDE Blogs](https://blogs.kde.org/2025/11/26/going-all-in-on-a-wayland-future/).
- Residual problems: Xwayland apps at 125% rendering very small after the GNOME 50 update — [Arch forums, April 2026](https://bbs.archlinux.org/viewtopic.php?id=313256). Slight blur at particular window sizes at 1.25 — [xwayland-satellite #479](https://github.com/Supreeeme/xwayland-satellite/issues/479).
- Native-app edge cases: Firefox stays sharp only at specific window sizes, reported in 2025 on KDE 6.3 and GNOME 48 at 150% — [Mozilla bug 1849092](https://bugzilla.mozilla.org/show_bug.cgi?id=1849092). I did not confirm its present state.
- Qt 5 does not support `wp_fractional_scale_v1` — [ArchWiki HiDPI](https://wiki.archlinux.org/title/HiDPI) (via search excerpt; direct fetch was blocked).
- JetBrains IDEs run natively on Wayland from 2026.1, per [Botmonster](https://botmonster.com/self-hosting/multi-monitor-linux-mixed-dpi-displays/) (secondary). This removes one of the loudest blur sources.
- `xx-fractional-scale-v2` exists in experimental, to "communicate the coordinate space their surfaces act in" — [protocol XML](https://raw.githubusercontent.com/wayland-mirror/wayland-protocols/main/experimental/xx-fractional-scale/xx-fractional-scale-v2.xml).
- Root cause: core `wl_surface` integer `buffer_scale` was a legacy design decision, and fractional scale was added through viewporter. Xwayland blur is due to X11's global coordinate model. **Verdict: native OUTDATED with edge cases; Xwayland PARTLY VALID.**

### Inferences
- Design consequence: define logical-to-physical coordinates with rational or high-precision scale from day one, and specify exact rounding, so a client can always produce a 1:1 pixel buffer. Firefox's size-dependent sharpness and `v2`'s existence suggest rounding/coordinate semantics were underspecified.
- Plan legacy compatibility for per-window scale explicitly, because any X11-style compat layer has only two options (overscale-downscale, or lie about DPI), and both produce complaints.

### Gaps
- No authoritative per-toolkit matrix (GTK3/GTK4/Electron/Java AWT) dated 2026. I found no maintainer statement on residual mixed-DPI Xwayland behaviour.
- I did not determine why `xx-fractional-scale-v2` was proposed beyond its summary line.

## 4. Colour management and HDR

### Takeaway
"No HDR on Linux" is outdated: the protocol merged in February 2025, the major compositors implement it, and many clients have shipped. Live gaps are calibration and verification, client coverage, uneven compositor versions, display-link issues and a thin maintainer pool.

### Cited Findings

**4a. Timeline and coverage (who: gamers, video users, Valve/KDE developers)**
- The merge request was open from January 2020, with over 800 review comments, and merged in February 2025 — [Phoronix](https://www.phoronix.com/news/Wayland-CM-HDR-Merged); [GamingOnLinux](https://www.gamingonlinux.com/2025/02/wayland-colour-management-and-hdr-protocol-finally-merged/).
- During the wait, shipping stacks relied on `frog-color-management-v1` (Ashton and Hugl) — [Phoronix](https://www.phoronix.com/news/Hyprland-HDR-Color-Management).
- Status: still staging, interface at version 3 — [wayland.app](https://wayland.app/protocols/color-management-v1). 1.49 (June 2026) added Windows BT.2100 image description support for Wine/Proton — [Phoronix](https://www.phoronix.com/news/Wayland-Protocols-1.49).
- Snapshot: Jay v3, KWin v2, Mutter v2, Hyprland v1 — [wayland.app](https://wayland.app/protocols/color-management-v1). Mutter's v2 MR dates to February 2026 — [mutter !4905](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/4905).
- Table corrections: Sway 1.12 (depends on wlroots 0.20) added color-management-v1, color-representation-v1, and HDR10 on the Vulkan renderer — [Sway 1.12](https://github.com/swaywm/sway/releases/tag/1.12). That renderer is still described as experimental upstream — [issue](https://github.com/shrinedogg/biggs.dog/issues/623). Weston is marked unsupported at 15.0.1, which conflicts with coverage of Weston 16 improving "color management handling" — [Phoronix](https://phoronix.com/news/Wayland-Weston-16.0). Treat the Weston row as doubtful.
- Clients: Qt merged color-management-v1 for 6.11, backported to 6.10 — [Phoronix](https://www.phoronix.com/news/Qt-color-management-v1). Chromium HDR video on Wayland — [Phoronix](https://www.phoronix.com/news/Chrome-Lands-Wayland-CM). Blender 5.0 HDR on Wayland — [OSnews](https://www.osnews.com/story/142777/blender-5-0-to-introduce-hdr-support-for-wayland-on-linux-but-not-for-windows/). Godot 4.7 HDR output — [report](https://www.pulse.bot/gaming/news/godot-47-will-finally-have-hdr-output-including-on-linux-with-wayland-f66e01aa-ea43-4850-b17b-05ab696edcb9/).
- NVIDIA 610.43.02 (May 2026) reported to enable HDR under Wayland for GeForce for the first time — [PCGH](https://www.pcgameshardware.de/Linux-Software-26761/News/CachyOS-Nvidia-Treiber-HDR-Linux-Wayland-1538449/) (single report).
- Developers are candid about quality. Wick, July 2026: "it looks like we might finally get HDR that isn't entirely awful" — [Wick](https://blog.sebastianwick.net/posts/display-next-hackfest-2026/).
- Display-link work is still in progress: FreeSync HDR EDID parsing is missing and its spec is not public, and HDR10+ and HDMI SBTM show no driver progress — [Hugl](https://zamundaaa.github.io/wayland,/graphics/drivers/2026/06/24/display-next-hackfest.html).
- Maintainer risk: Wick writes "I have mostly stopped working on compositor and color-related areas" after taking over Flatpak and Portals, and his Mutter prototype (dropping colord, ICC and white point in the display config, KMS offload) is not yet upstreamed — [Wick](https://blog.sebastianwick.net/posts/display-next-hackfest-2026/).
- Root cause: SPEC needed genuinely hard design work and GOV stretched it. **Verdict: OUTDATED for "does not exist"; PARTLY VALID on coverage and quality.**

**4b. Professional ICC workflows (who: photographers, print users, pixls.us community)**
- KDE lists: "No way to change gamma or manually adjust colours without generating or finding an ICC profile" — [KDE wiki](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues).
- KDE advises disabling all colour management before profiling and using DisplayCAL/ArgyllCMS only for creating the profile — [KDE UserBase](https://userbase.kde.org/Kde_wayland_for_artists). Hugl's guide: [How to profile](https://zamundaaa.github.io/wayland/2024/07/16/how-to-profile.html).
- Verification: "argyllcms being stuck on X11 is indeed a problem" — [KDE Discuss](https://discuss.kde.org/t/working-color-correction-in-plasma-wayland/28969).
- A 2026 DisplayCAL PR fixes colord profile installation failing on Wayland — [displaycal-py3 #974](https://github.com/eoyilmaz/displaycal-py3/pull/974).
- Compositor-managed colour: with a KDE profile selected, everything maps through sRGB except apps fully supporting the protocol, "of which there are very few" — [CachyOS forum](https://discuss.cachyos.org/t/wayland-and-display-calibration-color-management/22728). Double application when app and compositor both manage colour — [pixls.us](https://discuss.pixls.us/t/more-wayland-color-management-confusion/43173).
- Ansel's guide says compositor side is "fairly covered as of 2026" for GNOME and KDE, but per-monitor profile selection is manual and system profile detection is empty on Wayland — [Ansel](https://ansel.photos/en/resources/color-management-linux/).
- KDE reports Plasma 6.7 supports ICC profiles in HDR mode (search excerpt only; unverified).
- Root cause: SPEC + IMPL. On X11 apps read the monitor profile globally and own the output path; Wayland moved colour to the compositor without replacing measurement tooling. **Verdict: VALID.**

### Inferences
- Design consequence: expose a privileged, capability-gated measurement mode (bit-exact pass-through to a chosen output, with a defined patch surface). This gives calibration and verification tools a first-class path. I found no standard path for this on Wayland, only "disable everything first" guidance.
- Provide an explicit app contract: declared image description, plus a way to read effective output characterisation, so apps do not double-apply.
- Do not make colord-like external daemons authoritative: store colour state in the display configuration itself, which is where Mutter is heading.
- Budget for bus factor. A very small number of people built this stack over five-plus years.

### Gaps
- Firefox HDR, GTK colour-management and mpv status not found in this pass. Krita 6.0 "better Wayland support" was confirmed only by excerpt, and its HDR state is unknown.
- GIMP not covered.

## 5. VRR, tearing control, gaming latency and frame pacing

### Takeaway
Measured latency parity is now the better-supported position, and VRR has reached GNOME. Tearing support stays split because Mutter does not implement it. Frame-pacing protocols exist and the core spec was fixed in 2026, but rollout is thin. Xwayland remains the main penalty in one 2026 test.

### Cited Findings

**5a. VRR and tearing**
- GNOME 50: VRR no longer experimental — [mutter 50.beta notes](https://newreleases.io/project/gnome-gitlab/GNOME/mutter/release/50.beta). Sources conflict on default state: visible out of the box — [Phoronix](https://www.phoronix.com/news/GNOME-50-VRR-Not-Experimental); available but off by default — [daily.dev](https://daily.dev/posts/gnome-50-is-no-longer-treating-variable-rate-refresh-vrr-as-experimental-8zmeiv2ze).
- Remaining VRR problems are at the kernel and display level: flicker on fast rate changes, TVs blanking on HDMI toggles, and no way to set an exact refresh rate without disabling VRR — [Hugl](https://zamundaaa.github.io/wayland,/graphics/drivers/2026/06/24/display-next-hackfest.html).
- `tearing-control-v1` (staging): yes on Hyprland, Jay, KWin, Labwc, Louvre, river, Sway, Weston; no on Mutter 51, COSMIC, niri, Mir, phoc, Treeland, Wayfire, gamescope, Cage, Muffin — [wayland.app](https://wayland.app/protocols/tearing-control-v1). Sway restricts it to fullscreen — [Phoronix](https://www.phoronix.com/news/Sway-Tearing-Control-Lands).
- **Verdict: VRR complaint OUTDATED. Tearing on GNOME VALID.**

**5b. Input latency (who: competitive gamers, HN and Reddit commenters)**
- January 2025: Mort measured about 6.5 ms more cursor latency on GNOME Wayland than X11 at 144 Hz. He cautioned that it did not prove general input latency — [Mort](https://mort.coffee/home/wayland-input-latency/). The mechanism is that cursor updates wait for the next vblank where X11 can move them asynchronously, at the risk of tearing.
- July 2026: photodiode click-to-photon on KWin 6.7.2, RTX 4070 SUPER, 500 Hz: X11 faster by 0.14–0.22 ms; VRR saved 0.26–0.45 ms; Xwayland added 3.13 ms over native Wayland (8.06 vs 4.93 ms), or 1.12 ms with a DXVK low-latency fork — [Nett](https://marco-nett.de/blog/measuring-input-latency-on-linux-x11-vs-wayland-vrr-dxvk/).
- 30 Sep 2026, XDC: NVIDIA engineer Kamil Łysik on RTX 5070, 144 Hz, KWin 6.7.4, Mutter 49.7: no consistent winner, and Xwayland no longer adds a frame, while VRR had the largest effect — [secondhand report](https://dev.to/techaiwire/wayland-vs-xorg-latency-nvidia-finds-no-clear-winner-1m47).
- Conflict: Nett finds a measurable Xwayland penalty and the NVIDIA report does not. Different setups: 500 Hz versus 144 Hz, DXVK game versus microcontroller test. At 500 Hz, 3.13 ms is more than one frame (2 ms), whereas at 144 Hz one frame is 6.9 ms.
- **Verdict: OUTDATED as a general claim; PARTLY VALID for Xwayland.**

**5c. Frame pacing and FIFO**
- Frog Protocols manifesto: frog-fifo-v1 "is needed for VSync to not cause GPU starvation under Wayland and also fix the dreaded application freezing when windows are occluded" — [frog-protocols README](https://github.com/misyltoad/frog-protocols).
- SDL proposed preferring Wayland only when fifo-v1 and commit-timing-v1 are available — [SDL #9383](https://github.com/libsdl-org/SDL/pull/9383).
- Snapshot: `fifo-v1` on Hyprland, Jay, KWin, Mutter, Weston only — [wayland.app](https://wayland.app/protocols/fifo-v1). `commit-timing-v1` on Hyprland, Jay, Mutter, Weston, with KWin listed unsupported — [wayland.app](https://wayland.app/protocols/commit-timing-v1). Many others are "x", but Sway, Hyprland and niri rows are pinned to old versions. Hyprland support: [PR #12052](https://github.com/hyprwm/Hyprland/pull/12052).
- Gamescope still has a FIFO pacing issue in its nested Wayland mode — [gamescope #2412](https://github.com/ValveSoftware/gamescope/issues/2412).
- Spec-level: core Wayland had no concept of content updates or per-surface queues, though fifo and commit-timing assumed them. Wick and Julian Orth redefined the core text in terms of per-surface content update queues: "To get predictable timing, the compositor needs to defer applying commits until the GPU work finishes" — [Wick](https://blog.sebastianwick.net/posts/wayland-content-updates/).
- `presentation-time` gained flags to differentiate variable and fixed refresh rates — [wayland-protocols commits](https://github.com/wayland-mirror/wayland-protocols/commits/main).
- High-refresh limits: KWin targets 1 ms before vblank, which is tight at 1000 Hz. Blocking commits could take up to 90 ms on its main thread before a kernel patch for per-CRTC page-flip events — [Hugl](https://zamundaaa.github.io/wayland,/graphics/drivers/2026/06/24/display-next-hackfest.html).
- **Verdict: PARTLY VALID. Solved in the spec, uneven in rollout.**

### Inferences
- Design consequence: put a per-surface content update queue, with explicit readiness (fences), target presentation time, and FIFO semantics, into the core from day one. Wayland needed about 15 years to write this down.
- Make occlusion semantics explicit (a hidden surface must not block a client forever).
- Tearing and VRR should be presentation hints from the client, with policy held by the compositor, and compositors should be required to implement them or report refusal with a reason.
- Avoid a compat-layer penalty for games by supporting a direct native path (Wine/Proton-like layers) early, because Xwayland was the main remaining penalty in Nett's test.

### Gaps
- KWin's commit-timing state rests on one table only; I could not verify it against KWin sources.
- Original XDC slides not read. The NVIDIA result is secondhand.
- Mutter 51's reworked frame scheduling has no independent measurement yet.

## 6. Compositor crash recovery and session persistence

### Takeaway
The architecture makes the compositor a single point of failure. Wayland's client-side state makes recovery possible, but it needs toolkit opt-in, and only Qt ships it reliably. Session restore finally got a protocol in 2026, but real-world behaviour lags. This is one of the most valuable complaints to design around.

### Cited Findings

**6a. Everything dies with the compositor (who: desktop users, HN critics, KDE developers)**
- Critic: "Yes, Wayland is broken by design, since a single crash takes down the whole desktop". The same commenter argues the window manager and shell are more crash-prone than an X server, so moving their logic into the display server is a mistake — [HN (o11c)](https://news.ycombinator.com/item?id=46059730).
- Counterpoints in the thread: Qt clients survive since Qt 6.6, X11 can't recover from an Xorg crash, and Arcan has the most complete crash resilience — [HN](https://news.ycombinator.com/item?id=46059730).
- Mechanism: a wrapper holds the socket and restarts the compositor. KWin's `kwin_wayland_wrapper` is the default in Plasma 6. wl-restart covers Hyprland; Sway and labwc need unmerged branches — [wl-restart](https://github.com/Ferdi265/wl-restart).
- Toolkit reality: "Currently, only Qt6 supports surviving a compositor restart", and outside Plasma this needs `QT_WAYLAND_RECONNECT=1` — [wl-restart](https://github.com/Ferdi265/wl-restart). KDE announced the Qt change in 2023 — [Nate Graham](https://pointieststick.com/2023/03/10/this-week-in-kde-qt-apps-survive-the-wayland-compositor-crashing/).
- About 2024: Qt6 windows survive a KWin crash, GTK3 and Electron apps die; a commenter claimed GTK4 had some support — [KDE Discuss](https://discuss.kde.org/t/are-kwin-crashes-on-wayland-still-expected-to-take-down-all-windows/13936). GTK/Firefox fail with "Lost connection to Wayland compositor" — [Mozilla bug](https://bugzilla.mozilla.org/show_bug.cgi?id=1721453).
- Recovery is imperfect even on Qt: surviving apps must restart to work with the global menu — [KDE bug 484956](https://www.mail-archive.com/kde-bugs-dist@kde.org/msg910430.html).
- Blast-radius separation: on river 0.4 a window manager crash does not lose the Wayland session, and WMs can be hot-swapped — [Freund (search excerpt)](https://isaacfreund.com/blog/river-window-management/).
- Comparison: X11's advantage was only WM/compositor crash survival. An Xorg crash took everything with it.
- Root cause: SPEC (no reconnect or state-rehydration contract in core) + architecture. **Verdict: VALID outside Qt.** "Broken by design" overstates it, since recovery is achievable.

**6b. Session restore (who: KDE and GNOME users)**
- xdg-session-management merge request opened 17 Feb 2020, merged 23 Mar 2026 — [It's FOSS](https://itsfoss.com/news/wayland-session-management/). Released in 1.48 on 1 April 2026 — [Phoronix](https://www.phoronix.com/news/Wayland-Protocols-1.48). It is in `staging/` — [tree](https://github.com/wayland-mirror/wayland-protocols/tree/main/staging/xdg-session-management). `xx-session-management` also remains in `experimental/`.
- KWin has a draft implementation — [Neowin](https://www.neowin.net/news/kde-has-implemented-the-new-wayland-session-restore-protocol/). Sources disagree on Qt version (6.10 versus 6.11) — [KDE Discuss](https://discuss.kde.org/t/wayland-session-restore-with-a-window-placed-into-a-specific-tile/40035); [KDE bug 482816](https://bugs.kde.org/show_bug.cgi?id=482816).
- KDE still lists "Can't save and restore positions of native Wayland windows" on 27 Oct 2026 — [KDE wiki](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues).
- GNOME's path has more dependencies. Vovk said removing GNOME's built-in service manager would make session save and restore possible, tying it to systemd — [LWN](https://lwn.net/Articles/1025560/). A session save/restore portal is in progress — [Wick](https://blog.sebastianwick.net/posts/flatpak-happenings/).
- Root cause: SPEC + GOV; six years is the governing fact. **Verdict: PARTLY VALID.** Dependency note: the GNOME route is [SYSTEMD][PORTAL].

### Inferences
- Design consequence 1: make crash-survivable sessions a core contract. Split a small, boring display kernel (buffers, KMS, input routing, socket ownership) from crash-prone policy (WM, shell, effects). Define state rehydration as a mandatory client protocol behaviour, implemented once in the toolkit-level library, rather than opt-in per toolkit.
- Design consequence 2: the handoff between compositors needs KMS support too. Developers are still working on an atomic reset flag so compositor switching is reliable and smooth — [Hugl](https://zamundaaa.github.io/wayland,/graphics/drivers/2026/06/24/display-next-hackfest.html).
- Design consequence 3: unify crash-recovery, session restore and live upgrade as one mechanism (stable window identity tokens). Wayland built these separately.

### Gaps
- I did not find a GTK merge request or current official status. The claim that KDE contributed GTK patches is an unverified HN comment. Electron and SDL reconnect status not found.
- KDE's toolkit status wiki page was not located (guessed URL returned 404).

## 7. Monolithic compositor burden and fragmentation

### Takeaway
Valid and structural. Wayland folds display server, compositor and window manager into one process, wlroots and Smithay reduce the cost but do not remove it, and the feature matrix shows real fragmentation. River 0.4 is the first shipped proof that a separated model works with frame-perfect behaviour, though it remains a single-project protocol.

### Cited Findings
- River 0.4.0 split out the WM: the compositor handles rendering and input, a separate process handles layout, focus and keybindings over `river-window-management-v1` — [Linuxiac](https://linuxiac.com/river-0-4-wayland-compositor-debuts-pluggable-window-managers/).
- Freund's goals: every frame perfect, minimal latency impact, no round trip every frame or input event — [FOSDEM 2026 slides](https://fosdem.org/2026/events/attachments/GR8BFE-separating_the_wayland_compositor_and_window_manager/slides/267584/slides_vrulglc.pdf). Atomic batching of WM state is the mechanism; only one WM client may be active, and state may only change inside a manage sequence — [protocol](https://wayland.app/protocols/river-window-management-v1).
- Writing a basic but usable WM in a weekend is claimed to be feasible — [Linuxiac](https://linuxiac.com/river-0-4-wayland-compositor-debuts-pluggable-window-managers/). river-classic retains the old design for those who want it. Fedora 44/45 ship 0.4.8 — [Fedora Packages](https://packages.fedoraproject.org/pkgs/river/river/).
- Fragmentation evidence from this register (snapshot):
  - Capture: ext on wlroots-family, portal-only on KWin and Mutter.
  - Tearing: not on Mutter.
  - fifo: Hyprland, Jay, KWin, Mutter, Weston.
  - commit-timing: KWin missing per table.
  - colour: versions 1, 2, 2, 3 across Hyprland, KWin, Mutter, Jay.
- Vendor protocol proliferation: wayland.app has separate groups for KDE, Hyprland, COSMIC, River, Treeland, Weston, including parallel toplevel-management protocols — [wayland.app](https://wayland.app/protocols/).
- Client-visible cost: SDL conditions the choice of backend on protocol availability — [SDL #9383](https://github.com/libsdl-org/SDL/pull/9383). Screenshot projects document support as depending on which protocols a compositor implements — [clipt](https://github.com/DavidBoone/clipt).
- A long tail of new compositors each re-adding the same features is visible in late 2026 issue trackers, e.g. [tehuti #409](https://github.com/magnus-encoded/tehuti/issues/409), [chonkstep #51](https://github.com/iconidentify/chonkstep/issues/51).
- Root cause: architecture (SPEC). wlroots reduces work but is a C library that makes its own policy choices, and it only serves its own family. **Verdict: VALID.**

### Inferences
- Design consequence: adopt river's split as baseline: a stable WM protocol with atomic manage/render sequences, so WM crash or swap is non-fatal and policy is writable in any language. Keep latency-critical paths (input routing, cursor, presentation) in the core so no round trip sits on the hot path.
- A shared core implementation with a small conformance suite would reduce fragmentation more than a spec alone. Publishing a required-feature profile ("Desktop Profile 1") would turn the matrix into a yes/no a client can rely on.

### Gaps
- Direct fetch of Freund's blog was blocked; its content is via search excerpts, FOSDEM slides and secondary pages. No independent latency measurement of river 0.4 found. I found no evidence of any other compositor adopting `river-window-management-v1`.

## 8. Governance

### Takeaway
Slowness complaints were real and caused a visible fork, and the rules changed in September 2024. The single-NACK veto on xdg/wp survives but is now constrained. The more important remaining veto is non-implementation: GNOME and KDE can decline a protocol, and that keeps it from being universal. X11 removal is now fact on both main desktops; XLibre looks weak as a counter-movement.

### Cited Findings

**8a. Process and vetoes**
- Current rules: xdg/wp need 3 member ACKs and are "ineligible for inclusion if NACKed by any member", plus 3 open-source implementations. ext needs 2 member ACKs and one client + one server. All need in-depth review by a member. Minimum 30-day discussion, indefinite upper bound — [GOVERNANCE.md](https://raw.githubusercontent.com/wayland-mirror/wayland-protocols/main/GOVERNANCE.md).
- Members: GTK/Mutter, KWin, mesa, Mir, Qt, Smithay/Cosmic, Weston, wlroots/Sway, Chromium — [MEMBERS.md](https://raw.githubusercontent.com/wayland-mirror/wayland-protocols/main/MEMBERS.md). Hyprland, river, gamescope/Valve and Firefox are not listed. Membership is limited to "general-purpose projects", so special-purpose apps are excluded by rule.
- Frog Protocols (2024), Joshua Ashton's repository: "Wayland Protocols has long had a problem with new protocols sitting for months, to years at a time for even basic functionality", and "The main reason many users are still using X11 is because of missing functionality that we can be shipping today" — [frog-protocols](https://github.com/misyltoad/frog-protocols).
- HN quoted an unnamed Mastodon author saying the model "is totally broken", the bar for staging is "ludicrously high", and wayland-protocols is "a lot of power-tripping and useless arguing". The thread does not name the author, so do not attribute it to Ashton on that basis. Counter: "bypassing the existing protocol development just doesn't seem right" — [HN](https://news.ycombinator.com/item?id=41637527).
- Reform, September 2024: Blumenkrantz proposed that only listed members could NACK, as a last resort, with consequences for misuse — [Gettin Nacky](https://www.supergoodcode.com/gettin-nacky/). The commits landed: "add experimental protocols and their requirements" (2024-09-24), "introduce workflow improvements", "update NACK usage/restrictions" (2024-09-25) — [commit history](https://github.com/wayland-mirror/wayland-protocols/commits/main/GOVERNANCE.md).
- What the reform added, from [GOVERNANCE.md](https://raw.githubusercontent.com/wayland-mirror/wayland-protocols/main/GOVERNANCE.md):
  - `xx` experimental namespace with a two-week review (§2.1.1, §2.3.1); removal after three months of author inactivity (§2.3.2).
  - Stalemate tie-break votes (§2.4) and sponsors for non-members (§2.5).
  - NACKs must be technical, a "final resort"; misuse can bring trial by 2/3 majority and removal of the contact (§3).
  - Non-contacts mentioning a NACK face a minimum three-month ban (§3.2). This is unusually harsh and itself a culture signal.
- Reform effects are visible: `xx-zones` arrived after 2+ years and 620+ comments — [Phoronix](https://www.phoronix.com/news/Wayland-Experimental-Zones). `xx-hotkey-v1` and `xx-image-capture-color-management-v1` landed in September 2026 — [commits](https://github.com/wayland-mirror/wayland-protocols/commits/main).
- Stall record: colour about 5 years ([Phoronix](https://www.phoronix.com/news/Wayland-CM-HDR-Merged)), session management 6 years ([It's FOSS](https://itsfoss.com/news/wayland-session-management/)), capture about 3 years ([Yngvason](https://hn.jakechampion.name/reader/https://andri.yngvason.is/making-a-wayland-screen-capturing-protocol.html)). Yngvason's stated bottleneck was reviewer attention, not vetoes.
- KDE still waits on a protocol for global menus for non-Qt apps — [KDE wiki](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues).
- **Verdict: PARTLY VALID.** Historically VALID; reformed; slow review and unbounded discussion remain.

**8b. Effective veto (who: wlroots-side tool authors, users)**
- The "GNOME veto" complaint exists as sentiment — [HN](https://news.ycombinator.com/item?id=32295685); [probonopd gist](https://gist.github.com/probonopd/9feb7c20257af5dd915e3a9f2d1f2277?permalink_comment_id=4331711). I did not find a primary-source case of a GNOME NACK in this research.
- Documented cases are of non-implementation, by both major desktops: KWin refused ext-image-copy-capture ([bug 513785](https://bugs.kde.org/show_bug.cgi?id=513785)), Mutter advertises no capture protocol and has no tearing-control ([table](https://wayland.app/protocols/tearing-control-v1)). The `ext` namespace needs only 2 ACKs, so it is an escape hatch for inclusion, not for adoption.
- **Verdict: VALID, but "GNOME" alone is the wrong target.**

**8c. X11 removal and fork sentiment**
- GNOME 50 shipped March 2026 with the X11 session removed — [The Register](https://www.theregister.com/software/2026/03/19/gnome-50-debuts-with-x11-axed-wayland-front-and-center/5224877).
- Plasma 6.8 shipped 14 Oct 2026 without an X11 session. 6.6 LTS (to early 2029) and 6.7 (to early 2027) retain it — [KDE wiki](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues). A [November 2025 Register report](https://www.theregister.com/2025/11/28/kde_6_8_wayland_only/) expected the release in early 2027, which is superseded; the KDE wiki is authoritative.
- Edmundson: over 95% of Plasma 6.6 users are on Wayland, about 76% if counting Plasma 5.27; "Not everything works the same especially in specialised areas" — [Edmundson](https://planet.kde.org/david-edmundson-2026-06-02-ex-11-prepping-for-plasmas-last-x11-supported-release/). KDE says it can't promise all issues resolved — [KDE Blogs](https://blogs.kde.org/2025/11/26/going-all-in-on-a-wayland-future/).
- Forks: Trinity, Sonic (with Sonic-win), MiDesktop, Katana keep X11 options — [The Register](https://www.theregister.com/software/2026/09/30/kde-turns-30-with-plasma-68-but-the-x11-session-isnt-invited/5299781).
- XLibre: wide unofficial packaging lists — [Are We XLibre Yet](https://github.com/X11Libre/xserver/wiki/Are-We-XLibre-Yet%3F) (project's own wiki). GhostBSD is reported moving to it — [report](https://news.lavx.hu/article/ghostbsd-ditches-xorg-for-xlibre-as-red-hat-s-wayland-push-leaves-x11-fans-out-in-the-cold) (weak source). Artix made it default in April 2026, then dropped it by August citing "regressions in XLibre that remain unfixed" and extra workload — [Linuxiac](https://linuxiac.com/?p=218327).
- **Verdict: PARTLY VALID.** Users with gaps (see KDE list) are real, but the share is small and the main fork has already lost a flagship adopter.

### Inferences
- Design consequence: pair a fast experimental lane with a sunset rule from day one, use a bounded decision clock for core changes, and keep a conformance-defined desktop profile so "optional forever" cannot quietly become fragmentation.
- Give apps and middleware (browsers, game runtimes, OBS-class tools) a formal voice. Wayland's project-only membership leaves Valve, OBS and Firefox outside.
- Solve reviewer scarcity directly, with funding or rotating reviewers. The record suggests attention, not vetoes, was the commoner blocker.

### Gaps
- No primary example of a specific GNOME NACK located; GitLab pages were bot-gated (Anubis), so MR-level evidence is second-hand.
- Exact distro-level X11 removal list (Fedora, Ubuntu, RHEL) not compiled here. Fedora's XLibre position was only seen via forum excerpts, including a reported Dave Airlie comment I could not trace to an original source.

## 9. Portal/D-Bus dependence, systemd coupling and non-Linux experience

### Takeaway
The Wayland protocol does not need systemd: seatd plus wlroots compositors work on FreeBSD, Void, Devuan and Alpine. GNOME does need it, increasingly. Any integrated desktop feature (capture, file dialogs, remote) needs D-Bus and portals, and the roadmap adds systemd components to it. This is a live, growing structural issue for anyone not on mainstream Linux.

### Cited Findings
- seatd supports Linux and FreeBSD, with experimental NetBSD support — [seatd](https://sr.ht/~kennylevinsen/seatd/). elogind exposes `org.freedesktop.login1`, with systemd-dependent calls stubbed — [elogind](https://github.com/elogind/elogind/).
- Devuan: "wayland desktop without elogind" through sway + seatd — [Devuan release notes](https://mirrors.ocf.berkeley.edu/devuan-cd/devuan_daedalus/Release_notes.txt). Void: Sway via elogind or seatd — [guide](https://gist.github.com/adnan360/6cba05a3881870bf4a9e3ab2cea7709e). KDE X11 without elogind required patching and a Turnstile/Dinit stack — [Devuan forum](https://dev1galaxy.org/viewtopic.php?id=5909).
- GNOME 49 added hard dependencies: systemd-userdbd for GDM, and removal of the built-in service manager fallback. Vovk suggested affected distros "consider using systemd". Alpine expressed frustration and its founder feared losing GNOME; Chimera's founder welcomed the cleanup — [LWN](https://lwn.net/Articles/1025560/).
- Rationale deserves a fair read: Vovk called the old code "legacy behaviors and straight-up hacks" and "completely unused and untested" — [LWN](https://lwn.net/Articles/1025560/).
- Portal roadmap: systemd-appd is "a prerequisite for nested sandboxing, PipeWire support, and getting rid of the D-Bus proxy" in Flatpak-Next, with Varlink planned as a D-Bus alternative — [Wick](https://blog.sebastianwick.net/posts/flatpak-happenings/). Note the portal maintainer also works on systemd/Varlink tooling — [Wick blog index](https://blog.sebastianwick.net/).
- Practical portal failure mode without systemd: `DBUS_SESSION_BUS_ADDRESS`, `XDG_CURRENT_DESKTOP` and `WAYLAND_DISPLAY` not reaching the portal, since common fixes assume `systemctl --user import-environment` — [Devuan forum](https://dev1galaxy.org/viewtopic.php?pid=63862); [Arch forum](https://bbs.archlinux.org/viewtopic.php?id=291771). Alpine: screen sharing per wiki failed because of missing portal config — [Alpine list](https://lists.alpinelinux.org/~alpine/users/%3Cade8235e-76f4-41f1-b0cd-ed9fed4d0e31%40disroot.org%3E).
- FreeBSD (single, low-authority 2026 blog): Sway most mature; Wayfire and labwc work; Hyprland beta; KDE Plasma 6 Wayland less stable with inconsistent screenshots; GNOME quirks; PipeWire works with underrun freezes; OBS needs manual setup; no HDR; no mature RDP; NVIDIA proprietary not recommended — [freebsdsoftware.org](https://freebsdsoftware.org/blog/freebsd-wayland-2026.html). Forum users report labwc and dwl working, and Hyprland crashing on exit — [FreeBSD forums](https://forums.freebsd.org/threads/whats-waylands-status-on-freebsd.98045/).
- Kernel-level coupling: all colour, VRR and reset work above lands in KMS, amdgpu, libdisplay-info [LINUX] — [Hugl](https://zamundaaa.github.io/wayland,/graphics/drivers/2026/06/24/display-next-hackfest.html). FreeBSD's drm-kmod ports lag — [freebsdsoftware.org](https://freebsdsoftware.org/blog/freebsd-wayland-2026.html).
- **Verdicts:** "Wayland requires systemd": INVALID for the protocol, VALID for GNOME. "Integrated desktops need D-Bus and portals": VALID. "Non-Linux is second-class": VALID.

### Inferences
- Design consequence: define portable interfaces (seat, session, capability broker, IPC) with no reliance on any init system. Keep the broker in the display system's own capability model, so a working screen share requires no session bus and no environment-variable propagation.
- Pass authority through inherited handles or sockets, not environment. Most non-systemd failure reports found here are propagation bugs, which a capability-passing design structurally removes.
- Separate kernel-facing display drivers behind a thin abstraction with explicit capability reporting, so OS ports degrade gracefully. Fixes above that depend on [LINUX] KMS semantics are the hardest to carry over.

### Gaps
- I did not confirm whether xdg-desktop-portal itself hard-requires systemd; ArchWiki notes a systemd user service, and a secondary table claims GNOME and KDE backends require systemd, which is unverified.
- FreeBSD details rest on one low-authority blog and older forum threads. I found no official FreeBSD Foundation status. Alpine evidence is one mailing-list thread. No OpenBSD/NetBSD desktop reports were found.
- Source limits overall: Phoronix pages returned 403 on direct fetch, so Phoronix-cited facts come from search excerpts. GitLab and ArchWiki were bot-gated. Reddit was not reached.
