# machc

Machine descriptions in, checked C23 manifests and reports out. No dependencies.

    python3 tools/import_maps.py     # block maps, from each chip's source
    python3 tools/machc/test.py      # machc's own controls

`make machc` builds `build/machc`, and a failed check fails the build. It writes one report per chip (`<chip>-report.md`) and a C23 kernel manifest (`<chip>_manifest.c`) for each chip that's `coverage complete`.

| Path | Is |
|---|---|
| `machine/classes.mach` | designs on more than one chip |
| `machine/<chip>.mach` | supplies, instances, classes, grants, with sources |
| `machine/maps/<chip>.map` | every block on the chip, imported and never typed |
| `machine/bad/` | descriptions it must reject, each with a control |

`coverage complete` in a `.mach` says every block is claimed or `unclaimed` with a
reason, and every window has a `source`. `machc` holds the chip to that.

`docs/06-machine-description.md` says what it checks, and what it doesn't.
