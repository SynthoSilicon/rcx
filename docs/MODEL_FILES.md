# Model files

A model holds a process's resistance and capacitance, for `rcx_estimate` to use
in place of the LEF's. It's for a process whose LEF has none, or whose values
are far from what an extractor finds. It's made in Tcl, usually in a file of
its own:

```tcl
rcx_model n45 {
    rcx_units -length um -resistance ohm -capacitance fF

    rcx_layer metal1 -width 0.07 -resistance 3.56 -ground_capacitance 0.052 -coupling_capacitance 0.038
    rcx_layer metal2 -width 0.07 -resistance 3.56 -ground_capacitance 0.052 -coupling_capacitance 0.038
    rcx_layer metal3 -width 0.07 -resistance 3.48 -ground_capacitance 0.055 -coupling_capacitance 0.043

    rcx_via via1 -resistance 5.3
    rcx_via via2 -resistance 5.1 -capacitance 0.014

    rcx_corner typ
    rcx_corner cworst -resistance_scale 1.08 -capacitance_scale 1.12 {
        rcx_layer metal3 -resistance 3.80 -ground_capacitance 0.059 -coupling_capacitance 0.051
        rcx_via via2 -resistance 6.0
    }
}
```

```tcl
source n45.tcl
rcx_estimate -rc_corner cworst -model n45    ;# uses the model's corner cworst
rcx_report_layers -model n45 -model_corner typ
```

[A test layout](TEST_LAYOUTS.md) gives a whole model, from an extractor's SPEF,
and finished designs give its [route factors](ROUTE_FACTORS.md).
`rcx_write_model` writes any model as such a file.

## The commands

- **`rcx_units`** comes first, once. All three units have to be given: `um` or
  `nm`; `ohm` or `kohm`; `F`, `pF`, `fF` or `aF`.
- **`rcx_layer`** gives a routing layer's R and C for each unit of a wire's
  length, at the width given. The resistance is not per square. The
  capacitance is either a [table](#capacitance-tables), by the metal around the
  wire, or two values for typical surroundings, the two parts that SPEF has. A
  wire's is their sum:
  - `-ground_capacitance`: to what doesn't switch, such as the substrate and
    the power grid;
  - `-coupling_capacitance`: to other signals' wires, all together.
- **`rcx_via`** gives the R and C of one via, by its cut layer. A via's
  capacitance is to ground, on top of the wires', and is 0 if left out.
- **`rcx_route_factors`** gives what a layer's estimates are multiplied by:
  [below](#route-factors).
- **`rcx_corner`** says how R and C differ at a corner. A model with no corner
  has a single one that changes nothing.

## A corner

Give it factors, values of its own, or both:

- `-resistance_scale` and `-capacitance_scale` multiply every R and every C of
  the model, all parts of it, by 1 if left out.
- A block, last, has `rcx_layer` and `rcx_via` commands with the corner's own
  values, in the model's units. **They are used as they are: the factors aren't
  for them.** Any flag may be left out there, `-width` too, and that value is
  the model's times the factor.

In the example, metal3 has the three values given at `cworst` and via2 has 6.0
ohm, while via2's capacitance is 0.014 x 1.12 fF and metal2's resistance
3.56 x 1.08 ohm. The layers and vias named must be in the model already, above
the corner.

## Route factors

The values above are for a wire whose place is known, and an estimate only
guesses where a router will put it. After the layers and vias, factors make up
for what the router adds on average:

```tcl
    rcx_route_factors metal3 -resistance 1.06 -ground_capacitance 0.98 -coupling_capacitance 0.93
    rcx_route_factors via2 -resistance 1.31 -ground_capacitance 1.12
```

`rcx_estimate` multiplies the R and C of the layer's wires, or of the cut layer's
vias, by them, whichever way the layer's C is given and at every corner. One that
is left out is 1. A cut layer has no coupling. `rcx_report_layers` prints R and C
with the factors in them, and those for a table in a column of their own.
Nets whose estimates are from [global routes](ESTIMATES.md#global-routes) have
factors of their own, and don't use these. They are given with `-global_routes`:

```tcl
    rcx_route_factors metal3 -global_routes -resistance 1.02 -ground_capacitance 0.99 -coupling_capacitance 0.97
```

`rcx_fit_route_factors` finds both kinds from finished designs:
[ROUTE_FACTORS.md](ROUTE_FACTORS.md).

## Names and Tcl

Names are the LEF's. The model's block, and a corner's, is ordinary Tcl, run where `rcx_model` is
called: it can read a file, loop and use the script's variables.

```tcl
set file [open layers.csv]
rcx_model n7 {
    rcx_units -length um -resistance ohm -capacitance fF
    while {[gets $file line] >= 0} {
        lassign [split $line ,] name width r ground coupling
        rcx_layer $name -width $width -resistance $r -ground_capacitance $ground -coupling_capacitance $coupling
    }
    foreach cut {V1 V2 V3} { rcx_via $cut -resistance 17 }
}
close $file
```

## Capacitance tables

A wire among others has more capacitance than one by itself, and most of it goes
to them. In place of the two capacitances, `-table` gives a layer's by what is
around the wire:

```tcl
    rcx_layer metal3 -width 0.07 -resistance 3.48 -table {
        gap   above  below  ground  beside  over   under
        0.07  0      0      0.040   0.130   0      0
        0.07  0      1      0.026   0.112   0      0.050
        0.07  1      0      0.030   0.118   0.036  0
        0.07  1      1      0.012   0.098   0.034  0.046
        0.21  0      0      0.056   0.060   0      0
        0.21  0      1      0.034   0.046   0      0.066
        0.21  1      0      0.042   0.050   0.050  0
        0.21  1      1      0.014   0.036   0.046  0.062
        none  0      0      0.084   0       0      0
        none  0      1      0.048   0       0      0.086
        none  1      0      0.062   0       0.066  0
        none  1      1      0.018   0       0.060  0.080
    }
```

The first line names the columns, in any order. Each line after it is a wire in
one kind of surroundings:

| Column | What it is |
|---|---|
| `gap` | the distance from the wire's edge to the wires beside it, on both sides, or `none` |
| `above`, `below` | how much of the next layer up and down is covered with metal, from 0 to 1 |
| `ground` | the wire's capacitance to what is always there, such as the substrate |
| `beside` | to the wires beside it, both together |
| `over`, `under` | to the metal on the layer above, and the layer below |
| `above_2`, `below_2` | optional: how much of the second layer up and down is covered |

The four capacitances are for each unit of a wire's length, in the model's units,
and the gap is in its unit of length. An estimate works out what is around each
wire, averages the table over it, and counts what goes to signals' wires as
coupling and what goes to the power grid as ground:
[ESTIMATES.md](ESTIMATES.md#nearby-metal). The same model then works for a full
design and a sparse one, and for one power grid and another.
[TEST_LAYOUTS.md](TEST_LAYOUTS.md) says how to get a table from an extractor.

The rows are every combination of the values that a column has, in any order:

- **`gap`** has `none` and one number or more, of which the smallest is what
  wires on neighbouring tracks have, `PITCH` - `WIDTH` in the LEF, or less.
  Between two gaps, values are read in a straight line against 1 / gap.
- **`above`** has 0 and 1, and any shares between them. Between two shares,
  values are read in a straight line. It is 0 alone if there is no layer above.
  The same goes for the other three.
- **`above_2`** is `-` where `above` is 1, as solid metal hides what is beyond
  it, and `below_2` where `below` is 1. Leave the two out if the table was made
  with those layers covered, or if they make little difference.

Some layers can have tables and others the two values. A layer that no wires go
on needs no table: how much of it is covered comes from the design.

In a corner's block, `-table` gives the corner a table of its own, only where the
model has one. Left out, it's the model's, with each capacitance times the
factor.

## What is checked

Each value must be a number above 0, or 0 for a via's capacitance and a part of a
layer's, and each name given once, in the model and in each corner. The same goes for route
factors, where 0 is only for a capacitance. A layer's
capacitance below 0.001 or above 10 fF per micron, all of it together, is
refused, as its unit must be wrong. A width in a corner's block must be the
model's. A table must have every row once, with no capacitance to what isn't
there: `beside` is 0 where the gap is `none`, `over` where `above` is 0, and
`under` where `below` is 0. An error says where it is:

```
rcx_model n45: n45.tcl line 6: rcx_layer metal3: needs -coupling_capacitance
rcx_model n45: n45.tcl line 7: rcx_layer metal4: its table has no row for gap 0.14 um, above 1, below 0, though it has each of these with others
rcx_model n45: n45.tcl line 12: rcx_corner cworst: line 3 of the block: rcx_via via3: the model has no via via3: give it before the corner
```

A model is made whole or not at all. After an error, a model of the same name
made earlier is still there, unchanged.

`rcx_estimate` checks the model against the technology:

- Every layer that wires may go on must be in it, and every cut layer from the
  first routing layer up to them. The LEF's values never fill a gap. A via
  above them, which only a pin on a higher layer needs, is left out of a net if
  it isn't in the model.
- A layer's `-width` must be its `WIDTH` in the LEF, if it has one: another
  means that the model is for another process.
- With a table on a layer that wires go on, the layout needs a die area, and
  each of those layers a `PITCH` in the LEF. The table's smallest gap can't be
  wider than the one between wires on neighbouring tracks, and it can't have
  `above` 0 alone if the LEF has a layer above, nor `below` if it has one below.

## Which corner

`-model_corner` if it's given; else the model's corner with the name of the RC
corner that the estimate is for; else the model's only one. Otherwise it's an
error that lists them.

The corner's values and factors are in the RC that `rcx_estimate` writes. The
RC corner's own `resistance_scale`, `capacitance_scale` (the ground part) and
`coupling_scale` are left as they are, for the timer to apply on top.

## Changing one

`rcx_model` with the name of a model there already replaces it. The next
`rcx_update` does every net again with the new values.

Models last as long as the session. `write_db` doesn't save them, and undo
doesn't change them.

`rcx_write_model n45 n45.tcl` writes one as a file that makes it again, to the
last digit. The comment right above `rcx_model` in a file stays with the model,
and is written too: that is where the SPEF files that a model was made from are
listed. Comments elsewhere aren't kept.

## In C++

`#include "rcx/model.hpp"`: fill in an `rcx::Model` and keep it with
`rcx::set_model(ctx, model)`, then name it in `rcx::Options::model`. Tables are in
`rcx/capacitance_table.hpp`, in microns and fF. An
`rcx::ModelCorner`'s own layers and vias have all their values: `rcx::layer_at`
and `rcx::via_at` give the model's at a corner, to start from.
