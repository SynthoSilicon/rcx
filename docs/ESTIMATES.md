# How rcx estimates a net's RC

`rcx_estimate` writes one `net_parasitics` object for each signal net of the
current layout, or the only one, at one RC corner. `rcx_update` brings them up
to date after an edit. Neither needs routing or SPEF, only the LEF, the
netlist and a placement, and a [model](MODEL_FILES.md) of the process if the
LEF's R and C won't do. After `read_def`, run `link`, which matches the placed
cells to the netlist.

## A net

1. **Its pins.** A cell's pin is at the middle of its LEF shapes on the
   highest routing layer they use, turned and moved with the cell. A pin with
   no shapes is at the middle of its cell. A top port is at its shapes in the
   layout; one with no place is put on the net's first pin.
2. **A wire tree.** The shortest tree of straight connections between the
   pins, then shortened by adding branch points where two connections run side
   by side. It's about 10% shorter than the first tree, near the shortest
   possible.
3. **Layers.** Wires go on pairs of layers, one horizontal and one vertical.
   Each branch of the tree goes on a pair by its own length: below 15 um on
   the lowest pair, from there to 120 um on the next, and longer ones on the
   third. Its horizontal part goes on one layer of the pair and its vertical
   part on the other.
4. **Resistance and capacitance**, per layer, from the model that `-model`
   names, or else from the LEF at the layer's default width:
   - ohms per micron: `RESISTANCE RPERSQ` / `WIDTH`
   - farads per micron: `CAPMULTIPLIER` x (`CAPACITANCE CPERSQDIST` x `WIDTH`
     + 2 x `EDGECAPACITANCE`)
   - a via: the cut layer's `RESISTANCE`, or that of a default `VIA` through
     it. There's one wherever a branch turns or changes layer, and a stack of
     them from each pin up to its wires.

   Wires longer than 50 um are split, so that delay along them is right.

The LEF's capacitance is all to ground. A model gives a wire's capacitance to
ground and its coupling to other signals' wires apart, and they stay apart in
the network: the coupling is in its coupling capacitances (`cc_farads`), without
the nets it is to (`cc_other`), since nothing is routed yet. A timer can then
scale it, as `sta` does with its `coupling_cap_factor`. The corner's
`resistance_scale`, `capacitance_scale` and `coupling_scale` are left for the
reader to apply, as with SPEF.

`rcx_report_layers` prints them, here from an LEF:

```
Layer        Direction    Width um       Ohm/um  Ground fF/um  Coupling fF/um    Via ohm     Via fF  Branches
Metal1       horizontal       0.16       0.8438       0.06878               0         20          0  none
Metal2       vertical          0.2        0.515       0.09302               0         20          0  0 to 15 um
Metal3       horizontal        0.2        0.515         0.092               0         20          0  0 to 15 um
Metal4       vertical          0.2        0.515       0.09179               0         20          0  from 15 um
Metal5       horizontal        0.2        0.515       0.08883               0          4          0  from 15 um
TopMetal1    vertical         1.64       0.0128        0.1108               0        2.2          0  none
TopMetal2    horizontal          2      0.00725       0.09006               0          -          -  none
```

Look through it first: one wrong value in the LEF, such as a layer with a tenth
of its neighbours' capacitance, is wrong for every branch on that layer.

## Options

| Option | Default |
|---|---|
| `-rc_corner` | the only RC corner, or a new one called `rcx` |
| `-model` | none: R and C come from the LEF |
| `-model_corner` | the model's corner with the RC corner's name, or its only one |
| `-min_layer` | the second routing layer |
| `-max_layer` | the third from the top, as the top two are taken to be for power; the top one when there are four or fewer |
| `-pair_lengths` | `{15 120}`: the branch lengths, in microns, that move a branch to the next pair up. A process with more pairs can have more |
| `-max_segment` | 50 um; at least 1 |
| `-replace` | off: nets that already have RC from something else, such as SPEF, keep it |

If a layer it needs lacks a value, `rcx_estimate` says which. Set it with
`update_layer`, for example `update_layer layer:M4 -resistance 0.38`, or use a
model.

## How close it is

Many LEFs have no RC, and the capacitance in others is far below what an
extractor finds, as it leaves out the wires around a net. Compare a few nets
with SPEF before relying on the numbers. Correct a constant difference with the
corner's scales, or give each layer its own values with a model:

```tcl
update_rc_corner rc_corner:rcx -capacitance_scale 1.8   ;# with a model, -coupling_scale too
```

Eight open designs, placed and routed with OpenROAD and timed with `sta`: how
far each setup end point's slack is from its slack with the SPEF extracted from
the routes, in ps, as an average of sizes. The scaled column has one
`capacitance_scale` for each process, chosen by comparing these designs' nets
with that SPEF: 2.1 at 45 nm (Nangate45) and 1.8 at 130 nm (IHP SG13G2). The
45 nm LEF's edge capacitance for metal5 looks ten times too small, and was
corrected first.

| Design | Nets | No RC | From the LEF | Scaled |
|---|---|---|---|---|
| 45 nm gcd | 711 | 24.7 | 12.4 | 0.7 |
| 45 nm dynamic_node | 12,806 | 67.0 | 24.2 | 20.3 |
| 45 nm aes | 14,343 | 51.9 | 26.4 | 12.9 |
| 45 nm ibex | 15,379 | 152.6 | 83.7 | 18.2 |
| 130 nm spi | 198 | 45.5 | 10.6 | 17.0 |
| 130 nm gcd | 550 | 171.6 | 63.5 | 22.0 |
| 130 nm riscv32i | 10,967 | 521.5 | 230.7 | 21.4 |
| 130 nm aes | 17,108 | 261.7 | 130.2 | 59.0 |

After scaling, a net's capacitance is off by 10 to 11% on average above 20 fF,
16 to 17% from 2 to 20 fF, and about 30% below, where the wires matter least.

A model does better than one factor for all layers, and does it for designs it
wasn't made from. Here each layer's and via's R and C were fitted to the routed
nets of other designs and their SPEF: aes and dynamic_node at 45 nm, and aes at
130 nm. The LEFs are as they come.

| Design | Nets | No RC | From the LEF | With a model |
|---|---|---|---|---|
| 45 nm gcd | 711 | 24.7 | 12.7 | 2.1 |
| 45 nm ibex | 15,379 | 152.6 | 97.1 | 24.1 |
| 130 nm spi | 198 | 45.5 | 10.6 | 14.9 |
| 130 nm gcd | 550 | 171.6 | 63.5 | 18.0 |
| 130 nm riscv32i | 10,967 | 521.5 | 230.7 | 16.3 |

These designs have the same router, extractor and kind of power grid as those
the models were made from. Expect less from a model used elsewhere.

## Updating

`rcx_update` gives the same result as running `rcx_estimate` again with the
same options, but looks only at the nets that something reached since the last
run. What each kind of edit costs:

| Edit | Nets done again |
|---|---|
| a cell moved, turned, placed, unplaced, swapped, added or removed | the nets on it |
| a pin reconnected, or a net's use changed | the nets it leaves and joins |
| rcx's own RC changed or deleted by something else, or by undo | that net |
| a top port moved, renamed or reconnected | the nets with top ports |
| a cell's LEF pins or size, a layer or via value, the model | all |
| a hierarchical block's netlist, or a placed block with its own layout | all |
| more than 65,536 edits since the last run, or a file read | all |

On a design of a million cells, on a desktop PC, the first estimate takes about
2 seconds and 2 GB, and an update after moving one cell well under a
millisecond.

A net whose RC comes out the same isn't written, so a timer listening for
changes times only what changed.

An estimate and an update are one undo step each. After undoing an edit, run
`rcx_update` again: undo restores the RC as it was at that step, which may be
from before the edit.

RC corners and parasitics aren't saved by `write_db`, nor are models. After
`read_db`, run `rcx_estimate` again.

## What it leaves out

- Which nets couple with which, and so crosstalk. With a model, how much of a
  net's capacitance is coupling is there.
- What is near a wire: other nets' wires, the power grid and metal fill. A
  layer's capacitance is one number for all surroundings.
- Congestion: a router may detour or use other layers.
- Wider wires and spacing rules on chosen nets.
- Power and ground nets, and nets with one pin.
- Nets with an unplaced cell: they get no RC, and the command says how many.

## In C++

`#include "rcx/estimate.hpp"`: `rcx::estimate(ctx, options, design)`,
`rcx::update(ctx)` and `rcx::wires(ctx, options)`, on any
`le::ext::ExtensionContext`. Don't hold a view while calling them.
