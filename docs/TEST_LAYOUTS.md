# Test layouts

A model's values are only as good as where they come from. A test layout gets
them from the extractor you trust: it's a design of straight wires, each in
surroundings that are known exactly, and of chains of vias. Extract it at each
of your corners, and [read the SPEF back](#reading-it-back) as
[a model](MODEL_FILES.md).

```tcl
read_lef -library cells tech.lef
rcx_write_test_layout tiles -directory calibration
```

This writes three files, and doesn't change the database:

| File | What it is |
|---|---|
| `tiles.def` | the layout: every net routed, with its pins |
| `tiles.v` | the same nets and pins as a netlist, for a tool that needs one |
| `tiles.tiles` | [what each net is](#the-list) |

The layout has no cells, so the technology LEF is all that an extractor needs
to read with it. Extract it as you extract a finished design, at each corner,
with these settings:

- Coupling is kept between nets, however small, and not moved to ground below
  some threshold.
- Every net is extracted, and the RC isn't reduced.
- `VSS` counts as ground.
- The layout isn't changed first, such as by routing it again. Do add metal fill
  if your finished designs are extracted with theirs.

## Reading it back

```tcl
rcx_read_test_layout n45 calibration/tiles.tiles -spef {typ typ.spef cworst cworst.spef}
rcx_write_model n45 n45.tcl
```

This makes the model `n45`, with a [table](MODEL_FILES.md#capacitance-tables)
and a resistance for each layer that was measured, and the R and C of the vias.
The first corner's values are the model's, and every other corner has its own.
With one corner, `-spef typ.spef` does. It needs no LEF, only the list and the
SPEF, and doesn't change the database.

`rcx_write_model` keeps it in a file, which starts with where it's from:

```tcl
# RC model n45, written by rcx on 2026-12-24 at 14:05
# Layers and vias, from the test layout calibration/tiles.tiles:
#   typ     typ.spef     2026-12-23 18:20  sha256 3f1c09d2a4b7e650
#   cworst  cworst.spef  2026-12-23 18:52  sha256 a80257be19c3d4f7
# Extractor, as these files name it: ...
```

The date is the file's own, and the last number is the start of what `sha256sum`
prints for it. These lines stay with the model when the file is read and written
again.

It also prints how far the model is from the wires that [check](#the-checks)
what its tables leave out, for each layer, at the corner where it's furthest off.
A number above 0 means that the model has too much. Those beyond `-limit`, 2%
if left out, have a `*`. This is an open 45 nm kit, extracted with OpenRCX:

```
rcx: model n45: 8 layers and 7 cut layers at 1 corner, from 2660 wires and 14 via chains
How far the model is from what was extracted, in %:
                       metal1    metal2    metal3    metal4    metal5    metal6    metal7    metal8
next_gap                 +0.0      -2.2*     -0.1      +0.0      +0.0      +0.0      +0.0      +0.0
beside_width x3          -5.3*     +0.0      +0.0      +0.0      +0.0      +0.0      +0.0      +0.0
beside_width x10         -5.3*     +0.0      +0.0      +0.0      +0.0      +0.0      +0.0      +0.0
other_gap none           +3.8*     -3.8*     +0.0      +0.0      +0.0      +0.0      +0.0      +0.0
gap                      -1.5      -0.1      +0.3      +0.6      +0.0      +0.4      +0.2     +25.0*
...
* are more than 2% off: TEST_LAYOUTS.md says what each one checks
```

Each is for one kind of wire, chosen to show one effect, so none of them is the
error of a whole design. `resistance` is for the wires of the tables: how far the
layer's resistance, their average, is from the one that differs most.

`-report errors.txt` writes the same to a file, at each corner, with nothing in it
to tell the process by: layers and corners have numbers, in the order of the
list and of `-spef`, and there are no R, C or widths. The next step is to
compare estimates with finished designs: [ROUTE_FACTORS.md](ROUTE_FACTORS.md).

It's an error if a measured net isn't in the SPEF, has no resistance from pin to
pin or is reduced, or if no wire has any coupling. So is a capacitance to one
part of a wire's surroundings that falls as the wire gets longer, by more than 5%
of the wire's whole. One that falls by less is 0 in the model, with the
wire's whole as it was, and beyond 1% the command says how many there were. Wires of a rule's width are
extracted, but not in the model: it has only each layer's own width.

## What it needs

- Each routing layer to be measured, and the two above it, has a `DIRECTION`, a
  `WIDTH` and a wider `PITCH` in the LEF. The lines are on the tracks that
  `OFFSET` and `PITCH` give.
- There is a `VIA` between each two layers. The first default one with a single
  cut is used, else any default one, else any. If the LEF only has rules to
  generate vias, add a `VIA` in a LEF of its own.

Options:

- **`-min_layer`** and **`-max_layer`**: whose wires to measure. By default from
  the lowest layer to the third from the top, as the top two are taken to be
  for power, or to the top one of four or fewer. Vias are measured from the
  lowest layer there is.
- **`-rules`**: non-default rules whose wires you want to estimate too, such as
  double width with double spacing for clocks. They come from the LEF, or are
  made by hand:

  ```tcl
  create_non_default_rule -technology [get_technologies] -name wide
  create_non_default_rule_layer -non_default_rule non_default_rule:wide -layer_name M5 -width 0.08 -spacing 0.08
  rcx_write_test_layout tiles -rules wide
  ```

## The wires

A tile is one wire to measure, in the middle of five:

```
     layer above   | | | | | | | |     lines, or solid, or nothing
     ______________________________
     ______________________________    next wire
                                       gap
     ______________________________    wire beside it
                                       gap
     ==============================    the wire that is measured
                                       gap
     ______________________________    wire beside it
                                       gap
     ______________________________    next wire
     layer below   | | | | | | | |     lines, or solid, or nothing
```

There is one for every combination of these, for each layer:

| What | Values |
|---|---|
| width | the layer's, and that of each rule in `-rules` |
| gap | to a wire on the 1st, 2nd, 3rd and 4th track, and no wire. A rule's wires have its spacing, and the first four tracks that are at least that far away |
| the layer above, and the layer below | nothing, a line on every 8th track, a line on every 2nd track, or solid metal |
| the layers after those | nothing or a line on every 2nd track, where the next layer is empty or has a line on every 8th track. Beyond more metal than that they always have lines, and beyond solid metal they are left out, as it hides them |

The first few lines above a wire add far more capacitance than the last few,
which is why there are two kinds of lines and both are sparse. Two layers away,
a line on every 2nd track is taken to be as good as solid metal.

Each wire is there at two lengths, the longer one twice the shorter. The
difference between the two has no effects of the wire's ends in it:

    value per micron = (value of the longer - value of the shorter) / (difference in length)

The shorter one is 50 um, or 40 tracks if that is more, and then up to a whole
number of the lines that cross it. Tiles are at least 10 um or 20 tracks apart,
and the layers above and below go on past the wires.

The wires beside a wire, and the lines above and below it, are nets of their
own, so that the SPEF says how much capacitance goes to each. The second layers
up and down are part of `VSS`, and count as ground.

## The vias

For each cut layer there are two chains, which go up and down between its two
layers in a staircase: one with 2 vias and one with 10, with about the same
length of wire on each layer. What the longer one has more, once the wires'
own R and C are taken off, is that of 8 vias.

## The model's values

Every value for a micron of wire is from the two lengths of a tile, as above. The
wire's resistance is from one pin to the other, through all that lies between
them, and its capacitance has four parts:

| In the table | To |
|---|---|
| `beside` | the wires on both sides: `_left`, `_right`, `_left2` and `_right2` |
| `over` | `_above` |
| `under` | `_below` |
| `ground` | everything else: `VSS`, metal fill and the wires of other tiles |

A coupling that the SPEF has under both nets counts once. Values are kept to six
digits, about as many as SPEF files have. A row for a layer beyond lines on every 2nd track, or
beyond solid metal, is there for each share of it but always the same.

## The checks

A table leaves things out. A few more tiles for each layer say how much that
matters in your process, when it's [read back](#reading-it-back). Each is a wire of the usual width with a wire on the
next track on both sides and lines on every 2nd track above and below, but for
one thing:

| Check | What is different | What it's a check of |
|---|---|---|
| `next_gap` | no wires after the ones beside it | that only the nearest wire on each side matters |
| `beside_width` | wires beside it that are 3 and 10 times as wide | that their width doesn't matter |
| `other_gap` | on one side no wire (`none`), or one on the 3rd track | that the two sides can be averaged |
| `gap` | one and a half tracks | the values between two gaps |
| `share` | lines on every 4th track, with wires beside it and without (`alone`) | the values between two shares |
| `share_2` | nothing on the next layers, and on the ones after a line on every 8th track, or solid metal (`solid`) | the same for those |
| `hidden` | lines on the next layers, nothing on the ones after | that every 2nd track hides what is beyond it |
| `density` | its own layer full, out to 20 um | that metal further away on the layer doesn't matter |
| `length` | four times as long | that capacitance grows evenly with length |

## The list

`tiles.tiles` is text, with `#` before comments, and has two tables: a line for
each wire, then a line for each chain. Lengths are in microns, and `-` is for
what doesn't apply.

| Column | What it is |
|---|---|
| `wire` | the net |
| `check` | which check it's for, or `-` for a wire of the tables |
| `layer`, `width`, `length` | the wire itself |
| `gap`, `other_gap` | from its edge to the wire beside it, on each side, or `none` |
| `next_gap` | from that wire to the one after it |
| `beside_width` | the width of the wire beside it; 0 if there is none |
| `above`, `below` | how much of the next layer up and down is covered, from 0 to 1. `-`: there is no such layer |
| `above_2`, `below_2` | the same for the layer after. `-`: there is none, or solid metal hides it |
| `density` | `dense` if its own layer is full |

| Column | What it is |
|---|---|
| `chain` | the net |
| `lower`, `cut`, `upper`, `via` | the layers, and the `VIA` drawn |
| `vias` | how many |
| `lower_length`, `upper_length` | how much wire it has on each layer |

For a net `tile_7`, the wires beside it are `tile_7_left` and `tile_7_right`,
the next ones `tile_7_left2` and `tile_7_right2`, and the layers above and below
`tile_7_above` and `tile_7_below`. A net's pins are `tile_7_a` at one end and
`tile_7_b` at the other.
