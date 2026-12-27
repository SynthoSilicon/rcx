# rcx

[![CI](https://github.com/SynthoSilicon/rcx/actions/workflows/ci.yml/badge.svg)](https://github.com/SynthoSilicon/rcx/actions/workflows/ci.yml)

RC estimates for [Layout Engine](https://github.com/SynthoSilicon/layout_engine),
from where a design's cells are placed, before it is routed. For every signal
net it makes a short wire tree over the net's pins, puts each branch on a pair
of routing layers, and works out resistances and capacitances from the LEF's
layer and via values, or from a model of the process. If a global router has put
its routes in the layout, it uses those in place of the trees. The results are
Layout Engine's `net_parasitics` objects, which a timer such as `sta` reads as it
reads SPEF.

```tcl
read_lef -library cells tech_and_cells.lef
read_verilog -netlist -library top top.v
read_def -library top placed.def
link                    ;# matches the placed cells to the netlist
current_layout [get_layouts -of design:top]

rcx_estimate            ;# every net, at RC corner rcx
update_placement placement:u42 -location {120.4 33.6}
rcx_update              ;# only the nets on u42
```

[docs/ESTIMATES.md](docs/ESTIMATES.md) says how an estimate is made, what it
needs from the LEF, and what it leaves out.
[docs/MODEL_FILES.md](docs/MODEL_FILES.md) says how to give a process's R, C and
corners in a Tcl file, when the LEF has none or they are far off.
[docs/TEST_LAYOUTS.md](docs/TEST_LAYOUTS.md) says how to get those values from an
extractor that you trust.
[docs/ROUTE_FACTORS.md](docs/ROUTE_FACTORS.md) says how to correct estimates for
what your router does, from designs that are finished, and how far off they are.

## Commands

| Command | Does |
|---|---|
| `rcx_estimate` | Estimates every net of the current layout |
| `rcx_update` | Brings the estimates up to date after edits, doing only the nets that changed |
| `rcx_report_layers` | Prints the R and C of each layer, and the branches that go on it |
| `rcx_model` | Makes a model of a process's R and C, with `rcx_units`, `rcx_layer`, `rcx_via`, `rcx_route_factors` and `rcx_corner` in its block |
| `rcx_write_model` | Writes a model as a Tcl file |
| `rcx_write_test_layout` | Writes a layout of wires and vias to extract, to make a model from |
| `rcx_read_test_layout` | Makes a model from that layout's SPEF, and says how far it is from the wires that check it |
| `rcx_write_routed_nets` | Writes what an extractor found for each net of a finished design, beside its estimate |
| `rcx_fit_route_factors` | Fits a model's route factors to such designs, and reports the errors with nothing else about them |

`help <command>` in `le_shell` lists their options.

## Building and testing

With [`le`](https://github.com/SynthoSilicon/layout_engine/tree/main/tools/le)
installed, from this directory:

```
le doctor          # what this machine lacks
le install         # builds Layout Engine with the extension into .le/
le test rcx        # builds what changed and runs the extension's tests
le shell           # le_shell with rcx loaded
```

The extension is the repository's root (so other projects can pin it by
GitHub revision); `AGENTS.md` has the conventions for working on it.

CI reports line and branch coverage nightly, on the run's summary page and as
its `coverage` artifact, with no minimum. To run it on a branch:
`gh workflow run ci.yml --ref <branch> -f coverage=true`.

## Using it in another project

```
le add rcx --github SynthoSilicon/rcx --rev <commit> --allow-unsigned
```

## License

Apache-2.0: see [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).
