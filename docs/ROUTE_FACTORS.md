# Route factors and the error report

An estimate is made before a router has run, so it can't see the detours that
the router will make, the layers it will choose or the vias it will add. Route
factors make up for these on average: `rcx_estimate` multiplies the R and C of
each layer's wires, and of each cut layer's vias, by that layer's own. They are
found by comparing estimates with designs that are finished, and the same
comparison says how good the estimates are.

```tcl
# For each finished design, in a session of its own if it's large:
source n45.tcl                                  ;# the model, from a test layout
read_lef -library cells tech_and_cells.lef
read_verilog -netlist -library top cpu.v
read_def -library top cpu_routed.def
link
current_schematic [get_schematics -of design:cpu]
current_layout [get_layouts -of design:cpu]
read_spef -rc_corner typ cpu_typ.spef
rcx_write_routed_nets cpu.nets -model n45

# Then, with no design at all:
source n45.tcl
rcx_fit_route_factors n45 -designs {cpu.nets dma.nets} -check uart.nets -report errors.txt
rcx_write_model n45 n45.tcl
```

## 1. The nets of a finished design

`rcx_write_routed_nets` writes a line for each signal net: the R and C that the
extractor found on its route, and what `rcx_estimate` gives it from the
placement alone, layer by layer and without any route factors. It changes
nothing in the database. It needs:

- **The design as it was routed:** its netlist, and a DEF with the final
  placement and the power grid. The wires that the DEF has for signals aren't
  used.
- **Its SPEF**, read with `read_spef` into an RC corner of its own, `-rc_corner`
  if there are several. It has to be extracted without reduction, with the
  coupling between nets kept, and without the input capacitance of the cells'
  pins, which timers get from Liberty. For a hierarchical design, read the SPEF of every
  block.
- **The model**, at the corner that the SPEF is for: `-model_corner`, or the one
  with the RC corner's name. One corner is enough, as the factors are about
  where wires go and not what they are made of.
- **The layer options that you use with `rcx_estimate`**, such as `-max_layer`.
  Factors are only right for estimates with the same ones.

Nets are left out, and counted, if a cell on them isn't placed or if the SPEF has
no resistances for them. It's an error if no net has any coupling to another, as
the fit would then find that estimates should have none.

A net's R is all its resistances added up. Its ground C is what the SPEF has to
ground, to the power grid and to nets that aren't in the file. Its coupling C is
what it has to other signals, each counted once.

If the layout has [global routes](ESTIMATES.md#global-routes), the estimates are
from those instead: see [below](#global-routes).

The file is text and says what each column is. **It has the names of nets, and
their R and C.**

## 2. The fit

`rcx_fit_route_factors` finds the factors that bring the estimates of all the
nets in `-designs` closest to what was extracted, and puts them in the model, in
the place of any that it had. For R, for ground C and for coupling C separately,
they are the f of each layer i that make this least:

    sum over nets n of  w(n) * ((sum over i of f(i) * part(n, i)) - extracted(n))² / size(n)²   +   0.001 * N * sum over i of (f(i) - 1)²

- `part(n, i)` is what net n has from its estimated wires on layer i, or its vias
  on cut layer i.
- `size(n)` is the net's R, or for both kinds of C its whole C, so that an error
  counts as a share. It's that of the estimate, with the factors so far, over
  eight rounds, but no less than 0.3 of what was extracted.
- `w(n)` is 1 for nets of 150 tracks and longer, and less for shorter ones in
  proportion. Nets under 10 tracks are left out. The length is that of the
  estimate's wires, and a track is the `PITCH` of the lowest layer they go on.
- The last part pulls each factor towards 1, over N nets, which steadies those of
  layers that are mostly used together.
- No factor is below 0, or 0.1 for R. A layer that no net uses keeps 1.

It's an error if a file was written with other values of the model than it has
now, or if two were written with other options or for other technologies.

**Which designs:** real ones, with their usual power grid, from the router and
settings that the factors are for. Two or three of different kinds are better
than one large one. Keep at least one out, in `-check`: only its errors say how
far off a new design will be. Fit again when the router, its settings or the
layers that it may use change. The tables stay as they are. After
`rcx_read_test_layout` has made the model anew it has no factors: write the nets
and fit again.

**A factor below 0.5 or above 2** is in the report. It means that the estimate
puts wires on other layers than the router does: try other `-pair_lengths`,
`-min_layer` or `-max_layer`, and write the nets again.

`rcx_update` brings estimates that were made with the model up to date.
`rcx_write_model` writes the factors with the rest of it, and the SPEF files of
each design at the start of the file:

```tcl
# Route factors, from finished designs:
#   cpu   cpu_typ.spef   2026-12-20 09:14  sha256 5d7710c4e1a90b32
#   dma   dma_typ.spef   2026-12-20 10:31  sha256 0be4a91f7c33d528
#   Extractor, as these files name it: ...
# Kept out of the fits, for checking:
#   uart  uart_typ.spef  2026-12-20 10:40  sha256 c2d6e8035ab14f97
#   Extractor, as these files name it: ...

rcx_model n45 {
    ...
    rcx_route_factors metal3 -resistance 1.06 -ground_capacitance 0.98 -coupling_capacitance 0.93
    rcx_route_factors via2 -resistance 1.31 -ground_capacitance 1.12
```

They can be written by hand too: see [MODEL_FILES.md](MODEL_FILES.md#route-factors).

### Global routes

An estimate from a global route has some of what the factors make up for: the
router's detours and its choice of layers. So a model has a second set of factors
for nets with one, and without it they use 1, which `rcx_estimate` says if the
model has the first set.

To fit them, run the global router on the finished design's placement before
`rcx_write_routed_nets`. The file then has only the nets with a route, and what
an estimate from it gives them. `rcx_fit_route_factors`, given such files, fits
the second set and leaves the first as it is. It's an error to give it both kinds
at once. With `-ignore_global_routes` the file is as if there were no routes, so
that one session can write both.

These factors are for the pair of routers: the global one, whose name the file
and the model's comment have, and the one that finished the designs.

## 3. The error report

The command prints how far off each design's nets are, without the factors and
with them. `-report` writes the same to a file:

```
...
Design 3, kept out of the fit: 10,000 to 100,000 nets, 0.0% of them without RC from the extractor and 0.0% with a cell that isn't placed
Without route factors:
                                  Capacitance           Ground                Coupling              Resistance
                          Nets    size   mean    95%    size   mean    95%    size   mean    95%    size   mean    95%
  150 tracks or more      17.2    14.7   +6.0   39.0     7.1   -2.4   18.1    19.5   +8.4   53.8    16.0  -11.7   44.8
  10 to 150               82.8    19.9   +8.3   60.2    17.9  +16.2   43.7    19.0   -7.9   43.6    16.6  +11.4   67.8
  ...
  150 or more, layer 2     4.3    10.3   -8.1   23.7     5.2   +2.2   13.5    12.5  -10.3   27.6     7.4   -2.6   18.6
  150 or more, layer 3     4.8    19.8  +17.3   54.7     7.5   -3.0   18.4    24.3  +20.2   62.0    19.6  -15.7   48.8
  ...
With route factors:
                                  Capacitance           Ground                Coupling              Resistance
                          Nets    size   mean    95%    size   mean    95%    size   mean    95%    size   mean    95%
  150 tracks or more      17.2    10.1   -5.2   24.5     7.5   -5.3   20.3    12.4   +0.0   32.6    14.6   -2.1   33.2
  10 to 150               82.8    18.8   +6.6   56.2    13.1   +9.9   34.4    17.4   -3.3   41.7    14.4   +9.1   62.5
  ...
  150 or more, layer 2     4.3    10.1   -7.6   21.9     4.6   -2.0   12.5    10.2   -5.5   24.1     7.4   -2.9   17.2
  150 or more, layer 3     4.8    11.0   -5.3   27.2     8.8   -6.5   21.6    12.9   +1.3   36.3    19.2   +0.3   37.3
  ...
```

- **size** is how large a net's error is, on average, and **mean** is the average
  error: above 0 if the estimates have too much. **95%** is what 95 of 100 nets
  are within. The first says how good an estimate is, the second whether a whole
  design is off to one side.
- The errors of ground and coupling C are shares of the net's whole C, so the
  two add up to that of the whole.
- **By length**, as an error on a long net matters most to timing. **By layer**,
  as one bad table shows up there: a net is on the layer that most of its
  estimated C is on.

What to look for:

| What it shows | What it may be |
|---|---|
| A large mean without factors, the same for every length | the tables: see [the checks](TEST_LAYOUTS.md#the-checks) of the test layout, or metal fill, which they don't have |
| One layer far off, and the others not | that layer's table, or another layer that the router prefers |
| R too low, most of all on short nets | vias and detours, which the factors are for |
| Good with factors on the designs fitted to, and bad on those kept out | too few designs, or ones that are too much alike |
| Many nets without RC from the extractor | names that don't match, or SPEF that is reduced |

### What is in the file, and what isn't

The report is for taking away from where a process's data has to stay. It has
errors in %, and:

- whether the estimates are from global routes;
- how many nets a design has, as "1,000 to 10,000", and what share were left out;
- which share of the nets is in each class of length, in tracks, and on each
  layer;
- which factors are below 0.5 or above 2, but not what they are.

It has no R or C, no value of the model, no size in microns, and no name of a
layer, net, design, corner or file. Layers have numbers, from the lowest that
signals use, and designs in the order that they were given, and a global router's
name isn't in it. What the command
prints above the report, which names go with the numbers and what the factors
are, isn't in the file.

`rcx_read_test_layout -report` writes [the checks of a test layout](TEST_LAYOUTS.md#reading-it-back)
in the same way.

It's plain text, so read it before you share it, and check that your agreements
with the foundry and with the extractor's vendor allow it.

## What to expect

Open designs, placed and routed with OpenROAD and extracted with OpenRCX, with
models from test layouts. Nets of 150 tracks and more, the size of the error and
its average in %, without factors and with them:

| Design | | Capacitance | with factors | Resistance | with factors |
|---|---|---|---|---|---|
| 45 nm aes | fitted | 14.9 (+0.9) | 10.1 (-3.8) | 13.4 (-7.0) | 14.4 (-0.2) |
| 45 nm dynamic_node | fitted | 15.7 (+9.4) | 9.3 (-2.4) | 17.2 (-6.0) | 20.7 (+6.5) |
| 45 nm ibex | kept out | 14.9 (+6.6) | 9.9 (-4.8) | 16.0 (-11.7) | 14.6 (-2.1) |
| 45 nm gcd | kept out | 6.8 (-1.8) | 6.2 (-0.7) | 7.2 (-3.1) | 6.3 (-1.2) |
| 130 nm aes | fitted | 11.4 (+1.2) | 10.4 (-0.3) | 17.9 (+12.0) | 15.0 (-0.5) |
| 130 nm riscv32i | kept out | 13.7 (-5.0) | 13.0 (-5.5) | 25.2 (+22.6) | 16.7 (+8.8) |
| 130 nm gcd | kept out | 15.8 (-11.3) | 13.3 (-8.4) | 33.8 (+30.8) | 24.9 (+15.6) |
| 7 nm aes | fitted | 10.4 (+0.8) | 9.8 (-1.5) | 17.5 (-13.9) | 13.2 (-0.1) |
| 7 nm uart | kept out | 10.8 (+6.1) | 10.3 (+4.0) | 16.4 (-14.4) | 9.2 (-2.0) |
| 7 nm gcd | kept out | 13.4 (-1.5) | 14.0 (-3.9) | 18.9 (-15.3) | 11.3 (-2.4) |

At 45 nm, and for the larger 7 nm design that was kept out, factors bring the
error in capacitance down to about 10%. At 130 nm, with a single design to fit
to, they help resistance most. The three called gcd are small, with some 20 long
nets each. Short nets gain little. What is left differs from net to net and from
design to design, which a factor for a layer can't correct. Expect more if the
factors were fitted to another router's designs.

The same designs with the global routes that OpenROAD made for them, and factors
fitted to the same ones. Both columns are with factors:

| Design | | Capacitance, trees | global routes | Resistance, trees | global routes |
|---|---|---|---|---|---|
| 45 nm aes | fitted | 10.1 (-3.8) | 8.2 (-1.0) | 14.4 (-0.2) | 6.0 (-1.9) |
| 45 nm dynamic_node | fitted | 9.3 (-2.4) | 8.0 (+0.9) | 20.7 (+6.5) | 6.2 (-0.4) |
| 45 nm ibex | kept out | 9.9 (-4.8) | 7.1 (+1.0) | 14.6 (-2.1) | 5.2 (-0.8) |
| 45 nm gcd | kept out | 6.2 (-0.7) | 7.8 (+1.2) | 6.3 (-1.2) | 6.4 (-1.7) |
| 130 nm aes | fitted | 10.4 (-0.3) | 9.7 (-1.2) | 15.0 (-0.5) | 12.5 (-2.3) |
| 130 nm riscv32i | kept out | 13.0 (-5.5) | 9.1 (-2.2) | 16.7 (+8.8) | 15.4 (-5.1) |
| 130 nm gcd | kept out | 13.3 (-8.4) | 13.4 (-2.3) | 24.9 (+15.6) | 20.9 (+3.2) |
| 7 nm aes | fitted | 9.8 (-1.5) | 8.8 (-2.8) | 13.2 (-0.1) | 9.0 (-1.2) |
| 7 nm uart | kept out | 10.3 (+4.0) | 12.4 (+5.5) | 9.2 (-2.0) | 7.6 (-0.2) |
| 7 nm gcd | kept out | 14.0 (-3.9) | 10.0 (-3.0) | 11.3 (-2.4) | 7.6 (+1.4) |

Resistance gains most, as the layers are the router's. But these are the routes
that the designs were finished from. With routes from another global router, the
`grx` extension, which these designs don't follow, estimates with factors were
about as good as from trees: on the six designs that were kept out, the error in
capacitance was between 3.7 lower and 1.0 higher, and in resistance between 2.3
lower and 0.5 higher. So the large gain needs the finishing router's own global
routes, or one that keeps to those it is given. None of these designs is
congested, so what routes gain on one that is hasn't been measured.

## In C++

`rcx/routed_nets.hpp` collects a design's nets, and reads and writes the files.
`rcx/route_factors.hpp` has the fit, and `rcx/error_report.hpp` the report.
