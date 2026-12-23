# Model files

A model holds a process's resistance and capacitance, for `rcx_estimate` to use
in place of the LEF's. It's for a process whose LEF has none, or whose values
are far from what an extractor finds. It's made in Tcl, usually in a file of
its own:

```tcl
rcx_model n45 {
    rcx_units -length um -resistance ohm -capacitance fF

    rcx_layer metal1 -width 0.07 -resistance 3.56 -capacitance 0.090
    rcx_layer metal2 -width 0.07 -resistance 3.56 -capacitance 0.090
    rcx_layer metal3 -width 0.07 -resistance 3.48 -capacitance 0.098

    rcx_via via1 -resistance 5.3
    rcx_via via2 -resistance 5.1 -capacitance 0.014

    rcx_corner typ
    rcx_corner cworst -resistance_scale 1.08 -capacitance_scale 1.12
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
  capacitance is all of a wire's: to the ground and to its neighbours, both
  sides. It's one number for typical surroundings, or depends on
  [nearby metal](#nearby-metal).
- **`rcx_via`** gives the R and C of one via, by its cut layer. A via's
  capacitance is on top of the wires' and is 0 if left out.
- **`rcx_corner`** multiplies every R and every C, by 1 if left out. A model
  with no corner has a single one that changes nothing.

Names are the LEF's. The block is ordinary Tcl, run where `rcx_model` is
called: it can read a file, loop and use the script's variables.

```tcl
set file [open layers.csv]
rcx_model n7 {
    rcx_units -length um -resistance ohm -capacitance fF
    while {[gets $file line] >= 0} {
        lassign [split $line ,] name width r c
        rcx_layer $name -width $width -resistance $r -capacitance $c
    }
    foreach cut {V1 V2 V3} { rcx_via $cut -resistance 17 }
}
close $file
```

## Nearby metal

A wire among others has more capacitance than one by itself. Three more options
of `rcx_layer` say how much, for each unit of a wire's length; `-capacitance`
is then that of a wire with no other near it:

| Option | Added if |
|---|---|
| `-beside_capacitance` | all the tracks beside the wire are in use |
| `-above_capacitance` | the layer above is covered with metal |
| `-below_capacitance` | the layer below is covered with metal |

```tcl
    rcx_layer metal3 -width 0.07 -resistance 3.48 -capacitance 0.062 \
        -beside_capacitance 0.071 -above_capacitance 0.024 -below_capacitance 0.030
```

Where a third of the tracks are in use, a third of `-beside_capacitance` is
added, and so on. An estimate counts what is in use from the wires it has
estimated for every net and the power grid:
[ESTIMATES.md](ESTIMATES.md#nearby-metal). The same model then works for a
full design and a sparse one, and for one power grid and another.

Left out, each is 0. A model where all are 0 ignores nearby metal.

## What is checked

Each value must be a number above 0 (a via's capacitance, and what nearby metal
adds, may be 0), and each name given once. A capacitance below 0.001 or above
10 fF per micron is refused, as its unit must be wrong. An error says where it
is:

```
rcx_model n45: n45.tcl line 6: rcx_layer metal3: needs -capacitance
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

The corner's factors are in the RC that `rcx_estimate` writes. The RC corner's
own `resistance_scale` and `capacitance_scale` are left as they are, for the
timer to apply on top.

## Changing one

`rcx_model` with the name of a model there already replaces it. The next
`rcx_update` does every net again with the new values.

Models last as long as the session. `write_db` doesn't save them, and undo
doesn't change them.

`rcx_write_model n45 n45.tcl` writes one as a file that makes it again, to the
last digit.

## In C++

`#include "rcx/model.hpp"`: fill in an `rcx::Model` and keep it with
`rcx::set_model(ctx, model)`, then name it in `rcx::Options::model`.
