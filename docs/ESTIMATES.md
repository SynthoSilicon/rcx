# How rcx estimates a net's RC

`rcx_estimate` writes one `net_parasitics` object for each signal net of the
current layout, or the only one, at one RC corner. `rcx_update` brings them up
to date after an edit. Neither needs routing or SPEF, only the LEF, the
netlist and a placement, and a [model](MODEL_FILES.md) of the process if the
LEF's R and C won't do. After `read_def`, run `link`, which matches the placed
cells to the netlist. If a global router has been run, its routes take the place
of the trees that rcx would make: see [below](#global-routes).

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
   - from a model with a table for the layer, farads by the
     [metal nearby](#nearby-metal)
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

`rcx_report_layers` prints them, here from an LEF. For a model with tables, the
last column has the least and the most in each layer's:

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

## Nearby metal

With a model that has [capacitance tables](MODEL_FILES.md#capacitance-tables),
`rcx_estimate` measures the metal around the wires on a grid over the die, layer
by layer. A grid cell is 30 tracks of the lowest signal layer wide, or more on a
die that would have over 2 million cells. In each it works out, to the nearest 1%:

- **the share of the tracks in use**, u: the length of the wires estimated for
  all the nets, against the tracks that the power grid leaves. The long sides of
  a strap count as wires too, as one runs beside them.
- **the share of the layer covered**, by those wires and the power grid.

A wire then gets its layer's table as an average, cell by cell along its length:

- **The gap.** Which tracks are in use isn't known before routing, so each is
  taken to be with the same chance, u. The nearest wire is on the next track with
  chance u, on the one after it with chance u(1 - u), and so on for four tracks.
  Otherwise there is none.
- **The layers above and below** (and the second ones, if the table has them) are
  taken as covered evenly by their share.

What the average has for each side goes to coupling and to ground as the metal
there is signals' wires or the power grid: if a third of the metal above is the
grid's, a third of `over` is ground.

The power grid is the layout's special wiring (DEF `SPECIALNETS`), and that of
placed blocks with a layout of their own. If it isn't drawn yet, give each
layer's straps, power and ground together:

```tcl
# M8 and M9 have a 2 um strap every 10 um, M5 a 0.4 um one every 5 um
rcx_estimate -model n7 -power_layers {{M9 2 10} {M8 2 10} {M5 0.4 5}}
```

On those layers they take the place of what is drawn.

Not counted: vias, metal inside cells, metal fill, and the wires of nets that have
no estimate.

## Global routes

rcx has no router of its own. If another extension, or a script, has put global
routes in the layout (Layout Engine's `global_route` objects, one for a net), a
net with one gets the RC of that route instead of a tree's. This needs no
option. `-ignore_global_routes` gives every net a tree all the same.

- **The wires** are the route's, on its layers, which may be any routing layers,
  whatever `-min_layer`, `-max_layer` and `-pair_lengths` say. Wires that lie on
  top of each other on one layer count once. Those that touch are joined, and
  layers are joined where the route has vias. A loop stays a loop.
- **Wires move to their pins.** A global router draws wires through the middles of
  its grid cells, and the pins in those cells are to the sides. So each straight
  run of wires with pins beside it moves sideways, to where it and the wires that
  meet it are shortest, but no further than its pins. A run with no pins beside it
  stays where the router put it, such as the far side of a detour. Wires that
  lead to nothing are left out.
- **The pins** aren't in a global route. Each gets a wire to the nearest point of
  the moved wires, or of another pin that is nearer, on the pair of layers that a
  tree's branch of that length would have, and vias up or down to it.
- **A wire's width** is what the route gives it, or else that of the net's
  non-default rule, or else the layer's own. R is in proportion to it. With the
  LEF's values so is the part of the C that is the area's. A model's C is for the
  layer's own width, so that of a wider wire is a little low.
- **A via** with several cuts has the R of one divided by them, and their C.
- **Nearby metal** has the wires of the routes in it, on the layers and about in
  the places where the router put them. That is the point of using them: where a
  router spreads wires out, coupling falls.
- **Route factors** are the model's for global routes, which are apart from those
  for trees: a global route has some of the router's detours and layers in it
  already. See [ROUTE_FACTORS.md](ROUTE_FACTORS.md#global-routes).

A net without a route, such as one within a single grid cell, gets a tree. The
command says how many nets have which. It also counts the pins that are over 100
tracks from their net's route: moving a cell doesn't change a route, so that one
may be out of date and need routing again. A route that is broken, such as one in
two pieces, or two routes for one net, is an error that names the net.

Only the global routes of the current layout are used. Those in the layouts of
placed blocks aren't, and are counted.

## Options

| Option | Default |
|---|---|
| `-rc_corner` | the only RC corner, or a new one called `rcx` |
| `-model` | none: R and C come from the LEF |
| `-model_corner` | the model's corner with the RC corner's name, or its only one |
| `-min_layer` | the second routing layer |
| `-max_layer` | the third from the top, as the top two are taken to be for power; the top one when there are four or fewer |
| `-pair_lengths` | `{15 120}`: the branch lengths, in microns, that move a branch to the next pair up. A process with more pairs can have more |
| `-power_layers` | none: the power grid is what the layout has. See above |
| `-max_segment` | 50 um; at least 1 |
| `-ignore_global_routes` | off: a net with a [global route](#global-routes) gets that one's RC |
| `-replace` | off: nets that already have RC from something else, such as SPEF, keep it |

If a layer it needs lacks a value, `rcx_estimate` says which. Set it with
`update_layer`, for example `update_layer layer:M4 -resistance 0.38`, or use a
model.

## How close it is

Many LEFs have no RC, and the capacitance in others is far below what an
extractor finds, as it leaves out the wires around a net. Compare a few nets
with SPEF before relying on the numbers. Correct a constant difference with the
corner's scales, or give each layer its own values with a model (the LEFs of the
45 and 130 nm processes below need about 2.1 and 1.8):

```tcl
update_rc_corner rc_corner:rcx -capacitance_scale 1.8   ;# with a model, -coupling_scale too
```

A model does better. Eight open designs, placed and routed with OpenROAD and
timed with `sta`: how far each setup end point's slack is from its slack with
the SPEF extracted from the routes, in ps, as an average of sizes. "One number"
is a model with one capacitance for each layer, fitted to routed nets of the
designs marked * and their SPEF. "Tables" is one with
[capacitance tables](MODEL_FILES.md#capacitance-tables) from test layouts, and
nothing in it comes from any of these designs. The LEFs are as they come.

| Design | Nets | No RC | From the LEF | One number | Tables |
|---|---|---|---|---|---|
| 45 nm gcd | 711 | 24.7 | 12.7 | 0.8 | 0.9 |
| 45 nm dynamic_node | 12,806 | 67.0 | 37.3 | 13.7 * | 9.8 |
| 45 nm aes | 14,343 | 51.9 | 31.8 | 8.4 * | 10.3 |
| 45 nm ibex | 15,379 | 225.2 | 146.6 | 29.1 | 12.5 |
| 130 nm spi | 198 | 45.5 | 10.6 | 21.0 | 6.4 |
| 130 nm gcd | 550 | 171.6 | 63.5 | 32.1 | 9.3 |
| 130 nm riscv32i | 11,010 | 519.5 | 234.5 | 39.9 | 20.0 |
| 130 nm aes | 17,108 | 261.7 | 130.2 | 70.5 * | 51.4 |

How far a net's capacitance is from the SPEF's, on average, for nets with more
than 30 um of wire (5 um at 7 nm, the ASAP7 process):

| Design | One number | Tables |
|---|---|---|
| 45 nm gcd | 8% | 8% |
| 45 nm dynamic_node | 12% * | 16% |
| 45 nm aes | 13% * | 15% |
| 45 nm ibex | 11% | 15% |
| 130 nm spi | 25% | 18% |
| 130 nm gcd | 24% | 17% |
| 130 nm riscv32i | 17% | 16% |
| 130 nm aes | 15% * | 13% |
| 7 nm aes, two power grids | 12% * | 10% |
| 7 nm uart, two power grids | 21 to 30% | 10 to 11% |

The tables themselves are close: on the finished routes, whose surroundings are
known, they give a net's capacitance to within 2 to 4%. The rest is what a router
does that an estimate can't know, such as which layers it takes and how it
spreads wires out. A number fitted to routed designs has some of that in it, for
that router. At 7 nm, leaving `above_2` and `below_2` out of the tables made the
errors 13 to 22%.

All of it is with one router and one extractor, both open. Expect less from a
model used with another router or extractor than it was made with.

## Updating

`rcx_update` gives the same result as running `rcx_estimate` again with the
same options, but looks only at the nets that something reached since the last
run. What each kind of edit costs:

| Edit | Nets done again |
|---|---|
| a cell moved, turned, placed, unplaced, swapped, added or removed | the nets on it |
| a pin reconnected, or a net's use changed | the nets it leaves and joins |
| a net's global route made, changed or deleted, or its non-default rule | that net |
| many global routes made at once, or the first or last on a layer that the options don't use | all |
| a non-default rule's widths, if there are global routes | all |
| rcx's own RC changed or deleted by something else, or by undo | that net |
| a top port moved, renamed or reconnected | the nets with top ports |
| special wiring drawn, changed or deleted, with a model that has tables | the nets near it |
| the die area, with such a model | all |
| a cell's LEF pins or size, a layer or via value, the model | all |
| a hierarchical block's netlist, or a placed block with its own layout | all |
| more than 65,536 edits since the last run, or a file read | all |

With a model that has tables, each edit also reaches the nets near
a wire that came, went or moved, if a share changed by enough to round
differently.

On a design of a million cells, on a desktop PC, the first estimate takes about
3 seconds and 2 GB, and an update after moving one cell well under a
millisecond. With a model that has tables the first estimate takes 3 to 4
seconds, and an update has more nets to do: after moving one cell by up to
20 um, about 280 nets in 4 milliseconds, and after moving 1,000 cells, 240,000
nets in about a second. With a global route for every net the first estimate takes
up to twice as long, and an update after one route changes as long as after moving
a cell.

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
- What is near a wire, unless a model has a table for its layer: otherwise the
  layer's capacitance is one number for all surroundings.
- Metal fill.
- Congestion, unless a router has made [global routes](#global-routes): it may
  detour or use other layers. A model's [route factors](ROUTE_FACTORS.md) make up
  for this on average.
- Wider wires on chosen nets, unless they have global routes, and their spacing
  rules.
- Power and ground nets, and nets with one pin.
- Nets with an unplaced cell: they get no RC, and the command says how many.

## In C++

`#include "rcx/estimate.hpp"`: `rcx::estimate(ctx, options, design)`,
`rcx::update(ctx)` and `rcx::wires(ctx, options)`, on any
`le::ext::ExtensionContext`. Don't hold a view while calling them.
