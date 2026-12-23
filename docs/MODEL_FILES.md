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

## The commands

- **`rcx_units`** comes first, once. All three units have to be given: `um` or
  `nm`; `ohm` or `kohm`; `F`, `pF`, `fF` or `aF`.
- **`rcx_layer`** gives a routing layer's R and C for each unit of a wire's
  length, at the width given. The resistance is not per square. The
  capacitance is in the two parts that SPEF has, and a wire's is their sum, in
  typical surroundings or with [nearby metal](#nearby-metal) added:
  - `-ground_capacitance`: to what doesn't switch, such as the substrate and
    the power grid;
  - `-coupling_capacitance`: to other signals' wires, all together.
- **`rcx_via`** gives the R and C of one via, by its cut layer. A via's
  capacitance is to ground, on top of the wires', and is 0 if left out.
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

## Nearby metal

A wire among others has more capacitance than one by itself. Three more options
of `rcx_layer` say how much, for each unit of a wire's length. The other two are
then those of a wire with no other near it, so `-coupling_capacitance` is
usually 0:

| Option | Added if |
|---|---|
| `-beside_capacitance` | all the tracks beside the wire are in use |
| `-above_capacitance` | the layer above is covered with metal |
| `-below_capacitance` | the layer below is covered with metal |

```tcl
    rcx_layer metal3 -width 0.07 -resistance 3.48 -ground_capacitance 0.062 -coupling_capacitance 0 \
        -beside_capacitance 0.071 -above_capacitance 0.024 -below_capacitance 0.030
```

Where a third of the tracks are in use, a third of `-beside_capacitance` is
added, and so on: as coupling for the part of it that is signals' wires, and to
ground for the power grid's. An estimate counts what is in use from the wires it has
estimated for every net and the power grid:
[ESTIMATES.md](ESTIMATES.md#nearby-metal). The same model then works for a
full design and a sparse one, and for one power grid and another.

Left out, each is 0, or in a corner's block the model's times the factor. A
model where all are 0 ignores nearby metal.

## What is checked

Each value must be a number above 0, or 0 for a via's capacitance, one part of a
layer's and what nearby metal adds, and each name given once, in the model and
in each corner. A layer's capacitance below 0.001 or above 10 fF per micron, all
of it together, is refused, as its unit must be wrong. A width in a corner's
block must be the model's. An error says where it is:

```
rcx_model n45: n45.tcl line 6: rcx_layer metal3: needs -coupling_capacitance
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
- With nearby metal, the layout needs a die area, and the layers that wires go
  on a `PITCH` in the LEF.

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
last digit.

## In C++

`#include "rcx/model.hpp"`: fill in an `rcx::Model` and keep it with
`rcx::set_model(ctx, model)`, then name it in `rcx::Options::model`. An
`rcx::ModelCorner`'s own layers and vias have all their values: `rcx::layer_at`
and `rcx::via_at` give the model's at a corner, to start from.
