# Wayland complaint register: window management, input and desktop integration (status at 2026-11-05)

Method notes for the report writer:

- **Primary checks.** Protocol status comes from a clone of wayland-protocols (HEAD 2026-10-29, tag 1.50) and the GitLab API. Compositor claims were checked against Mutter HEAD (2026-10-28) and KWin HEAD (2026-11-05) file trees where possible.
- **wayland.app tables.** These are a snapshot. They list Mutter 51, KWin 6.7, Sway 1.11, Hyprland 0.52.1 and niri 26.04, so some rows lag current releases. Detection is by probing, so it can be wrong for gated protocols.
- **Access limits.** Phoronix pages returned 403, so Phoronix facts come from search snippets only. GitLab discussion notes returned 401, so I could read MR and issue descriptions but not review threads. Closure reasons for closed items are therefore unknown unless stated.
- **Verdict scale.** valid / partly valid / outdated / invalid. Many complaints split by compositor, and the register says so instead of averaging.

## What is the overall complaint register?

### Takeaway
The live, design-relevant complaints are:
- app-driven window placement
- a portable accessibility API
- IME architecture
- decoration consistency
- input automation that works everywhere
- clipboard managers on GNOME
- the cost of a per-compositor feature matrix

Most stale complaints are "feature X does not exist at all" claims. Many of those were replaced in 2024-2026 by "X exists, but only on some compositors, or only through D-Bus".

### Cited Findings

Evidence for every row is in the topic sections below. Root-cause key: **Spec** = spec gap, **Gov** = governance, **Impl** = implementation or adoption, **Mis** = misunderstanding. Dep = the fix depends on Linux-only or D-Bus infrastructure.

| ID | Complaint | Root cause | Status, late 2026 | Verdict | Dep |
|---|---|---|---|---|---|
| W1 | Apps cannot place their own toplevels (multi-window apps) | Spec + Gov | xx-zones is experimental, merged 2026-02-05, no compositor listed | **Valid** | None |
| W2 | Window positions not restored across runs | Spec, now Impl | xdg-session-management-v1 shipped in 1.48. Mutter, KWin, GTK, Firefox, Chromium, SDL have it; wlroots MR open | **Partly valid** (rollout) | None |
| W3 | App cannot request always-on-top | Spec (deliberate) | MR !369 and issue #260 both closed; no protocol. User or compositor rules only | **Valid** | None |
| W4 | Window icons cannot be set | Impl | xdg-toplevel-icon-v1 in staging. KWin yes, Mutter no | **Partly valid** | None |
| W5 | Apps cannot raise or focus themselves | Spec by design + Impl | xdg-activation-v1 near-universal, but behaviour differs and token plumbing is incomplete | **Partly valid** | Token handoff between processes uses env vars or D-Bus activation (background knowledge, not checked) |
| W6 | Cannot show a window without activating it | Spec | !538 opened 2026-10 | **Valid** (niche) | None |
| W7 | No minimized state, global cursor position, or primary display | Spec | Still documented as limits by SDL | **Valid** (minor) | None |
| H1 | No global hotkeys on Wayland | Impl | GlobalShortcuts portal on GNOME, KDE, Hyprland | **Outdated** as stated | **D-Bus, portal** |
| H2 | Apps cannot choose or rebind their trigger; varies by compositor | Spec + Gov | xx-hotkey-v1 experimental, merged 2026-09-10; Hyprland ships an earlier version, niri PR | **Valid** | The portal needs D-Bus; xx-hotkey does not |
| I1 | No xdotool replacement | Spec + Gov | libei+portal on GNOME/KDE; wlr protocols elsewhere; no standard shared by both | **Partly valid** | **D-Bus portal** for GNOME/KDE path |
| I2 | KVM-style input capture missing | Impl | InputCapture on GNOME, KDE, Hyprland; not in wlr or COSMIC portals | **Partly valid** | **D-Bus, libei** |
| I3 | Cannot switch layout from scripts or per window | Spec | Issue #296 closed, #209 open; compositor-specific IPC only | **Valid** | None |
| I4 | Pointer warping impossible | Spec, now Impl | pointer-warp-v1 staging; Mutter, KWin, Hyprland yes; Sway 1.11 and others no | **Outdated** on GNOME/KDE, **valid** elsewhere | None |
| I5 | No mouse capture for games | Mis | pointer-constraints and relative-pointer near-universal | **Outdated** | None |
| M1 | IME stack is fragmented and unstable | Spec + Gov + Impl | Three different IME backends; xx-input-method experimental; multi-IME MRs open | **Valid** | **IBus D-Bus** on GNOME |
| M2 | CJK candidate popups misplaced | Spec + Impl | Live bugs in Mutter, fcitx5, fractional scaling | **Valid** | None |
| M3 | Electron/Chromium IME off by default | Impl | Reports through 2026 of flags still needed | **Partly valid** | None |
| D1 | GNOME refuses server-side decorations | Gov (policy) | Mutter still lacks xdg-decoration | **Valid** | None |
| D2 | Decorations inconsistent per toolkit | Spec + Impl | libdecor fallback; Electron frameless CSD only from v41 | **Valid** | None |
| D3 | Hung app cannot be moved or closed | Spec + partial Mis | Ping semantics unspecified; compositor can still act | **Partly valid** | None |
| A1 | Screen readers do not work on Wayland | Impl | Orca works on GNOME and KDE; niri has the interface; others vary | **Outdated** on GNOME/KDE, **valid** elsewhere | **D-Bus, AT-SPI** |
| A2 | No standard, portable a11y API | Spec + Gov + funding | Ad-hoc `org.freedesktop.a11y.*` D-Bus; Orca hard-coded as trusted; #149 open | **Valid, most serious** | **D-Bus** throughout |
| A3 | Voice, OCR and scripted AT have no path | Spec + Impl | No stable screen-reading and input-injection combination across compositors | **Valid** | **Portal, D-Bus** |
| A4 | Newton has not delivered | Funding | No 2025-26 evidence of progress found | **Valid, as far as visible** | Draft was Wayland-native |
| C1 | Clipboard lost when the app closes | Spec + Impl | Mutter preserves CLIPBOARD; design still source-held | **Outdated** on GNOME, **partly valid** on minimal compositors | None |
| C2 | Clipboard managers do not work | Gov (policy) | ext-data-control broad, but not in Mutter | **Valid** on GNOME, **outdated** elsewhere | None |
| C3 | Primary selection missing or fragile | Impl | Widely supported; Mutter #4718 open | **Partly valid** | None |
| C4 | Drag-and-drop problems | Impl + Spec | toplevel-drag only on KWin, Mutter, Jay; Firefox bugs | **Partly valid** | None |
| P1 | "Wayland breaks everything" gist | Mixed | Still updated; mix of live and stale items | **Partly valid** | n/a |
| P2 | App developers carry a portability burden | Spec + Gov | Electron, SDL, Wine, Godot all document workarounds | **Valid** | Often portals |
| P3 | Xwayland is not a full escape hatch | Impl | Blur, emulation and hotkeys need opt-ins | **Partly valid** | libei for XTEST |
| P4 | Feature availability is per compositor; process is slow | Gov | Veto rules; apps excluded from membership | **Valid** | n/a |

### Inferences
- The pattern across the register: a capability is removed for security or policy reasons, then restored years later as a brokered, permissioned path. The restored path often runs on D-Bus and is compositor-specific.
- That leaves one recurring design question: which privileged capabilities exist, and who grants them? A system that treats those capabilities as first-class from day one avoids most of this register.

### Gaps
- No quantitative user-sentiment data found beyond KDE's roughly 73% Wayland-session figure ([search summary of KDE/Phoronix coverage](https://www.phoronix.com/news/KDE-Wayland-Is-The-Future)).

## Window positioning, session restore, stacking, icons and activation

### Takeaway
Session restore is now solved at protocol level, and rollout is under way. Arbitrary app-driven placement is still unsolved in practice: xx-zones is experimental with no compositor listed, and absolute coordinates were vetoed. Always-on-top has been refused twice.

### Cited Findings

**W1: placement**
- Who raises it:
  - mpv and xterm `--geometry` users, in [wayland-protocols #72](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/72), still open.
  - Electron: "the compositor — not the app developer — decides where it goes", and `win.setPosition(x, y)` and `screen.getCursorScreenPoint()` are unsupported ([Electron blog, 2026-03-17](https://electronjs.org/blog/tech-talk-wayland)).
  - SDL: "Wayland does not allow toplevel windows to position themselves programmatically" ([SDL README-wayland](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)).
  - Wine: positioning bugs and workarounds, including moving windows to the top-left ([Wine MR7919](https://list.winehq.org/archives/list/wine-gitlab@list.winehq.org/thread/2NTLBECHB2PZSAK7NLIDYYCGNUZN5LWD)).
  - Hackaday: "the Wayland project keeps shooting down proposals" ([Hackaday, 2025-11-11](https://hackaday.com/2025/11/11/waylands-never-ending-opposition-to-multi-window-positioning/)).
- History, from Matthias Klumpp's proposal:
  - The global-coordinate proposal "was NACK'ed by Weston (and GNOME later) for the XDG namespace". [!247](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/247) closed 2024-10-19.
  - Window-relative positioning ([!249](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/249)) "would just make absolutely everybody unhappy" ([!264 description](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/264)).
- xx-zones design: "a new per-client *local* coordinate system, provided by the compositor and attached to one output". The compositor can reshape zones and eject windows, and handles can be shared with trusted processes ([!264](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/264)).
- xx-zones status:
  - Merged 2026-02-05 to `experimental/` after 652 notes. Its labels still say "Needs acks" and "Needs implementations" ([GitLab API, !264](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/264)).
  - Shipped with 1.48 per [Phoronix snippet](https://www.phoronix.com/news/Wayland-Protocols-1.48).
  - [wayland.app](https://wayland.app/protocols/xx-zones-v1) shows "No compositor support found".
  - Hackaday notes KWin's separate kwin-zones, used commercially in automotive ([Hackaday](https://hackaday.com/2025/11/11/waylands-never-ending-opposition-to-multi-window-positioning/)).
  - I found no zones MR in Mutter or KWin by title search.
- Scope change: the original goal included per-app layering, but the merged XML's requests are only `get_zone`, `get_zone_item`, `get_zone_from_handle`, `set_position`, `add_item`, `remove_item` and `destroy` ([xx-zones-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/experimental/xx-zones/xx-zones-v1.xml)). No stacking request remains.

**W2: session restore**
- Who raises it: [KDE bug 15329](https://bugs.kde.org/show_bug.cgi?id=15329), still ASSIGNED, last changed 2026-11-03. It is listed first in KDE's [Known Significant Issues](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues) (edited 2026-10-27). Stapelberg: "Sway does not open Chrome windows on the workspace on which I closed them" ([blog, 2026-01-04](https://michael.stapelberg.ch/posts/2026-01-04-wayland-sway-in-2026/)).
- Protocol: [!18](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/18) merged 2026-03-23 after 312 notes. The opened-February-2020 date comes from [It's FOSS](https://itsfoss.com/news/wayland-session-management/). The text dates to a [2018 mailing-list post](https://lists.freedesktop.org/archives/wayland-devel/2018-February/037236.html). It shipped in [1.48 on 2026-04-01](https://www.phoronix.com/news/Wayland-Protocols-1.48).
- Implementations:
  - [Mutter !4806](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/4806), merged 2026-07-03. An earlier experimental version went in via [!3825](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/3825) in 2024.
  - [KWin !8985](https://invent.kde.org/plasma/kwin/-/merge_requests/8985), merged 2026-04-13.
  - [GTK !9766](https://gitlab.gnome.org/GNOME/gtk/-/merge_requests/9766), merged 2026-04-07.
  - [Firefox bug 2044701](https://bugzilla.mozilla.org/show_bug.cgi?id=2044701), FIXED, target 154.
  - [Chromium](https://www.phoronix.com/news/Chrome-XDG-Session-Management) and [SDL](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md).
  - [wlroots !5321](https://gitlab.freedesktop.org/wlroots/wlroots/-/merge_requests/5321) is still open.
- Weakness in the semantics: "Compositors may store session information up to any arbitrary level... Clients must account for missing sessions and partial session restoration" ([xdg-session-management-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/xdg-session-management/xdg-session-management-v1.xml)).
- Early bugs in Mutter:
  - [#5181](https://gitlab.gnome.org/GNOME/mutter/-/issues/5181): state saved only on unmanage, so a crash loses it.
  - [#5174](https://gitlab.gnome.org/GNOME/mutter/-/issues/5174): `remove_toplevel` cannot remove earlier state.
  - [#5168](https://gitlab.gnome.org/GNOME/mutter/-/issues/5168): crash when launching Firefox.

**W3: always-on-top**
- [!369](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/369) proposed a creation-time-only request for picture-in-picture and was closed in 2024. It noted that, unlike `_NET_WM_STATE_ABOVE`, the request was limited "to prevent malicious use".
- [Issue #260](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/260) (mini-players, meeting windows) was closed 2025-09-10.
- No such protocol appears in the current staging or experimental tree ([repo](https://gitlab.freedesktop.org/wayland/wayland-protocols)).
- The nearest helper is [xdg-toplevel-tag-v1](https://wayland.app/protocols/xdg-toplevel-tag-v1) (KWin, Mutter, Hyprland, Jay, Muffin), which gives a stable window tag that compositor rules could target.

**W4: icons**
- [xdg-toplevel-icon-v1](https://wayland.app/protocols/xdg-toplevel-icon-v1) is listed for KWin, Jay, Labwc and Muffin, and not for Mutter 51, Sway 1.11, Hyprland or niri.
- The Mutter tree has no matching file ([Mutter src/wayland](https://gitlab.gnome.org/GNOME/mutter/-/tree/main/src/wayland)). A search summary citing "Mutter 49.2" appears to be wrong.
- SDL documents the compositor dependency ([README](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)).

**W5, W6: activation**
- [xdg-activation-v1](https://wayland.app/protocols/xdg-activation-v1) is listed for nearly all compositors. Weston, Cage, GameScope and Treeland are the exceptions in the snapshot.
- Developer pain: when Slack calls `win.focus()`, GNOME shows a notification and KDE flashes the panel icon. "Neither outcome is what the app's developers had in mind" ([Electron](https://electronjs.org/blog/tech-talk-wayland)).
- Plumbing gap: opening files from a Konsole command does not raise existing windows ([KDE bug 442265](https://bugs.kde.org/show_bug.cgi?id=442265), in progress).
- Inverse case: there is no reliable "do not activate". "Toolkit hints to prevent newly mapped windows from being activated are not always honored" ([!538](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/538), [#331](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/331), Visual Pinball).

**W7: small state gaps**
- SDL lists no minimized reporting, no native primary display, and no global cursor position ([README](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)).

### Inferences
- Session management keeps coordinates private to the compositor, so it does not help a client that wants to compute a layout. W1 and W2 are different problems and should be designed separately.
- A workable model looks like a client-local coordinate frame that the compositor may override and that reports failure. `position_failed` in xx-zones is the important idea, because apps get an answer instead of silent ignoring.
- Treat activation as a transferable, auditable capability with defined behaviour on denial. The inconsistency Electron describes is a spec gap in the failure path, not in the token mechanism.

### Gaps
- Why !369 and #260 were closed, and the NACK arguments in !247: review threads were inaccessible (401).
- Which KWin and Plasma release first shipped session management. The merge date suggests Plasma 6.7, unverified. Why KDE's page still lists bug 15329 is also unverified, though app and Qt adoption is the likely reason.
- GNOME 51's [release notes](https://release.gnome.org/51/) do not mention session restore, although the merge date implies it is in Mutter 51.

## Global hotkeys

### Takeaway
"No global hotkeys" is outdated on GNOME, KDE and Hyprland. The live complaint is the portal's model, where the app cannot reliably choose or read back its trigger, plus its D-Bus dependency and its absence on wlroots. xx-hotkey-v1 exists because of that complaint.

### Cited Findings
- Portal backends, from their shipped manifests:
  - [KDE](https://invent.kde.org/plasma/xdg-desktop-portal-kde/-/raw/master/data/kde.portal), [GNOME](https://gitlab.gnome.org/GNOME/xdg-desktop-portal-gnome/-/blob/main/data/meson.build) and [Hyprland](https://raw.githubusercontent.com/hyprwm/xdg-desktop-portal-hyprland/master/hyprland.portal) implement GlobalShortcuts.
  - [xdg-desktop-portal-wlr](https://raw.githubusercontent.com/emersion/xdg-desktop-portal-wlr/master/wlr.portal) offers only Screenshot and ScreenCast.
  - [COSMIC](https://raw.githubusercontent.com/pop-os/xdg-desktop-portal-cosmic/master/data/cosmic.portal) does not list it.
- GNOME gained it in version 48 per [community reports](https://discussion.fedoraproject.org/t/xdg-global-keybinds-portal-in-gnome/121019). A [Handy PR comment](https://github.com/cjpais/Handy/pull/1300) says GNOME 49's portal rejects non-Flatpak `bind_shortcuts` (single source, unverified).
- The strongest critique is the [!525 description](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/525):
  - The action-registration model "makes the user pick the trigger out-of-band... inverts the UX of every other platform".
  - The app "can only suggest a trigger with no feedback on what got bound, can't rebind from its own UI".
  - The portal "can't even return a stable parsable representation of the current binding".
  - It also requires "a running portal and D-Bus session, which users of many standalone compositors don't have".
- xx-hotkey-v1:
  - Merged to experimental 2026-09-10, before the [1.50 tag of 2026-10-29](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/tags).
  - Bind, deny or revoke, with reason codes. The pressed event carries a serial for xdg-activation.
  - Non-goals: chords and sequences.
  - Suggested policy: triggers with ctrl, alt or super are acceptable, and bare character keys are not ([xx-hotkey-v1.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/experimental/xx-hotkey/xx-hotkey-v1.xml)).
  - Earlier form in Hyprland 0.56.0. A niri PR is open; clients are Vicinae, Ghostty and an OBS PR ([!525](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/525)).
- Competing design: [!526](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/526), open, has a privileged client register actions and bind triggers.
- Other evidence:
  - Mumble could not bind mouse buttons through KDE's interface ([Mumble PR](https://github.com/mumble-voip/mumble/pull/5976)).
  - xdg-desktop-portal-kde 6.7.4 broke an app's shortcut after restart ([1Password forum](https://www.1password.community/developers-69/linux-kde-wayland-global-shortcut-ctrl-shift-space-does-not-work-after-1password-restarts-25707)).
  - Electron says `globalShortcut` depends on "the desktop environment and portal versions" ([Electron](https://electronjs.org/blog/tech-talk-wayland)).
  - [dec05eba's "mostly useless" post](https://dec05eba.com/2024/03/29/wayland-global-hotkeys-shortcut-is-mostly-useless/) could not be fetched, so only the title is confirmed.
- X11 compatibility: KWin has opt-in `XwaylandEavesdrops` settings ([kwin.kcfg](https://invent.kde.org/plasma/kwin/-/blob/master/src/kwin.kcfg)).

### Inferences
- Support both modes: app-proposed triggers with explicit accept or deny, and user override. Both are needed, and each camp's proposal covers only one.
- Conditional consumption (see accessibility) and push-to-talk (press and release) should be in the same design. xx-hotkey has `triggered` and `released`, but it has no conditional consume.

### Gaps
- Whether GNOME or KDE have stated a position on xx-hotkey. It has no listed ACK, and the review thread is inaccessible.

## Input emulation, layouts, pointer warp and games

### Takeaway
Input injection exists, but on two incompatible tracks: portal plus libei on GNOME and KDE, and wlr protocols on wlroots-family compositors. There is no one-liner equivalent of xdotool that works everywhere. Pointer warp and locking are largely solved on major desktops. Layout control has no protocol at all.

### Cited Findings

**I1, I2: emulation and capture**
- Who raises it:
  - The gist lists xdotool, AutoKey, password-manager auto-type and input injection ([gist](https://gist.github.com/probonopd/9feb7c20257af5dd915e3a9f2d1f2277)).
  - Piotr Dabrowski: "automation tools are broken (xdotool)" ([plasma-devel, 2026-02-02](https://mail.kde.org/pipermail/plasma-devel/2026-February/123879.html)).
  - nocoffei: libei "seems to be brand new and doesn't quite work right" ([GNOME Discourse, 2026-05-31](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)).
- libei design: part of the RemoteDesktop and InputCapture portals since 1.17 in mid-2023. The project's README positions it for xdotool-style use, and Xwayland can forward XTEST to it ([libei README](https://sources.debian.org/src/libei/1.5.0-2/README.md)). liboeffis is a helper for apps that do not want to talk to the portal over D-Bus directly ([libei docs](https://libinput.pages.freedesktop.org/libei/api/)).
- Implementation split:
  - GNOME: RemoteDesktop and InputCapture ([x-d-p-gnome](https://gitlab.gnome.org/GNOME/xdg-desktop-portal-gnome/-/blob/main/data/meson.build)).
  - KDE: both, with an EIS plugin in [KWin](https://invent.kde.org/plasma/kwin/-/tree/master/src/plugins/eis), including 2026 fixes such as [!9891](https://invent.kde.org/plasma/kwin/-/merge_requests/9891).
  - Hyprland: InputCapture only ([manifest](https://raw.githubusercontent.com/hyprwm/xdg-desktop-portal-hyprland/master/hyprland.portal)).
  - COSMIC: RemoteDesktop only ([manifest](https://raw.githubusercontent.com/pop-os/xdg-desktop-portal-cosmic/master/data/cosmic.portal)).
  - wlr portal: neither ([manifest](https://raw.githubusercontent.com/emersion/xdg-desktop-portal-wlr/master/wlr.portal)).
- wlroots track: [virtual-keyboard-v1](https://wayland.app/protocols/virtual-keyboard-unstable-v1) and [wlr-virtual-pointer](https://wayland.app/protocols/wlr-virtual-pointer-unstable-v1) are absent from Mutter and KWin in the table. wlroots-based receivers without libei have modifier limitations ([Lan Mouse README](https://rust-digger.code-maven.com/src/lan-mouse-0.10.0/README.md)).
- Standardization: [!211 ext-virtual-keyboard](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/211) is open, 1 ACK of 2. [!12 virtual-pointer](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/12) closed unmerged.
- Compatibility: KWin has an [Xwayland EIS context](https://invent.kde.org/plasma/kwin/-/blob/master/src/plugins/eis/xwaylandeiscontext.cpp), so XTEST emulation can be bridged. Plasma 6.8 notes support for "version 1.6 of the Emulated Input system" ([9to5Linux](https://9to5linux.com/kde-plasma-6-8-desktop-environment-officially-released-heres-whats-new)), which is probably libei 1.6.

**I3: keyboard layouts**
- Protocol: the client receives the keymap and has no request to change it. [#296 per-window layouts](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/296) is closed and [#209 layout semantics](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/209) open.
- Complaints:
  - [KDE 511832](https://bugs.kde.org/show_bug.cgi?id=511832): per-window layouts, a regression from X11, asks for a D-Bus or scripting API.
  - [KDE 470470](https://bugs.kde.org/show_bug.cgi?id=470470): no `setxkbmap` equivalent.
  - [KDE 455431](https://bugs.kde.org/show_bug.cgi?id=455431): Spare Layouts, on KDE's [issue list](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues).
  - Hyprland users script it with [compositor IPC](https://awesome.ecosyste.ms/projects/github.com%2FMahouShoujoMivutilde%2Fhyprland-per-window-layout).

**I4, I5: warp, lock, games**
- Claim: "no mouse-grabbing protocol", and pointer-warp "is still broken", "required by virtually every game" ([Dabrowski](https://mail.kde.org/pipermail/plasma-devel/2026-February/123879.html)).
- Status: [pointer-constraints](https://wayland.app/protocols/pointer-constraints-unstable-v1) and [relative-pointer](https://wayland.app/protocols/relative-pointer-unstable-v1) are near-universal. [pointer-warp-v1](https://wayland.app/protocols/pointer-warp-v1) (staging, in [1.45](https://www.phoronix.com/news/Wayland-Protocols-1.45)) is listed for Mutter, KWin, Hyprland, Jay and Muffin, not Sway 1.11, niri 26.04, COSMIC, Labwc, Wayfire or Weston.
- Warp remains constrained: the compositor decides, the pointer must be focused on the surface, and warp is not a substitute for locking ([wayland.app](https://wayland.app/protocols/pointer-warp-v1)). SDL says warps are typically limited to the focused window ([README](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)).
- [keyboard-shortcuts-inhibit](https://wayland.app/protocols/keyboard-shortcuts-inhibit-unstable-v1) covers VMs and remote desktops on most large compositors. Mutter also has an [Xwayland keyboard grab](https://gitlab.gnome.org/GNOME/mutter/-/blob/main/src/wayland/meta-xwayland-grab-keyboard.c).
- Residual game issues: niri recommends Gamescope for fullscreen games and cursor locking ([niri docs](https://niri-wm.github.io/niri/Application-Issues.html)). Stapelberg reports double-firing shortcuts and pointer lag on Sway with NVIDIA, which is implementation-level ([blog](https://michael.stapelberg.ch/posts/2026-01-04-wayland-sway-in-2026/)).

### Inferences
- nocoffei's statement that absolute mouse positioning is "absolutely not supported" appears overstated for injection. From background knowledge, libei has absolute-pointer devices and wlr-virtual-pointer has absolute motion. This was not verified in this session.
- Injection needs one capability with scoped grants: per-app, per-seat, persistent with user consent. The failure here is two incompatible tracks, not missing primitives.
- Layout selection needs a defined owner. Policy (per-window, per-app) belongs to the compositor, and scripts need a sanctioned control API.

### Gaps
- Whether portal consent can be persisted for unattended scripts on each compositor was not established. Likewise, I did not establish real-world maturity of xdotool ports built on libei.
- Deskflow's current InputCapture support was not found.

## Input methods and CJK

### Takeaway
This complaint is valid. The ecosystem has three IME backends, an old client protocol being revised, and a replacement still experimental. Candidate placement failures are live in 2026, and the IME server has no standard popup or key-filter story on GNOME or KDE.

### Cited Findings
- Backend split:
  - GNOME uses text-input-v3 with the IBus D-Bus protocol.
  - KDE uses `zwp_input_method_v1`.
  - Sway and other wlroots compositors use `zwp_input_method_v2`.
  - Weston is v1 only ([Fcitx wiki](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland)).
- [input-method-v2 table](https://wayland.app/protocols/input-method-unstable-v2): absent on Mutter and KWin.
- Conflict resolved: a [Discourse commenter](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230) says KWin supports input_method_v2 behind a settings gate. KWin HEAD contains only [`inputmethod_v1`](https://invent.kde.org/plasma/kwin/-/tree/master/src/wayland), and a source grep for `zwp_input_method_manager_v2` found nothing. The commenter appears to mean v1.
- Accessibility overlap: in a thread about voice-control text entry, tauin points to input_method_v2 and text_input_v3 and calls GNOME's lack of input_method_v2 a GNOME issue ([Discourse](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)).
- Popups: without global coordinates Fcitx cannot place its own window, and on GNOME the popup "is not able to be displayed over gnome-shell UI"; Kimpanel is the workaround ([Fcitx wiki](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland)).
- Live placement bugs:
  - [Mutter #5005](https://gitlab.gnome.org/GNOME/mutter/-/issues/5005): cursor and preedit rectangles for CJK candidates.
  - [Mutter #4929](https://gitlab.gnome.org/GNOME/mutter/-/issues/4929): multi-area positioning for Pinyin.
  - [fcitx5 #1696](https://github.com/fcitx/fcitx5/issues/1696): stale `cursor_rect` after maximize.
  - [Omarchy #16374](https://github.com/omacom/omarchy/issues/16374): popup drift with fractional scaling.
- Other live bugs:
  - [Mutter #5086](https://gitlab.gnome.org/GNOME/mutter/-/issues/5086): forwarded keys lose modifiers.
  - [cosmic-comp #2947](https://github.com/pop-os/cosmic-comp/issues/2947): text-input-v3 swallows keys with Pinyin.
  - [schnelle-umlaute #168](https://github.com/Maik-0000FF/schnelle-umlaute/issues/168): fcitx5 5.1.23 commit regression.
- Toolkit and app issues:
  - Electron needs `--enable-wayland-ime` ([hermes-agent #143425](https://github.com/NousResearch/hermes-agent/issues/143425), [codex #59558](https://github.com/openai/codex/issues/59558)).
  - The Fcitx wiki says Chromium has a v3 "protocol interpretation difference" on KWin, with a warning that the section may be stale.
  - Qt recommends 6.8.2+ for v3 ([Fcitx wiki](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland)).
  - GTK 4.20+ dead keys and Compose rely on an IME unless `GTK_IM_MODULE=simple` ([niri docs](https://niri-wm.github.io/niri/Application-Issues.html)).
- Spec progress:
  - [text-input 3.2 (!282)](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/282), merged 2026-04-01, adds hints such as `preedit_shown`, an `action` event and a `language` event ([XML](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/unstable/text-input/text-input-unstable-v3.xml)). wayland.app lists v2 of the interface in Mutter and KWin.
  - Experimental xx-text-input, xx-input-method and [xx-keyboard-filter](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/tree/main/experimental/xx-keyboard-filter) (Dorota Czaplejewicz maintains the last) add a defined popup and filtering without arbitrary key generation.
  - Still open: [!517](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/517) and [!523](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/523) (multiple IME clients), and [!368](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/368), whose author notes slow volunteer development.

### Inferences
- Treat text input as a three-party contract (client, compositor, IME) from day one, with a first-class popup role, caret and preedit geometry in surface-local units, and defined scale handling. Most live bugs are geometry and sync bugs at those seams.
- Key filtering and on-screen input also serve accessibility. Designing them separately repeats the current split between IME and a11y.

### Gaps
- No direct statements by CJK users about relative severity on GNOME vs KDE in 2026. Bug counts are a proxy. Chromium's current v3 default was not established.

## Client-side vs server-side decorations

### Takeaway
GNOME still does not implement xdg-decoration, so every cross-toolkit app must carry CSD or libdecor. The result is inconsistency, and CSD makes basic window controls depend on the client. It is primarily a policy dispute, and a design can settle it by making a clear default.

### Cited Findings
- [xdg-decoration](https://wayland.app/protocols/xdg-decoration-unstable-v1) is listed for most compositors, but not Mutter 51, Muffin, Weston or GameScope. No matching Mutter file or MR was found ([Mutter src/wayland](https://gitlab.gnome.org/GNOME/mutter/-/tree/main/src/wayland)).
- blister.zip claims "every production-ready desktop compositor other than GNOME's mutter". That overlooks Weston and Muffin. It also says "libdecor is the worst of both worlds", and that some apps offer no titlebar so users "can't move or resize them easily", citing DaVinci Resolve ([essay](https://blister.zip/posts/gnome-ssd)).
- GNOME-side reasoning: "It is entirely true that wayland expects windows to draw their own decorations." The protocol is optional, and "a compositor is explictly allowed to refuse" (Zander Brown, [GNOME Discourse, 2021](https://discourse.gnome.org/t/proper-way-to-render-window-decorations-on-wayland-for-non-gtk-apps/6734)). Brown's quote is a community-level statement. I did not find a recent formal maintainer position.
- App burden:
  - SDL: if libdecor is missing "the decorations will be missing" ([README](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)).
  - Electron: frameless windows "did not support CSD at all" before Electron 41 ([Electron](https://electronjs.org/blog/tech-talk-wayland)).
  - JetBrains needs a decoration-style workaround on niri ([niri docs](https://niri-wm.github.io/niri/Application-Issues.html)).
- Protocol activity:
  - [!403](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/403) (staging xdg-decoration-v1) and [!324](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/324) (v2) are open.
  - [!537](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/537) (Xaver Hugl, server-side borders without titlebar, 2026-09) is open.
  - [!274](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/274) (overlay) and [!461](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/461) (decoration theme) are open.
- Unresponsive apps: xdg-shell ping says "It's unspecified what will happen if the client doesn't respond" ([xdg-shell.xml](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/stable/xdg-shell/xdg-shell.xml)). Mutter does have a close dialog ([meta-close-dialog.c](https://gitlab.gnome.org/GNOME/mutter/-/blob/main/src/core/meta-close-dialog.c)).

### Inferences
- D3 is partly valid. A hung CSD client cannot service its own titlebar, so the titlebar drag and close button fail. The compositor can still act through keyboard or modifier-drag paths and its own close dialog. Those paths are not discoverable, and ping policy is undefined.
- !537 shows even KDE wants a middle ground. The useful design is compositor-guaranteed frame behaviour (move, resize, close, hang handling) separate from what the client draws in its title area.

### Gaps
- Mutter issue #217 and any recent GNOME maintainer statement were not read directly.

## Accessibility

### Takeaway
This is the most serious register entry. Screen reading on GNOME and KDE now works through private D-Bus interfaces that were designed around Orca, not through a standard. Everything else (voice control, OCR-driven tools, scripted AT, smaller compositors) has no portable path. Newton, the redesign, shows no visible progress since 2024-25.

### Cited Findings

**Architecture and root cause**
- AT-SPI is D-Bus based. It is slow because each query is an IPC round trip, and it predates Wayland and Flatpak ([GNOME STF report](https://blogs.gnome.org/tbernard/2025/04/11/gnome-stf-2024/)).
- Screen readers need conditional key consumption. Tait Hoyem: "a protocol for intercepting, and conditionally consuming any events should be created". Bare `h`, `i` or `t` are consumed only in some contexts ([#149 a11y_input_v1](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/issues/149), opened 2023, still open).
- The GlobalShortcuts portal is inadequate because Orca "will no longer be able to *conditionally* consume keys" ([Orca #339](https://gitlab.gnome.org/GNOME/orca/-/issues/339)).

**What shipped**
- `org.freedesktop.a11y.KeyboardMonitor` (`GrabKeyboard`, `WatchKeyboard`, `SetKeyGrabs`, `KeyEvent`) and `org.freedesktop.a11y.PointerLocator` ([Mutter XML](https://gitlab.gnome.org/GNOME/mutter/-/blob/main/data/dbus-interfaces/org.freedesktop.a11y.xml)). In Mutter since [!4217](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/4217), merged 2025-02-25.
- KWin implements both, in [`a11ymanager.cpp`](https://invent.kde.org/plasma/kwin/-/blob/master/src/a11ymanager.cpp). PointerLocator landed in [!9825](https://invent.kde.org/plasma/kwin/-/merge_requests/9825), 2026-08-29.
- niri reimplemented it, citing KWin and Mutter sources ([freedesktop_a11y.rs](https://github.com/niri-wm/niri/blob/main/src/dbus/freedesktop_a11y.rs)).
- "Mouse Review can now be used in Wayland sessions" ([GNOME 50](https://release.gnome.org/50/)).
- Plasma 6.8 adds a built-in dwell clicker ([linuxiac](https://linuxiac.com/kde-plasma-6-8-released-drops-x11-sessions-after-30-years-of-kde/)). Plasma 6.6 added Slow Keys and Reduced Motion on Wayland ([AlternativeTo](https://alternativeto.net/news/2026/2/kde-plasma-6-6-adds-virtual-keyboard-spectacle-text-recognition-and-improved-accessibility)).

**Weak points**
- Trust is by well-known name. Mutter allows the sender `org.gnome.Orca.KeyboardMonitor` ([meta-a11y-manager.c](https://gitlab.gnome.org/GNOME/mutter/-/blob/main/src/backends/meta-a11y-manager.c)). KWin compares the caller to the owner of that same name ([a11ymanager.cpp](https://invent.kde.org/plasma/kwin/-/blob/master/src/a11ymanager.cpp)).
- A third-party project notes that when Orca is not running, any unsandboxed process can claim that name "and then receive every key, passwords included" ([nidara #840](https://github.com/nidara-project/nidara-desktop/issues/840)). KWin has an open hardening MR ([!9851](https://invent.kde.org/plasma/kwin/-/merge_requests/9851)).
- Other assistive tools cannot use it without impersonating Orca.
- Still being debugged: Orca modifiers "remain pressed forever" ([KWin !9913](https://invent.kde.org/plasma/kwin/-/merge_requests/9913), open 2026-11-03). Touch monitoring is an open MR ([Mutter !5050](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/5050)). One project reports the compositor sends Orca no keys while the session is locked ([tuna-desktop PR 940](https://github.com/tuna-os/tuna-desktop/pull/940)).
- Orca clipboard commands need GPaste on non-KDE Wayland and Klipper on KDE ([Orca README](https://gitlab.gnome.org/GNOME/orca/-/raw/main/README.md)).
- Mapping AT-SPI trees to surfaces has no accepted standard. [!493 dbus_annotation](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/493) has 1 of 3 ACKs (KDE). KWin's use of it is [draft !8883](https://invent.kde.org/plasma/kwin/-/merge_requests/8883). It would also serve global menus ([KDE bug 424485](https://bugs.kde.org/show_bug.cgi?id=424485)).

**Who raises it**
- nocoffei (KDE user relying on Talon voice control, gaze-ocr and xdotool-style injection): text input is "the most basic task" yet seems "impossible in a truly 'Wayland' way", and it is "a failing of wayland-protocols as a concept" that availability varies ([Discourse, 2026-05-31](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)).
- A blind user (fireborn): "AT-SPI was fragile. Orca was inconsistent or silent." wlroots compositors do not reliably support the D-Bus interfaces; xdotool, xclip, xwininfo and ocrdesktop are "broken or unported"; and for headless GUI workflows "Nothing comparable exists" ([blog, 2025-06-19](https://fireborn.mataroa.blog/blog/i-want-to-love-linux-it-doesnt-love-me-back-post-4-wayland-is-growing-up-and-now-we-dont-have-a-choice/)). The same post notes some improvements.
- Developer responses in the same Discourse thread:
  - Victoria Niedzielska: the problems are known, but no company invests heavily.
  - Adrian Vovk: wayland-protocols is the wrong venue. He proposes formalizing KeyboardMonitor and PointerLocator as a permissioned portal, which needs funding and people.
  - Matthias Clasen's phrase "Accessibility-focused people tend to come with maximalist lists of demands" drew criticism, and Emmanuele Bassi and tauin defended the context ([Discourse](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)).
- Also Dabrowski: accessibility "can't be properly implemented" ([plasma-devel](https://mail.kde.org/pipermail/plasma-devel/2026-February/123879.html)). That is too strong for GNOME and KDE screen reading as of 2026.

**Newton**
- Push-based tree updates, synchronized with frames over a draft Wayland protocol, with the compositor brokering access. Sandbox-friendly ([GNOME a11y blog, 2024-06-18](https://blogs.gnome.org/a11y/2024/06/18/update-on-newton-the-wayland-native-accessibility-project/)).
- At that date it was a prototype, without synthesized mouse events on Wayland, without text attributes or tables, and with GNOME Shell unsupported.
- GTK's AccessKit backend exists in 4.18, but Linux still defaulted to AT-SPI ([GTK blog, May 2025](https://blogs.gnome.org/gtk/2025/05/)).
- The [GNOME a11y blog](https://blogs.gnome.org/a11y/) has no newer post than June 2024. No wayland-protocols MR with "accessib" in the title exists.

### Inferences
- Fixes here are the most Linux- and D-Bus-bound in the register: AT-SPI, KeyboardMonitor, PointerLocator, dbus_annotation, GPaste and portals. A new display system cannot reuse any of them unchanged.
- Newton's push model is the right reference. Requirements a new design should take:
  - tree updates from clients, frame-synchronized
  - compositor as broker
  - conditional synchronous key handling with a timeout
  - a named AT capability granted by user consent, not a bus-name check
  - coverage of the lock screen and login greeter
  - coverage of the shell's own UI
- Synchronous AT key decisions add latency to every key. That trade-off must be designed, including a failure mode when the AT hangs.
- Accessibility should sit in the base spec. The current history shows that optional extensions plus volunteers yields screen-reader support ten or more years late.

### Gaps
- No 2026 Newton status found, including any statement that it is paused. Treat "stalled" as an inference from silence.
- Quality of Orca on KDE vs GNOME in 2026 has no independent evaluation. No data on braille or switch-access under Wayland specifically.
- The r/linux thread "Wayland: an accessibility nightmare" could not be fetched.

## Clipboard and drag-and-drop

### Takeaway
"Clipboard vanishes when the app closes" is mostly stale on GNOME. The live complaint is that GNOME still exposes no clipboard-manager protocol, which also hurts Wine and Orca. Drag-and-drop issues are mostly implementation bugs, plus a tab-drag protocol that few compositors have.

### Cited Findings
- Origin: selection data is held by the source client. Reports from 2016-2019 include [GNOME 759626](https://bugzilla.gnome.org/show_bug.cgi?id=759626), [Ubuntu 1725888](https://bugs.launchpad.net/ubuntu/+source/gnome-shell/+bug/1725888/+index) and [Red Hat 1758865](https://bugzilla.redhat.com/show_bug.cgi?id=1758865).
- Current Mutter: it "preserves META_SELECTION_CLIPBOARD content when the owning client goes away, but does not preserve META_SELECTION_PRIMARY" ([#4718](https://gitlab.gnome.org/GNOME/mutter/-/issues/4718), open, on Mutter 49.5). Related items: [#3468](https://gitlab.gnome.org/GNOME/mutter/-/issues/3468) (manager fetches eagerly) and [#952](https://gitlab.gnome.org/GNOME/mutter/-/issues/952).
- [ext-data-control-v1](https://wayland.app/protocols/ext-data-control-v1) (staging, [!336](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/336), 2024) is listed for KWin, Sway, Hyprland, niri, COSMIC, Labwc, Mir, phoc, river, Treeland and Jay. **Not** Mutter 51 or Weston. No matching Mutter file was found.
- Requests on Mutter are closed: [#3941](https://gitlab.gnome.org/GNOME/mutter/-/issues/3941), [#4333](https://gitlab.gnome.org/GNOME/mutter/-/issues/4333) (used by Wine), [#1602](https://gitlab.gnome.org/GNOME/mutter/-/issues/1602), [#524](https://gitlab.gnome.org/GNOME/mutter/-/issues/524). A community reply says interception is "intentionally not permitted (since the clipboard often contains sensitive data)" ([Discourse](https://discourse.gnome.org/t/how-to-intercept-clipboard-operations-on-linux-wayland-mutter-gnome/19315)).
- Workarounds: a Shell extension for ingest ([Strata commit](https://git.edu4rdshl.dev/edu4rdshl/Strata/commit/8a7091755bce03435c79009882fea2e9f8815a38)), and GPaste for Orca ([README](https://gitlab.gnome.org/GNOME/orca/-/raw/main/README.md)). For minimal compositors, `wl-clip-persist` is reported as usable but buggy ([EndeavourOS forum](https://forum.endeavouros.com/t/problems-with-clipboard-on-wayland/52664)).
- Wine: focus limits made clipboard support awkward ("only the focused application can use the clipboard"). [MR 7336](https://list.winehq.org/archives/list/wine-gitlab@list.winehq.org/thread/AEKKTMKZEXOCZIKTOHOMJKWKDOTIXLBR) used wlr-data-control as simpler and more robust, which excludes Mutter.
- Portals: GNOME and KDE list a Clipboard interface ([KDE manifest](https://invent.kde.org/plasma/xdg-desktop-portal-kde/-/raw/master/data/kde.portal)), which I understand to apply to remote-desktop sessions (unverified). Plasma 6.8 notes bidirectional RDP clipboard sync ([linuxiac](https://linuxiac.com/kde-plasma-6-8-released-drops-x11-sessions-after-30-years-of-kde/)).
- Primary selection: [widely supported](https://wayland.app/protocols/primary-selection-unstable-v1) except Weston and a few small compositors. DeVault noted this in 2019 ([post](https://drewdevault.com/blog/Wayland-misconceptions-debunked/)). Mutter #4718 is the live defect.
- DnD:
  - [xdg-toplevel-drag-v1](https://wayland.app/protocols/xdg-toplevel-drag-v1) (tab tear-off) is listed only for KWin, Mutter and Jay.
  - Firefox has an open file-drop bug ([1839974](https://bugzilla.mozilla.org/show_bug.cgi?id=1839974)).
  - The old Xwayland drop bug was fixed by Plasma 5.17 ([KDE 374980](https://bugs.kde.org/show_bug.cgi?id=374980)), so that complaint is outdated.
  - The gist also lists archive-manager drag-and-drop ([gist](https://gist.github.com/probonopd/9feb7c20257af5dd915e3a9f2d1f2277)).

### Inferences
- Clipboard needs a system-owned store with explicit policy: persistence, sensitivity flags, and a clipboard-history capability granted to a named client. This resolves the GNOME-vs-everyone dispute. Security objections are about who may watch, not whether anyone may.
- Eager copy has costs (see #3468), so lazy formats with a system-held fallback need a size policy.

### Gaps
- Maintainers' stated reasons for closing Mutter #3941, #4333 and #1602 could not be read. The "security" rationale is from a community reply only. KDE's exact behaviour without Klipper was not verified.

## Application developers' portability burden and the "breaks everything" debate

### Takeaway
The gist remains active and mixes valid items with stale ones. The strongest evidence comes from toolkit and engine developers, whose documentation now reads as a per-compositor feature matrix. Godot built a protocol proxy to embed a game window. Wine still lacks a global coordinate model, and Proton's Wayland path was still described as opt-in in 2026.

### Cited Findings

**The gist and rebuttals**
- "[Think twice about Wayland. It breaks everything!](https://gist.github.com/probonopd/9feb7c20257af5dd915e3a9f2d1f2277)" by probonopd, last active 2026-11-04. It states that Wayland is an "**incompatible alternative**" and not "the future".
- Rebuttals: [DeVault, 2019](https://drewdevault.com/blog/Wayland-misconceptions-debunked/) calls the absence of hotkey daemons "a feature, not a bug" (the page itself warns it may be outdated). Gist comments dispute governance and performance points. KDE's Nate Graham argues X11 is a bad platform ([Phoronix snippet](https://mail.phoronix.com/news/Graham-X11-Bad-Platform)). One Hackaday commenter estimated that 90% of complaints restate window positioning (search snippet) ([Hackaday](https://hackaday.com/2025/11/11/waylands-never-ending-opposition-to-multi-window-positioning/)).
- Gist audit:
  - Live: positioning, stacking, xdotool-class automation, global menus ([!493](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/493)), window-manager control.
  - Outdated or partly outdated, with staging protocols now in the [repo](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/tree/main/staging): icons (compositor-dependent), DRM leasing, tearing, color management, urgency-like bell (`xdg-system-bell`).
  - Philosophical, not bugs: "incompatible with X11", and removal of `--replace`-style WM swaps.

**Per-project evidence**

| Project | What developers report | Status |
|---|---|---|
| Electron/Chromium | Position, focus, global shortcuts, capture and frameless CSD all differ; Wayland by default in Electron 38.2+ ([Electron](https://electronjs.org/blog/tech-talk-wayland)) | Native default now; [niri docs](https://niri-wm.github.io/niri/Application-Issues.html) cite 39 as a cutoff, a version conflict |
| SDL | Long limitations list: decorations, position, cursor, minimize, icon ([README](https://raw.githubusercontent.com/libsdl-org/SDL/main/docs/README-wayland.md)) | README now says favored by default; default was historically gated on `wp_fifo` ([discourse](https://discourse.libsdl.org/t/is-wayland-really-default/61737)), and current code was not checked |
| Wine/Proton | Top-left workaround ([MR7919](https://list.winehq.org/archives/list/wine-gitlab@list.winehq.org/thread/2NTLBECHB2PZSAK7NLIDYYCGNUZN5LWD)); wants ext-zones-style sync; positioning bugs ([bug threads](https://list.winehq.org/archives/list/wine-bugs@list.winehq.org/thread/4P4NJ5XWHR2BK4DJ6V7Y2VEOGRCL3RRA)) | Active: [layered windows](https://www.gamingonlinux.com/2026/06/wine-11-11-brings-more-wayland-improvements/) in 11.11, [fractional scaling](https://www.phoronix.com/news/Wine-11.12-Released) in 11.12. Proton Wayland described as opt-in and "experimental" in [Jan 2026](https://discuss.cachyos.org/t/how-to-activate-proton-enable-wayland-1-permanently/20250/13), breaking the Steam overlay |
| Godot | Game embedding needed "a new protocol proxy, which multiplexes Wayland clients into a single connection" with "state tracking and emulation" ([commit mirror of #107435](https://remotebranch.eu/Stowage/godot/commit/0ebb11041b114d50908def8f468a66c2293d3c60)) | Merged about Nov 2025; floating game window sizing still not fully fixed ([PR #119479 mirror](https://dr.molodetz.nl/_proxy/https/github.com/godotengine/godot/pull/119479)) |
| Blender | GNOME 49 child-window bug fixed on Blender's side in 5.1 ([#151263](https://projects.blender.org/blender/blender/issues/151263)); touch input bug open; core team says "X11 in general is end-of-life" ([2026-10-22 meeting](https://devtalk.blender.org/t/2026-10-22-core-module-meeting/46100)) | Committed to Wayland; a Debian build reportedly X11-only ([report](https://github.com/yantrikos/yantrik-os/issues/96)) |
| Krita | Krita 6 gives full color management and HDR on Wayland, needing KWin 6.4.4+ ([notes](https://krita.org/cs/release-notes/krita-5-3-release-notes)); tablet reports vary ([Arch forum](https://bbs.archlinux.org/viewtopic.php?id=313206), [Framework note](https://knowledgebase.frame.work/krita-wayland-HJAxmNhDMx)) | Positive shift; "early access"; KDE tablet touch-strip modes in progress ([KDE list](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues)) |
| GIMP | Screen-wide color picking needed a portal ([2021 commit](https://lists.gnome.org/archives/commits-list/2021-December/msg04740.html)) | Resolved via portal; no GIMP 3 findings |
| Firefox | Session management done ([2044701](https://bugzilla.mozilla.org/show_bug.cgi?id=2044701)); DnD bugs remain | Active |
| JetBrains, VSCode | Separate `WLToolkit`; VSCode hotkeys depend on an X keymap query ([niri docs](https://niri-wm.github.io/niri/Application-Issues.html)) | Partial |

**Xwayland limits**
- Not scaled on Sway, so blurry ([Stapelberg](https://michael.stapelberg.ch/posts/2026-01-04-wayland-sway-in-2026/)).
- Legacy hotkeys and emulation require opt-ins ([kwin.kcfg](https://invent.kde.org/plasma/kwin/-/blob/master/src/kwin.kcfg)).
- A tablet regression was reported under Xwayland 24.1.10 ([Framework note](https://knowledgebase.frame.work/krita-wayland-HJAxmNhDMx)).
- Plasma 6.8 (2026-10-14) has no X11 session, so Xwayland is now the only route on Plasma ([KDE](https://community.kde.org/Plasma/Wayland_Known_Significant_Issues)). Plasma 6.6 LTS is supported to early 2029 as the fallback.
- A 2026 Discourse user says GNOME dropped X11 support and that this forced them to KDE ([Discourse](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)).

**Governance**
- A single NACK blocks `xdg` and `wp` namespaces, and `ext` needs 2 ACKs. Membership is for "general-purpose projects... rather than special-purpose applications" ([GOVERNANCE.md](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/GOVERNANCE.md)), so Blender and Wine-type projects are not voting members by default.
- Timelines: session management took about six years; zones and its predecessors took more than two years and hundreds of comments. The `experimental/` tier now holds zones, hotkey, IME and others without compositor commitment.
- The fragmentation complaint is stated by nocoffei ([Discourse](https://discourse.gnome.org/t/my-accessibility-stack-and-the-future-on-wayland/35230)), Dabrowski ([plasma-devel](https://mail.kde.org/pipermail/plasma-devel/2026-February/123879.html)) and Electron ([blog](https://electronjs.org/blog/tech-talk-wayland)).

**Linux-only drift, for porting concerns**
- Open MR [!501 ext_foreign_toplevel_pidfd](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/501).
- Session-tracking guidance uses `$XDG_CURRENT_DESKTOP` ([session XML](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/xdg-session-management/xdg-session-management-v1.xml)).
- BSD portability is a gist complaint ([gist](https://gist.github.com/probonopd/9feb7c20257af5dd915e3a9f2d1f2277)).

### Inferences
- The largest cost to developers is variance, not any one missing feature. A smaller mandatory baseline with conformance testing would likely remove more pain than any single protocol. Capability discovery should distinguish "absent" from "denied".
- Apps need a seat at the table. Requiring toolkit or engine developers (SDL, Wine, Electron) as reviewers for windowing features would have caught many of these earlier.
- Godot's proxy shows the absence of a cross-client embedding primitive. Consider first-class subsurface delegation between trusted processes.
- A compatibility layer should be treated as permanent, with a defined scope ([a Wayland breakage analysis](https://www.draketo.de/software/wayland-breakage.pdf) argues this too).

### Gaps
- Direct quotes from Blender, Krita and GIMP developers on missing protocols are thin. Blender's old Wayland issue is closed and mostly covers OpenGL. Krita multi-window behaviour was not found.
- Proton 11 Wayland default: Wikipedia's claim could not be reconciled with the `PROTON_ENABLE_WAYLAND` reports. Wine's own default was not confirmed beyond a [9.22 summary](https://www.winehq.org/news/).
- Frog-protocols and governance disputes: no reliable source found in this session.
- 2026 Hacker News and Reddit threads were largely not retrievable; Hackaday, Discourse and mailing-list material stands in for user sentiment.
- The claim that Plasma 6.8 improved "opt-in backwards compatibility for X11 global shortcuts and input emulation" came from a single search snippet. Only the existence of these KWin settings was verified, not any 6.8-specific change.

## What should a new display system design for, based on the valid complaints?

### Takeaway
Design for brokered capabilities with explicit grant, denial and failure semantics, plus a mandatory baseline. Do not rely on D-Bus-shaped sidecars or optional extensions for accessibility, IME, placement, or automation.

### Cited Findings
- Dependency map of today's fixes on Linux-specific or D-Bus infrastructure:
  - **Portals (D-Bus):** GlobalShortcuts, RemoteDesktop, InputCapture ([GNOME list](https://gitlab.gnome.org/GNOME/xdg-desktop-portal-gnome/-/blob/main/data/meson.build)). Electron names portal version as a variance source ([Electron](https://electronjs.org/blog/tech-talk-wayland)).
  - **D-Bus direct:** AT-SPI, `org.freedesktop.a11y.*`, the IBus route ([Fcitx wiki](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland)), and dbus_annotation ([!493](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/493)).
  - **Pure Wayland, portable in principle:** xdg-session-management, xx-zones, xdg-activation, pointer-warp, pointer-constraints, ext-data-control, text-input, xx-hotkey (explicitly "No dependency on a running portal and D-Bus session", [!525](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/merge_requests/525)).

### Inferences
Priority order, derived from verdicts and severity. These are recommendations, not sourced facts.

1. **Accessibility in the core:** a push tree, an AT capability with user consent, conditional key handling, and coverage of lock screen, greeter and shell.
2. **Text input in the core:** a three-party IME contract with a popup role, and shared filtering with AT.
3. **Placement:** a client-local coordinate frame with hints that return success or failure, sibling-relative layout, stacking within an app, and PiP or keep-above as a compositor-governed request.
4. **Persistent state:** opaque session restore, including crash-safe save (Mutter #5181 shows the trap).
5. **Input automation:** one injection capability and one capture capability, scoped and persistent by consent.
6. **Hotkeys:** app-proposed triggers with accept, deny and revoke, user override, press and release, activation serials.
7. **Frame guarantees:** compositor-owned move, resize, close and hang behaviour whatever the client draws, with defined ping policy.
8. **Clipboard:** a system-held store, sensitivity flags, and a history capability.
9. **Keyboard layouts:** a sanctioned control API and per-window policy.
10. **Governance:** a conformance baseline, app-developer voting, and a time limit on stalled proposals.

Things not to copy: well-known-name trust (Orca), consent models where the app cannot learn the outcome, silent ignoring of hints, and global screen coordinates exposed to all clients.

### Gaps
- These priorities have not been validated against usage data. Accessibility is ranked first on severity to affected users rather than user counts.
