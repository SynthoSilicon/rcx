# Test layouts

A model's values are only as good as where they come from. A test layout gets
them from the extractor you trust: it's a design of straight wires, each in
surroundings that are known exactly, and of chains of vias. Extract it at each
of your corners, and the SPEF has what [a model](MODEL_FILES.md)'s tables and
vias need.

```tcl
read_lef tech.lef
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

## The checks

A table leaves things out. A few more tiles for each layer say how much that
matters in your process. Each is a wire of the usual width with a wire on the
next track on both sides and lines on every 2nd track above and below, but for
one thing:

| Check | What is different | What it's a check of |
|---|---|---|
| `next_gap` | no wires after the ones beside it | that only the nearest wire on each side matters |
| `beside_width` | wires beside it that are 3 and 10 times as wide | that their width doesn't matter |
| `other_gap` | on one side no wire, or one on the 3rd track | that the two sides can be averaged |
| `gap` | one and a half tracks | the values between two gaps |
| `share` | lines on every 4th track, with wires beside it and without | the values between two shares |
| `share_2` | nothing on the next layers, and on the ones after a line on every 8th track, or solid metal | the same for those |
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
