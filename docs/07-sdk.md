# 07. The SDK

Status: draft 0, 2026-11-05. Examples are design sketches. They haven't been compiled.

One coherent set of APIs for writing applications (O-8). The test of it is whether simple things are simple. Vulkan's triangle takes around a thousand lines because the API exposes every decision a driver could make. That's a defensible choice for an engine, and a poor default for everyone else.

## The evidence

The NeoDarwin study read 44 open-source projects and 13 cross-platform layers. Its findings, in `AbyssBSD-api-learnings/LEARNINGS.md`, carry straight over:

- Wrapper libraries exist mostly to hide three platform accidents: **the main thread, modal loops and the swapchain**. Valance has none of the three.
- A prototype toolkit got window, frame, input and sound in **12 calls**, against 11 for SDL3 and 40 for native macOS.
- A text editor with IME took **44 lines** of application code, against about 365 with SDL3 or native.
- 25 of 37 projects already reach Vulkan, directly or through a layer.

Those are that study's measurements, on macOS, and not of anything built here. They are what the budgets below aim at.

## Budgets

These are acceptance criteria, in the spirit of CDS §20, and a failed budget is a defect in the API.

| Program | Budget, application lines | Reference |
|---|---|---|
| Window with a software-drawn frame | 15 | |
| Triangle on the GPU, shader excluded | 25 | Vulkan: about 1,000 |
| Window, frames, input, sound | 12 calls | Study |
| Text editor with IME and accessibility | 50 | Study: 44 |
| Fetch a URL over TLS | 5 | |
| Atomic save of two files | 5 | Unix has no answer |
| Live query of a user's documents | 10 | |

- **U.1** Each budget MUST be met by a program in the repository, built in CI, and counted (AC-21).

## Three audiences, one core

| Audience | Wants | Gets |
|---|---|---|
| Learners, tool authors | A window and pixels now | `vl::app`, `draw`, `ui` |
| Application developers | A complete toolkit | `ui`, `text`, `store`, `net` |
| Engine developers | Exact timing, no hidden work | `gpu`, frame feedback, thread intents, raw Vulkan |

From todhchai's SDK: every convenience layer is a thin wrapper over the same event queue, never a separate path.

## Modules

```text
 vl::ui        toolkit: layout, widgets, accessibility, theming, dialogs
 vl::draw      2D: paths, text, images; CPU and GPU backends
 vl::gpu       3D and compute: small and explicit
 vl::text      shaping, line breaking, fonts, editing, IME
 vl::window    surfaces, frames, configure, input
 vl::audio     streams and voices
 vl::media     images, codecs
 vl::app       one-call setup for all of the above
 ─────────────────────────────────────────────────────
 vcore         loop, memory, text, time, threads, spawn
               store, net clients                      (03)
```

- **U.2** The SDK MUST isolate shared-memory and GPU-boundary code to named modules. No module starts a hidden thread (CDS 6.2), holds process-wide state, or takes over the loop.
- **U.3** Conventions are the same across every module:
  - the application owns the loop, and all events arrive through one wait (C.12);
  - no main thread, and no modal call. Dialogs, menus and file pickers are asynchronous objects (study P2);
  - errors are values. Asynchronous failures are events;
  - handles carry generations. A stale handle gives a typed error;
  - logical and physical size arrive together in one ordered event (CDS 9.4);
  - budgets are numbers: frame queue depth, audio latency, GPU memory.
- **U.4** Everything an application can do needs a capability it holds or asks for. The SDK's request calls go through the powerbox (CDS 5.4), so "open a file" is `pick_file()`, which returns a capability. An application has no ambient file access to fall back on.

## Hello, window

```rust
use vl::{app, draw};

fn main() -> vl::Result {
    let mut app = app::window("Hello", (640, 480))?;
    app.run(|frame| {
        frame.clear(draw::WHITE);
        frame.text("Hello", (20, 40));
    })
}
```

`app::window` is a convenience. It expands to the session, surface, loop and frame clock that a larger program would hold for itself, and it can be unpacked one layer at a time, with nothing hidden from view.

## Windows and frames

- **U.5** `vl::window` is a thin client of CDS. Its frame event carries the FrameHint (CDS 7.9) and the last `Presented` feedback (CDS 7.11). Applications don't see swapchains: a surface has a Frame Pool, and `next_frame()` returns something to draw into.
- **U.6** No present without a change, and one present per frame, with damage. Hidden windows get a throttled clock, never a withheld one (CDS 7.10).
- **U.7** Recovery is invisible (CDS 16.6). A Scene Core restart doesn't reach application code, except as delay.

## 2D

Most applications never need a 3D API. `vl::draw` covers paths, gradients, images, clips and text, as a retained display list per frame, and it renders on the CPU or the GPU behind one interface.

- **U.8** `vl::draw` MUST work with no GPU. CPU rendering into a software pool (CDS 8.19) is the path for bring-up, and for recovery when a GPU is lost (CDS 16.16). `tiny-skia` is measured at 7 crates, depth 2, and `zeno` at 0. A first-party GPU path is written on `vl::gpu`, since `vello` is measured at 86 crates on a Linux target, most of them through `wgpu`.

## GPU

### The design

`vl::gpu` follows the direction of [Sebastian Aaltonen's "No Graphics API"](https://tlttp.pages.dev/no_graphics_API-Sebastian_Aaltonen) (read through a mirror; a secondary summary is [here](https://fooqux.com/article/1327)), and todhchai's Loinnir: 64-bit GPU pointers, bindless resources and a small set of concepts, on Vulkan 1.4 features. [Kevin Gibson's write-up](https://hn.jakechampion.name/reader/https://www.kevin-gibson.com/blog/writing-a-bindless-gpu-abstraction-layer/) shows the idea built on Vulkan 1.3 and Metal 4. Those are design references, and the code is ours.

```rust
let gpu   = vl::gpu::open(&window)?;              // device, queue, surface
let verts = gpu.upload(&[[-0.5,-0.5f32],[0.5,-0.5],[0.0,0.5]])?;
let pipe  = gpu.pipeline(shader!("triangle.slang"), Target::Surface)?;

window.run(|frame| {
    let mut pass = frame.render(Clear(BLACK));
    pass.draw(&pipe, verts.addr(), 3);            // one root pointer per draw
    frame.submit(pass)
})
```

| Vulkan concept | `vl::gpu` |
|---|---|
| Instance, physical device, queue families, device | `open()` |
| Swapchain, images, views, acquire, present | `frame` |
| Memory types, allocation, binding | `upload`, `alloc(kind, bytes)`; a pointer and a GPU address |
| Descriptor sets, layouts, pools | Bindless: a resource is an index or a pointer |
| Pipeline layout | One root pointer |
| Render pass objects, framebuffers | A `pass` scope with its attachments |
| Barriers, layouts | Tracked per pass from declared use, plus an explicit form for engines |
| Fences, binary semaphores | One timeline counter |

- **U.9** `vl::gpu` is a library of a few thousand lines on Vulkan, in the application's domain, with one backend. Portability across GPU APIs isn't a goal. WebGPU's portability buys nothing inside one OS (todhchai's argument, adopted).
- **U.10** Raw Vulkan stays available for engines and ports (CDS 1.2), through CDS's WSI (CDS 8.12). It is a first-party, Vulkan-compliant implementation, so graphics code written to Vulkan isn't rewritten (V-35). Vulkan is used because it is the open standard. Bringing a C++ code base to C is its owner's work, not Valance's ([00](00-charter.md), non-goals). WebGPU through `wgpu` or Dawn isn't offered: both are Rust or C++ and expected a guest port, which O-5 as revised rules out.
- **U.11** **Passes stay explicit, because the reference GPUs are tilers.** Immortalis-G720 and Adreno 690 are tile-based (from memory), where a render pass's load and store behaviour decides how much bandwidth a frame costs. "No Graphics API" designs come largely from desktop immediate-mode GPUs. `vl::gpu` MUST keep attachments, load and store actions in the `pass` scope, and MUST NOT adopt any simplification that hides them. This is the main place where we differ from the reference design.
- **U.12** The hardware floor needs checking before this is frozen (V-10). Loinnir assumes buffer device address, descriptor heaps, dynamic rendering and shader objects, "roughly RDNA2, Xe and Turing or newer". Whether the G720 can provide these through a first-party driver (V-31) isn't established. If it doesn't, the API's shape survives with a descriptor table underneath, and the cost lands in the library, not the user.

**Shaders** compile at build time to SPIR-V. A pointer-heavy style wants a language with real pointers, which rules out WGSL's model. Slang is the current recommendation (V-11). The compiler is a host tool that doesn't ship. A pipeline cache service warms pipelines at install (from todhchai, F-103).

## Text

Text is the most underestimated part of a desktop. Valance needs shaping, bidirectional layout, line breaking, font fallback, editing and IME, and it needs them everywhere.

| Function | Candidate | Measured | Verdict |
|---|---|---|---|
| Font parsing | `ttf-parser` | 0 | Passes |
| Shaping | `rustybuzz` | 11, depth 2 | Passes |
| Rasterising | `ab_glyph` or `fontdue` | 3 | Passes |
| Full font stack | `skrifa` | 16, depth 5 | Over budget. Remeasure if hinting or colour fonts force it |
| | `swash` | 10, depth 5 | Over on depth |
| Layout | `cosmic-text` | 29 | Over budget: first-party layout on the above, using it as a reference |
| Segmentation | `unicode-segmentation` | 0 | Passes |
| Bidi | `unicode-bidi` | 0 | Passes |
| Line and word breaks, full i18n | `icu_segmenter` | 24, depth 7 | Over budget. Fix with a smaller table-driven crate |

- **U.13** `vl::text` provides shaping, layout, an editable buffer with IME (CDS §12) and accessibility, as one component, so every text field behaves the same. It also provides a **monospaced text grid**, for programs that want cells: drawn through API calls, never escape codes (R.6).

## Toolkit

- **U.14** `vl::ui` is the first-party toolkit. Nothing surveyed meets policy: `iced` resolves to 236 crates, `slint` to 345, and `egui` to 53, all on a Linux target. It's retained, with immediate-style declaration on top, and its design is the largest piece of original work in the SDK.
- **U.15** Accessibility isn't optional: every widget publishes its node in the content update (CDS 13.1). `accesskit` is measured at 1 dependency, and its schema is a reasonable starting vocabulary for CDS's accessibility deltas.
- **U.16** Widgets hold no colour, font or chosen size. Style comes from the theme (study P7). Two memories: a per-frame arena, and a retained node table (P6). Dialogs, menus, drag and pickers are asynchronous objects.

## Other modules

- **Audio.** A stream with a pull callback or push, and voices over a mixer, on one contract record stating latency and period ([09](09-system-services.md), G.20). The audio stack owns real-time scheduling, so an application doesn't.
- **Store.** `vcore::store`: transactions, attributes, queries, `pick_file`.
- **Net.** `vcore::net`: Connections to names.
- **Media.** `png`, 9 crates. `zune-jpeg`, 1. Video through the VPU, when it exists. Software codecs are candidates for trimmed C (X.8).
- **Gamepads.** Normalised in the input service, one SDL-like shape. The study found SDL's HIDAPI backend at 49.9k lines, larger than any of its video backends.

## Languages and ABI

- **U.17** A stable C23 ABI MUST exist for the SDK, as for the protocol (CDS 6.23): versioned, size-asserted records, handles and not pointers across the boundary, capability queries from version 1 (study P13). C23 is both the primary language and the ABI boundary, and it is the only dynamic interface native programs use (C.21).
- **U.18** The first version is permanent. Records are versioned, and evolution is additive.

## Developer tools

- **U.19** The SDK ships a project tool that builds, signs and runs an application with its declared capabilities, and an offline manual. Documentation is an SDK deliverable, on the same schedule as the API, because a small platform lives or dies by it (from the CDS research: ecosystem starvation kills good designs).
- **U.20** An application package declares what it may ask for, in a manifest (G.11). A missing declaration fails predictably and early.

## Ports and compatibility

| Developer wants | Path |
|---|---|
| SDL3 | A backend on `vl::window`. High value, since it brings many games and tools |
| `winit` | Backend (CDS 17.6) |
| Raw Vulkan | Yes (U.10) |
| OpenGL | Not offered. Zink was the route, and it went with Mesa (V-31) |
| Wayland clients | The bridge (CDS §17) |
| Web content | Unsolved (V-12) |

## Open

- V-10 GPU floor. V-11 shader language. V-12 web engine.
- Does `vl::ui` stay retained, or take an immediate-mode front end? Prototype both against the 50-line editor.
- First-party GPU 2D renderer: compute-based or a triangle rasteriser. Tilers probably favour triangles.
- What's the right scope for `vl::media` given codec patents and hardware blocks?
