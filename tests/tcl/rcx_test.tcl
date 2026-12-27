# rcx's commands in le_shell, on a placed design read from LEF, Verilog and
# DEF. Every coordinate is in tests/data/tiny.*: u1/Y to u2/A is 9 um, u2/Y to
# u3/A 9 across and 4 up, and u3/Y to the port `out` 27.5.

proc expect {what actual expected} {
    if {$actual ne $expected} {
        error "$what: expected \"$expected\", got \"$actual\""
    }
}

proc expect_near {what actual expected} {
    if {abs($actual - $expected) > 1e-6 * abs($expected)} {
        error "$what: expected $expected, got $actual"
    }
}

proc expect_error {what pattern script} {
    if {![catch {uplevel 1 $script} message]} {
        error "$what: no error"
    }
    if {![string match $pattern $message]} {
        error "$what: expected an error matching \"$pattern\", got \"$message\""
    }
}

# A net's network at a corner, and its wires' length from its capacitance:
# 0.11 fF a micron.
proc network {net {corner rcx}} {
    foreach network [get_net_parasitics -of rc_corner:$corner] {
        if {[get_properties $network .net] eq "net:$net"} {
            return $network
        }
    }
    return ""
}
proc length {net {corner rcx}} {
    set total 0.0
    foreach farads [get_properties [network $net $corner] .cap_farads] {
        set total [expr {$total + $farads}]
    }
    return [expr {$total / 0.11e-3}]
}

set data [file normalize [file join [file dirname [file normalize [info script]]] .. data]]

expect_error "no technology" "*read a technology LEF first*" {rcx_report_layers}
expect_error "no layout" "*there is no layout*" {rcx_estimate}
expect_error "nothing estimated" "*run rcx_estimate first*" {rcx_update}

read_lef -library cells [file join $data tiny.lef]
read_verilog -netlist -library tiny [file join $data tiny.v]
read_def -library tiny [file join $data tiny.def]

# Read, but not matched to the netlist yet: no net has a placed cell.
rcx_estimate -rc_corner early
expect "networks before link" [get_net_parasitics] ""
link
expect "networks after link" [rcx_update] 4
delete_rc_corner rc_corner:early
current_schematic [get_schematics -of design:tiny]
current_layout [get_layouts -of design:tiny]

set_user_units -capacitance pF -resistance ohm

rcx_report_layers
expect_error "option" "*unknown option -x*" {rcx_estimate -x 1}
expect_error "value" "*-min_layer needs a value*" {rcx_estimate -min_layer}
expect_error "lengths" "*a list of lengths*" {rcx_estimate -pair_lengths {10 far}}
expect_error "infinite length" "*must be above 0 and rising*" {rcx_estimate -pair_lengths {15 inf}}
expect_error "short segment" "*1 micron or more*" {rcx_estimate -max_segment 0.001}
expect_error "segment" "*a length in microns*" {rcx_estimate -max_segment long}
expect_error "segment" "*a length in microns*" {rcx_estimate -max_segment NaN}
expect_error "layer" "*M9 isn't a routing layer*" {rcx_estimate -max_layer M9}
expect "no corner after errors" [get_rc_corners] ""

expect "corner" [rcx_estimate] rc_corner:rcx
expect "networks" [llength [get_net_parasitics -of rc_corner:rcx]] 4
expect_near "n1" [length n1] 9
expect_near "n2" [length n2] 13
expect_near "in" [length in] 9
expect_near "out" [length out] 27.5

# Moving a cell changes its own nets only.
expect "nothing to do" [rcx_update] 0
update_placement placement:u2 -location {12 0}
expect "u2's nets" [rcx_update] 2
expect_near "n1" [length n1] 11
expect_near "n2" [length n2] 11
undo
undo
expect "after undo" [rcx_update] 0
expect_near "n1" [length n1] 9

# Another corner, by token and with other layers.
expect "corner" [rcx_estimate -rc_corner rc_corner:low -min_layer layer:M1 -max_layer M2 -pair_lengths {} -max_segment 5] rc_corner:low
expect "both corners" [llength [get_net_parasitics]] 8
expect_near "n1 at low" [length n1 low] 9
expect_error "which corner" "*several RC corners*" {rcx_estimate}
update_placement placement:u2 -location {12 0}
expect "both corners' nets" [rcx_update] 4

# A script's own RC is kept, until told otherwise.
update_net_parasitics [network n1] -source script -cap_farads [list 1 1]
expect "kept" [rcx_update] 0
rcx_estimate -rc_corner rcx -replace
expect_near "replaced" [length n1] 11
expect "source" [get_properties [network n1] .source] rcx

# Models.
delete_rc_corner [get_rc_corners]
foreach command {{rcx_units -length um -resistance ohm -capacitance fF} {rcx_layer M1 -width 1 -resistance 1 -ground_capacitance 1 -coupling_capacitance 0} {rcx_via V1 -resistance 1} {rcx_route_factors M1 -resistance 2} {rcx_corner c} {rcx_corner c {}}} {
    expect_error "$command outside a block" "*[lindex $command 0]*: only works in an rcx_model block" $command
}
expect_error "no block" "rcx_model: takes a name and a block*" {rcx_model m}
expect_error "no name" "*a model needs a name" {rcx_model {} {}}
expect_error "an empty block" "rcx_model m: it has fewer than two layers" {rcx_model m {}}

# Any Tcl works in the block, which runs where rcx_model is called.
proc make_model {name ohms {also {}}} {
    rcx_model $name {
        rcx_units -length nm -resistance kohm -capacitance aF
        # Twice the LEF's capacitance: 220 aF a micron, 70 of them coupling.
        for {set i 1} {$i <= 4} {incr i} {
            rcx_layer M$i -width 100 -resistance [expr {$ohms * 1e-6}] -ground_capacitance 0.15 -coupling_capacitance 0.07
        }
        foreach cut {V1 V2 V3} {
            rcx_via layer:$cut -resistance 0.004 -capacitance 50
        }
        rcx_corner slow -resistance_scale 1.5
        rcx_corner fast -capacitance_scale 0.5
        eval $also
    }
}
expect "a model" [make_model m 3] m
expect_error "which corner" "*model m has several corners: name one of slow, fast" {rcx_estimate -model m}
expect_error "unknown model" "*there is no model x: there is m" {rcx_estimate -model x}
expect_error "corner alone" "*a model's corner needs a model" {rcx_report_layers -model_corner slow}
expect "no corner after errors" [get_rc_corners] ""
rcx_report_layers -model m -model_corner slow
rcx_report_layers -model m -model_corner rc_corner:slow
expect "a corner by its name" [rcx_estimate -rc_corner fast -model m] rc_corner:fast
expect "another corner" [rcx_estimate -rc_corner late -model m -model_corner slow] rc_corner:late
proc total {property net corner} {
    return [expr [join [concat 0 [get_properties [network $net $corner] $property]] +]]
}
# n1 is 11 um on M3: two vias and a wire, and two vias down again.
expect_near "R at fast" [total .res_ohms n1 fast] [expr {4 * 4 + 11 * 3}]
expect_near "R at slow" [total .res_ohms n1 late] [expr {1.5 * (4 * 4 + 11 * 3)}]
expect_near "C at fast" [total .cap_farads n1 fast] [expr {0.5e-3 * (4 * 0.05 + 11 * 0.15)}]
expect_near "C at slow" [total .cap_farads n1 late] [expr {1e-3 * (4 * 0.05 + 11 * 0.15)}]
expect_near "coupling at fast" [total .cc_farads n1 fast] [expr {0.5e-3 * 11 * 0.07}]
expect_near "coupling at slow" [total .cc_farads n1 late] [expr {1e-3 * 11 * 0.07}]

# Written and read again it's the same model, so nothing changes.
set scratch [file tempfile path]
close $scratch
rcx_write_model m $path
source $path
expect "the same model" [rcx_update] 0
expect_error "a model that isn't there" "*there is no model x: there is m" {rcx_write_model x $path}
expect_error "a folder that isn't there" "rcx_write_model: *no such file*" {rcx_write_model m $path.d/m.tcl}

# A model made again takes the old one's place, unless anything is wrong.
make_model m 6
expect "both corners' nets" [rcx_update] 8
expect_near "R at fast" [total .res_ohms n1 fast] [expr {4 * 4 + 11 * 6}]
expect_error "an error in the block" "rcx_model m: rcx_test.tcl line *: rcx_corner slow: the model has corner slow already" {make_model m 9 {rcx_corner slow}}
expect_error "another error" "rcx_model m: *: made up" {make_model m 9 {error "made up"}}
expect_error "a return" "rcx_model m: a return, break or continue ended the block early" {make_model m 9 return}
expect_error "a break" "rcx_model m: a return, break or continue*" {make_model m 9 break}
expect_error "a wrong value" "rcx_model m: rcx_test.tcl line *: rcx_layer M1: its resistance must be a number above 0, not -1" {make_model m -1}
expect_error "a model in a model" "rcx_model m: *: rcx_model n: is inside the block of model m" {make_model m 9 {rcx_model n {}}}
expect "nothing changed" [rcx_update] 0
make_model m 6 {catch {rcx_model n {}}}
expect "a caught error" [rcx_update] 0

# Nearby metal: so much a micron if the layer below is covered. The strap on M2,
# from x = 1 to 11, covers 5 of the 6 um of each of the first two grid cells:
# 83%, and 85% of the first with 5 um of the net `in` beside it, of which 1% is
# the net's. n1 runs over it from x = 1.5 to 12.5 on M3, 4.5 um in the first
# cell.
proc below_table {below} {
    set table "gap above below  ground beside over under"
    foreach gap {100 200 none} {
        append table "\n$gap 0 0  0.22 0 0 0\n$gap 1 0  0.22 0 0 0\n\n$gap 0 1  0.22 0 0 $below\n$gap 1 1  0.22 0 0 $below"
    }
    return $table
}
proc make_near {name below {also {}}} {
    rcx_model $name {
        rcx_units -length nm -resistance kohm -capacitance aF
        foreach layer {M1 M2 M3} {
            rcx_layer $layer -width 100 -resistance 3e-6 -table [below_table $below]
        }
        rcx_via V1 -resistance 0.004
        rcx_via V2 -resistance 0.004
        eval $also
    }
}
proc expect_c {what ground coupling} {
    expect_near "$what: ground C" [total .cap_farads n1 near] [expr {1e-3 * $ground}]
    expect_near "$what: coupling C" [total .cc_farads n1 near] [expr {1e-3 * $coupling}]
}
set strap [expr {4.5 * 0.84 + 6 * 0.83}]
make_near near 1
rcx_report_layers -model near
expect "a corner" [rcx_estimate -rc_corner near -model near] rc_corner:near
expect_c "over the strap" [expr {11 * 0.22 + $strap}] [expr {4.5 * 0.01}]
rcx_write_model near $path
source $path
expect "the same model" [rcx_update] 0
make_near near 2
rcx_update
expect_c "twice as much" [expr {11 * 0.22 + 2 * $strap}] [expr {2 * 4.5 * 0.01}]
# At a corner: by the factor, or the corner's own.
foreach {alone below block} {0.44 2 {} 0.22 3 {rcx_layer M3 -table [below_table 3]} 0.22 0 {rcx_layer M3 -table [below_table 0]}} {
    make_near near 1 "rcx_corner slow -capacitance_scale 2 [list $block]"
    rcx_update
    expect_c "at a corner, $block" [expr {11 * $alone + $below * $strap}] [expr {$below * 4.5 * 0.01}]
    rcx_write_model near $path
    source $path
    expect "the same model" [rcx_update] 0
}
make_near near 0 {rcx_corner slow {rcx_layer M3 -table [below_table 1]}}
rcx_update
expect_c "at a corner alone" [expr {11 * 0.22 + $strap}] [expr {4.5 * 0.01}]
rcx_write_model near $path
source $path
expect "the same model" [rcx_update] 0
make_near near 1
# Straps that aren't drawn, in place of the one that is.
expect "a corner" [rcx_estimate -rc_corner near -model near -power_layers {{layer:M2 1 4}}] rc_corner:near
expect_c "over straps" [expr {11 * 0.22 + 11 * 0.25}] [expr {4.5 * 0.01}]
expect "a corner" [rcx_estimate -rc_corner near -model near -power_layers {{M1 "0.5 " " 2 "}}] rc_corner:near
expect_c "over the strap" [expr {11 * 0.22 + $strap}] [expr {4.5 * 0.01}]
delete_route [get_routes VDD]
rcx_update
expect_c "over the net in" [expr {11 * 0.22}] [expr {4.5 * 0.01}]
undo
undo
rcx_update
expect_c "over the strap again" [expr {11 * 0.22 + $strap}] [expr {4.5 * 0.01}]
foreach layers {M1 {{M1 1}} {{M1 1 2 3}} {{M1 wide 2}} {{M1 1 NaN}} {"{M1 1 2}x 1 2"}} {
    expect_error $layers "rcx_estimate: -power_layers takes a list of {layer width pitch}*" {rcx_estimate -rc_corner near -model near -power_layers $layers}
}
expect_error "a power layer" "rcx_estimate: power layer M9 isn't a routing layer" {rcx_estimate -rc_corner near -model near -power_layers {{M9 1 2}}}
expect_error "a power layer" "rcx_estimate: power layer M1 needs a width above 0 and a wider pitch, not 2 and 1 um" {rcx_estimate -rc_corner near -model near -power_layers {{M1 2 1}}}
expect_error "a power layer" "rcx_estimate: power layers need a model*" {rcx_estimate -rc_corner near -power_layers {{M1 1 2}}}

# Each thing a command can get wrong, and the line it's on.
foreach {pattern command} {
    "rcx_units: -length is um or nm, not mm" {rcx_units -length mm -resistance ohm -capacitance fF}
    "rcx_units: -resistance is ohm or kohm, not Ohm" {rcx_units -length um -resistance Ohm -capacitance fF}
    "rcx_units: -capacitance is F, pF, fF or aF, not ff" {rcx_units -length um -resistance ohm -capacitance ff}
    "rcx_units: needs -capacitance" {rcx_units -length um -resistance ohm}
    "rcx_layer M1: comes after rcx_units*" {rcx_layer M1 -width 1 -resistance 1 -ground_capacitance 1 -coupling_capacitance 0}
} {
    expect_error $command "rcx_model n: line 1 of the block: $pattern" [list rcx_model n $command]
}
foreach {pattern command} {
    "rcx_units: the units are given already" {rcx_units -length um -resistance ohm -capacitance fF}
    "rcx_layer: needs the layer's name first" {rcx_layer -width 1}
    "rcx_layer M1: needs -table, or -ground_capacitance and -coupling_capacitance" {rcx_layer M1 -width 1 -resistance 1}
    "rcx_layer M1: needs -resistance" {rcx_layer M1 -width 1 -ground_capacitance 1 -coupling_capacitance 1}
    "rcx_layer M1: needs -ground_capacitance" {rcx_layer M1 -width 1 -resistance 1 -coupling_capacitance 1}
    "rcx_layer M1: needs -coupling_capacitance" {rcx_layer M1 -width 1 -resistance 1 -ground_capacitance 1}
    "rcx_layer M1: -width takes a number, got \"wide\"" {rcx_layer M1 -width wide -resistance 1 -ground_capacitance 1 -coupling_capacitance 0}
    "rcx_layer M1: -resistance takes a number, got \"NaN\"" {rcx_layer M1 -width 1 -resistance NaN -ground_capacitance 1 -coupling_capacitance 0}
    "rcx_layer M1: unknown option -height" {rcx_layer M1 -height 1}
    "rcx_layer M1: unknown option -capacitance" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1}
    "rcx_layer M1: its capacitance is 1000 fF per micron in all*check the unit" {rcx_layer M1 -width 1 -resistance 1 -ground_capacitance 400 -coupling_capacitance 600}
    "rcx_layer M1: takes -table, or -ground_capacitance and -coupling_capacitance, not both" {rcx_layer M1 -width 1 -resistance 1 -coupling_capacitance 0 -table x}
    "rcx_layer M1: needs -table" {rcx_layer M1 -width 1 -resistance 1 -table {}}
    "rcx_layer M1: the table is empty" {rcx_layer M1 -width 1 -resistance 1 -table { }}
    "rcx_layer M1: row 1 of the table: ground is a number, not x" {rcx_layer M1 -width 1 -resistance 1 -table "gap above below ground beside over under\n1 0 0 x 0 0 0"}
    "rcx_layer M1: its table has no rows for a gap of none*" {rcx_layer M1 -width 1 -resistance 1 -table "gap above below ground beside over under\n1 0 0 1 0 0 0"}
    "rcx_layer M1: its width must be a number above 0, not inf" {rcx_layer M1 -width Inf -resistance 1 -ground_capacitance 1 -coupling_capacitance 0}
    "rcx_via V1: needs -resistance" {rcx_via V1}
    "rcx_via V1: its capacitance must be a number of 0 or more, not -1" {rcx_via V1 -resistance 1 -capacitance -1}
    "rcx_corner c: its resistance scale must be a number above 0, not 0" {rcx_corner c -resistance_scale 0}
    "rcx_corner c: its resistance scale must be a number above 0, not 0" {rcx_corner c -resistance_scale 0 {}}
    "rcx_corner c: -resistance_scale needs a value" {rcx_corner c -resistance_scale}
    "rcx_corner: needs the corner's name first" {rcx_corner -resistance_scale 2 {}}
    "rcx_corner c: line 1 of the block: rcx_via V1: the model has no via V1: give it before the corner" {rcx_corner c {rcx_via V1 -resistance 2}}
} {
    expect_error $command "rcx_model n: line 3 of the block: $pattern" [list rcx_model n "
        rcx_units -length um -resistance ohm -capacitance fF
        $command"]
}
expect_error "no such model" "*there is no model n: there is m, near" {rcx_write_model n $path}

# A corner's own values: some of them, or all.
proc make_corner {also} {
    rcx_model own {
        rcx_units -length um -resistance ohm -capacitance fF
        foreach layer {M1 M2 M3 M4} {
            rcx_layer $layer -width 0.1 -resistance 2 -ground_capacitance 0.2 -coupling_capacitance 0.1
        }
        foreach cut {V1 V2 V3} { rcx_via $cut -resistance 4 -capacitance 0.05 }
        rcx_corner typ {}
        rcx_corner c -resistance_scale 2 -capacitance_scale 1.5 $also
        rcx_corner last -resistance_scale 3
    }
}
delete_rc_corner [get_rc_corners]
proc check_corner {what block ohms ground coupling} {
    make_corner $block
    rcx_estimate -rc_corner c -model own
    expect_near "$what: R" [total .res_ohms n1 c] $ohms
    expect_near "$what: ground C" [total .cap_farads n1 c] [expr {1e-3 * $ground}]
    expect_near "$what: coupling C" [total .cc_farads n1 c] [expr {1e-3 * $coupling}]
}
check_corner "no own values" {} [expr {2 * (4 * 4 + 11 * 2)}] [expr {1.5 * (4 * 0.05 + 11 * 0.2)}] [expr {1.5 * 11 * 0.1}]
check_corner "all of a layer's" {rcx_layer M3 -width 0.1 -resistance 5 -ground_capacitance 0.3 -coupling_capacitance 0} \
    [expr {2 * 4 * 4 + 11 * 5}] [expr {1.5 * 4 * 0.05 + 11 * 0.3}] 0
check_corner "a layer's R" {rcx_layer layer:M3 -resistance 5} [expr {2 * 4 * 4 + 11 * 5}] [expr {1.5 * (4 * 0.05 + 11 * 0.2)}] [expr {1.5 * 11 * 0.1}]
check_corner "a layer's coupling" {rcx_layer M3 -coupling_capacitance 0.4} [expr {2 * (4 * 4 + 11 * 2)}] [expr {1.5 * (4 * 0.05 + 11 * 0.2)}] [expr {11 * 0.4}]
check_corner "a via's R" {rcx_via V2 -resistance 5} [expr {2 * (2 * 4 + 11 * 2) + 2 * 5}] [expr {1.5 * (4 * 0.05 + 11 * 0.2)}] [expr {1.5 * 11 * 0.1}]
check_corner "a via's C" {rcx_via V2 -capacitance 0} [expr {2 * (4 * 4 + 11 * 2)}] [expr {1.5 * (2 * 0.05 + 11 * 0.2)}] [expr {1.5 * 11 * 0.1}]
rcx_report_layers -model own -model_corner c
rcx_write_model own $path
source $path
expect "the same model" [rcx_update] 0
foreach {pattern block} {
    "rcx_layer M3: -resistance takes a number, got \"x\"" {rcx_layer M3 -resistance x}
    "rcx_layer M3: needs -resistance" {rcx_layer M3 -resistance {}}
    "rcx_layer M3: its width is 0.2 um, and 0.1 um in the model" {rcx_layer M3 -width 0.2 -resistance 5}
    "rcx_layer M9: the model has no layer M9: give it before the corner" {rcx_layer M9 -resistance 5}
    "rcx_layer M3: corner c has layer M3 already" {rcx_layer M3 -resistance 5; rcx_layer M3 -resistance 6}
    "rcx_corner d: is inside the block of corner c" {rcx_corner d}
    "rcx_units: the units are given already" {rcx_units -length um -resistance ohm -capacitance fF}
    "rcx_model x: is inside the block of model own" {rcx_model x {}}
} {
    expect_error $block "rcx_model own: rcx_test.tcl line *: rcx_corner c: line 1 of the block: $pattern" {make_corner $block}
}
expect_error "a break" "rcx_model own: *: rcx_corner c: a return, break or continue ended the block early" {make_corner break}
expect "nothing changed" [rcx_update] 0
# A corner is made whole or not at all, and so may be tried again.
check_corner "a caught error in a corner" {catch {rcx_corner d}} [expr {2 * (4 * 4 + 11 * 2)}] [expr {1.5 * (4 * 0.05 + 11 * 0.2)}] [expr {1.5 * 11 * 0.1}]
rcx_model again {
    rcx_units -length um -resistance ohm -capacitance fF
    foreach layer {M1 M2 M3 M4} {
        rcx_layer $layer -width 0.1 -resistance 2 -ground_capacitance 0.2 -coupling_capacitance 0.1
    }
    foreach cut {V1 V2 V3} { rcx_via $cut -resistance 4 }
    catch {rcx_corner d {rcx_layer M3 -resistance 5; error x}}
    rcx_corner d -resistance_scale 3
}
rcx_estimate -rc_corner c -model again
expect_near "R of the second try" [total .res_ohms n1 c] [expr {3 * (4 * 4 + 11 * 2)}]

# Where an error is. Tcl has no file line for what is in a block inside another.
foreach {where text} {
    "FILE line 5: rcx_via V1: needs" "# A comment\nrcx_model n {\n    rcx_units -length um -resistance ohm -capacitance fF\n\n    rcx_via V1\n}"
    "FILE line 7: rcx_via V1: needs" "rcx_model \\\n  n \\\n  {\n    rcx_units -length um \\\n       -resistance ohm \\\n       -capacitance fF\n    rcx_via V1\n}"
    "line 3 of the block: rcx_units: needs" "set text {\n\n    rcx_units}\nrcx_model n \$text"
    "FILE line 1: rcx_via V1: needs" "rcx_model n {rcx_units -length um -resistance ohm -capacitance fF; rcx_via V1}"
    "FILE line 6: rcx_corner c: line 3 of the block: rcx_via V1: the model has no" "rcx_model n {\n    rcx_units -length um \\\n       -resistance ohm -capacitance fF\n    rcx_via V2 -resistance 1\n\n    rcx_corner c {\n        rcx_via V2 -resistance 2\n        rcx_via V1\n    }\n}"
} {
    set file [open $path w]
    puts $file $text
    close $file
    expect_error $text "rcx_model n: [string map [list FILE [file tail $path]] $where] *" {source $path}
}
# Called by something that isn't a script.
after 0 [list rcx_model n "\nrcx_via V1"]
proc bgerror {message} { set ::background $message }
vwait background
expect "from the event loop" $background "rcx_model n: line 2 of the block: rcx_via V1: needs -resistance"
file delete $path

# Where a model is from stays with it: the comment right above it in its file.
proc text_of {path} {
    set file [open $path]
    set text [read $file]
    close $file
    return $text
}
proc write_text {path text} {
    set file [open $path w]
    puts -nonewline $file $text
    close $file
}
# What rcx_write_model writes of a model, but for its first line.
proc written {name path} {
    rcx_write_model $name $path
    set text [text_of $path]
    file delete $path
    expect "the first line" [regsub {^# RC model (.*), written by rcx on \d{4}-\d\d-\d\d at \d\d:\d\d\n.*} $text {\1}] $name
    return [string range $text [string first "\n" $text]+1 end]
}
set block "rcx_model noted {
    rcx_units -length um -resistance ohm -capacitance fF
    rcx_layer M1 -width 0.1 -resistance 2 -ground_capacitance 0.1 -coupling_capacitance 0
    rcx_layer M2 -width 0.1 -resistance 2 -ground_capacitance 0.1 -coupling_capacitance 0
    rcx_via V1 -resistance 5 -capacitance 0
}
"
foreach {what above kept} {
    "nothing" "" ""
    "a comment" "# From a file\n#   and\n#another\n#\n" "# From a file\n#   and\n# another\n# \n\n"
    "lines between" "# Not this\n\nset x 1\n# This\n\n\n" "# This\n\n"
    "its own first line" "# RC model old, written by rcx on 2026-01-01 at 10:00\n# This\n" "# This\n\n"
    "only that" "# RC model old, written by rcx on 2026-01-01 at 10:00\n" ""
} {
    write_text $path $above$block
    source $path
    expect "the comment: $what" [written noted $path] $kept$block
}
rcx_model noted {
    # A comment in the block, or above it in a script like this one, but not where the command isn't in a file.
    rcx_units -length um -resistance ohm -capacitance fF
    foreach layer {M1 M2} { rcx_layer $layer -width 0.1 -resistance 2 -ground_capacitance 0.1 -coupling_capacitance 0 }
    rcx_via V1 -resistance 5
}
expect "none" [written noted $path] $block
eval "# From a string\n$block"
expect "none" [written noted $path] $block

# Route factors.
delete_rc_corner [get_rc_corners]
proc make_factors {also} {
    rcx_model made "
        rcx_units -length um -resistance ohm -capacitance fF
        foreach layer {M1 M2 M3 M4} { rcx_layer \$layer -width 0.1 -resistance 2 -ground_capacitance 0.1 -coupling_capacitance 0.05 }
        foreach cut {V1 V2 V3} { rcx_via \$cut -resistance 5 -capacitance 0.01 }
        $also"
}
foreach {pattern factors} {
    "rcx_route_factors: needs the layer or via's name first" {rcx_route_factors}
    "rcx_route_factors M9: the model has no layer or via M9: give it first" {rcx_route_factors M9 -resistance 2}
    "rcx_route_factors M3: -resistance takes a number, got \"x\"" {rcx_route_factors M3 -resistance x}
    "rcx_route_factors M3: its resistance factor must be *" {rcx_route_factors M3 -resistance 0}
    "rcx_route_factors M3: unknown option -x" {rcx_route_factors M3 -x 0}
    "rcx_route_factors M3: the model has route factors for M3 already" {rcx_route_factors M3; rcx_route_factors M3 -global_routes; rcx_route_factors M3}
    "rcx_route_factors M3: the model has route factors for M3, for global routes, already" {rcx_route_factors M3 -global_routes; rcx_route_factors M3 -resistance 2 -global_routes}
    "rcx_route_factors M3: -resistance takes a number, got \"-global_routes\"" {rcx_route_factors M3 -resistance -global_routes}
    "rcx_route_factors V1: a via has no coupling capacitance*" {rcx_route_factors V1 -coupling_capacitance 2}
    "rcx_corner c: line 1 of the block: rcx_route_factors M3: comes in the model's block*" {rcx_corner c {rcx_route_factors M3}}
} {
    expect_error $factors "rcx_model made: *$pattern" {make_factors $factors}
}
make_factors {}
rcx_estimate -rc_corner own -model made
set ohms [total .res_ohms n1 own]
set ground [total .cap_farads n1 own]
set coupling [total .cc_farads n1 own]
# n1 is 11 um on M3, with two each of V1 and V2.
expect_near "R" $ohms [expr {2 * 11 + 4 * 5}]
make_factors {rcx_route_factors layer:M3 -resistance 1.5 -ground_capacitance 0.5 -coupling_capacitance 3; rcx_route_factors V2 -resistance 2}
rcx_update
expect_near "R with factors" [total .res_ohms n1 own] [expr {1.5 * 2 * 11 + 2 * 5 + 2 * 2 * 5}]
expect_near "ground with factors" [total .cap_farads n1 own] [expr {1e-3 * (0.5 * 0.1 * 11 + 4 * 0.01)}]
expect_near "coupling with factors" [total .cc_farads n1 own] [expr {1e-3 * 3 * 0.05 * 11}]
rcx_report_layers -model made

# Global routes. n1's goes 5 um on M1, 2 up on M2, 6 on M3 and 2 down to u2/A on
# M2 again: 15 um and four vias.
proc expect_message {what pattern} {
    if {![string match $pattern [rcx_last_messages_cmd]]} {
        error "$what: expected a message matching \"$pattern\", got \"[rcx_last_messages_cmd]\""
    }
}
set route [create_global_route -layout [get_layouts -of design:tiny] -net net:n1 -source my_router -layers {layer:M1 layer:M2 layer:M3} \
    -wire_layer {0 1 2 1} -wire_x1 {1.5 6.5 6.5 12.5} -wire_y1 {1 1 3 3} -wire_x2 {6.5 6.5 12.5 12.5} -wire_y2 {1 3 3 1} \
    -via_x {6.5 6.5 12.5} -via_y {1 3 3} -via_from {0 1 1} -via_to {1 2 2}]
expect "a net's global route is made" [rcx_update] 1
expect_message "its report" "rcx: *rcx: 1 net(s) with their global route's wires, and 3 that have none with a tree\n*rcx: model made has no route factors for global routes: 1 is used for them\n*"
expect_near "R of a global route" [total .res_ohms n1 own] [expr {2 * 15 + 4 * 5}]
expect_near "ground of a global route" [total .cap_farads n1 own] [expr {1e-3 * (0.1 * 15 + 4 * 0.01)}]
make_factors {rcx_route_factors M3 -resistance 1.5; rcx_route_factors layer:M3 -global_routes -resistance 2 -coupling_capacitance 3; rcx_route_factors V1 -resistance 3 -global_routes}
rcx_update
expect "no message about factors" [string match "*has no route factors*" [rcx_last_messages_cmd]] 0
expect_near "R with their factors" [total .res_ohms n1 own] [expr {2 * (9 + 2 * 6) + 5 * (2 + 2 * 3)}]
expect_near "coupling with their factors" [total .cc_farads n1 own] [expr {1e-3 * 0.05 * (9 + 3 * 6)}]
rcx_write_model made $path
source $path
file delete $path
expect "the same model" [rcx_update] 0
update_global_route $route -wire_width {0.2 0.1 0.1 0.1}
expect "a width" [rcx_update] 1
expect_near "R of a wider wire" [total .res_ohms n1 own] [expr {2 * (2.5 + 4 + 2 * 6) + 5 * (2 + 2 * 3)}]
expect "ignored" [rcx_estimate -rc_corner own -model made -ignore_global_routes] rc_corner:own
expect_near "R of a tree" [total .res_ohms n1 own] [expr {1.5 * 2 * 11 + 4 * 5}]
update_global_route $route -via_from {0 0 1}
expect "still ignored" [rcx_update] 0
update_global_route $route -via_x {6.5 7.5 12.5}
expect_error "a broken route" "rcx_estimate: the global route of net n1 can't be used: *" {rcx_estimate -rc_corner own -model made}
delete_global_route $route
make_factors {}
rcx_estimate -rc_corner own -model made

# Fitted to a finished design. This one's SPEF is its estimate without factors,
# with more R and less C. An estimate's coupling isn't to any net that is known,
# so SPEF has it to ground.
make_factors {}
rcx_update
set folder [file rootname $path]_routed
file mkdir $folder
write_spef -rc_corner rc_corner:own $folder/tiny.spef
expect_error "no file" "rcx_write_routed_nets: takes a file, then options*" {rcx_write_routed_nets}
expect_error "no file" "rcx_write_routed_nets: takes a file, then options*" {rcx_write_routed_nets -model made}
expect_error "no model" "rcx_write_routed_nets: needs -model" {rcx_write_routed_nets $folder/tiny.nets}
expect_error "no SPEF" "rcx_write_routed_nets: no net has an extractor's R and C at RC corner own*" {rcx_write_routed_nets $folder/tiny.nets -model made}
read_spef -rc_corner typ -scale_res 1.3 -scale_cap 0.8 $folder/tiny.spef
expect_error "which corner" "rcx_write_routed_nets: there are several RC corners*" {rcx_write_routed_nets $folder/tiny.nets -model made}
expect_error "no coupling" "rcx_write_routed_nets: no net has any coupling to another at RC corner typ*" {rcx_write_routed_nets $folder/tiny.nets -model made -rc_corner typ}
set ground [expr {$ground + $coupling}]
rcx_model made {
    rcx_units -length um -resistance ohm -capacitance fF
    foreach layer {M1 M2 M3 M4} { rcx_layer $layer -width 0.1 -resistance 2 -ground_capacitance 0.15 -coupling_capacitance 0 }
    foreach cut {V1 V2 V3} { rcx_via $cut -resistance 5 -capacitance 0.01 }
}
rcx_update
expect_near "all to ground" [total .cap_farads n1 own] $ground
expect_error "no folder" "rcx_write_routed_nets: can't write $folder/none/tiny.nets" {rcx_write_routed_nets $folder/none/tiny.nets -model made -rc_corner typ}
expect "the file" [rcx_write_routed_nets $folder/tiny.nets -model made -rc_corner rc_corner:typ] $folder/tiny.nets
file copy $folder/tiny.nets $folder/again.nets
expect_error "no designs" "rcx_fit_route_factors: needs -designs*" {rcx_fit_route_factors made}
expect_error "no name" "rcx_fit_route_factors: takes a model's name*" {rcx_fit_route_factors -designs $folder/tiny.nets}
expect_error "no such model" "rcx_fit_route_factors: there is no model none*" {rcx_fit_route_factors none -designs $folder/tiny.nets}
expect_error "no such file" "rcx_fit_route_factors: can't read $folder/none.nets" {rcx_fit_route_factors made -designs $folder/none.nets}
expect_error "no folder" "rcx_fit_route_factors: can't write $folder/none/report.txt" {rcx_fit_route_factors made -designs $folder/tiny.nets -report $folder/none/report.txt}
expect "no factors yet" [rcx_update] 0
expect "the model" [rcx_fit_route_factors made -designs $folder/tiny.nets -check $folder/again.nets -report $folder/report.txt] made
expect "every net" [rcx_update] 4
expect "R is fitted" [expr {abs([total .res_ohms n1 own] / $ohms - 1.3) < 0.02}] 1
# And to one with global routes, whose factors are apart.
set route [create_global_route -layout [get_layouts -of design:tiny] -net net:n1 -source my_router -layers {layer:M3} \
    -wire_layer 0 -wire_x1 1.5 -wire_y1 1 -wire_x2 12.5 -wire_y2 1]
rcx_write_routed_nets $folder/global.nets -model made -rc_corner typ
expect_message "the file" "rcx: design tiny: 1 net with a global route and an extractor's R and C, from 1 file\nrcx: 3 nets left out: no global route\n"
rcx_write_routed_nets $folder/trees.nets -ignore_global_routes -model made -rc_corner typ
expect "as without any" [text_of $folder/trees.nets] [text_of $folder/tiny.nets]
expect_error "both" "rcx_fit_route_factors: $folder/global.nets was written with global routes, and $folder/tiny.nets without*" {rcx_fit_route_factors made -designs [list $folder/tiny.nets $folder/global.nets]}
rcx_fit_route_factors made -designs $folder/global.nets
expect_message "the factors" "rcx: route factors of model made for global routes\n*rcx error report: estimates from global routes\n*"
delete_global_route $route
expect "those for trees are as they were" [rcx_update] 0
expect "ground is fitted" [expr {abs([total .cap_farads n1 own] / $ground - 0.8) < 0.02}] 1
set text [written made $path]
foreach pattern [list "# Route factors, from finished designs:\n#   tiny  $folder/tiny.spef  *sha256 *\n# Kept out of the fits, for checking:\n#   tiny  *\n\nrcx_model made *" \
    "*\n    rcx_route_factors M3 -resistance 1.* -ground_capacitance 0.* -coupling_capacitance 1\n    rcx_route_factors V1 -resistance *"] {
    expect "the file: $pattern" [string match $pattern $text] 1
}
# What is printed ends with the report, which has none of the names above it.
expect "fitted" [rcx_fit_route_factors_cmd made $folder/tiny.nets $folder/again.nets ""] 0
set report [text_of $folder/report.txt]
expect "the report is printed too" [string range [rcx_last_messages_cmd] end-[expr {[string length $report] - 1}] end] $report
foreach pattern {"rcx: route factors of model made\n*\nM3  *" "*rcx: below, layer 1 is M2, layer 2 is M3\n*" "*rcx: design 2 is tiny, from *again.nets\n\nrcx error report*"} {
    expect "printed: $pattern" [string match $pattern [rcx_last_messages_cmd]] 1
}
foreach name [list tiny M3 V1 made typ [pid]] {
    expect "$name in the report" [string first $name $report] -1
}
# The model has changed since.
rcx_model made {
    rcx_units -length um -resistance ohm -capacitance fF
    foreach layer {M1 M2 M3 M4} { rcx_layer $layer -width 0.1 -resistance 2.5 -ground_capacitance 0.1 -coupling_capacitance 0.05 }
    foreach cut {V1 V2 V3} { rcx_via $cut -resistance 5 -capacitance 0.01 }
}
expect_error "other values" "rcx_fit_route_factors: $folder/tiny.nets was written with other values than model made has now*" {rcx_fit_route_factors made -designs $folder/tiny.nets}
file delete -force $folder

# Test layouts. The LEF has no vias, which they need.
set folder [file rootname $path]_layouts
expect_error "no vias" "rcx_write_test_layout: there is no via between layers M1 and M2 to draw*" {rcx_write_test_layout tiles -directory $folder}
expect "nothing written" [file exists $folder] 0
set vias [file rootname $path]_vias.lef
set file [open $vias w]
puts $file "VERSION 5.8 ;"
foreach {via layers} {VIA1 {M1 V1 M2} VIA2 {M2 V2 M3}} {
    puts $file "VIA $via DEFAULT"
    foreach layer $layers {
        puts $file "  LAYER $layer ; RECT -0.05 -0.05 0.05 0.05 ;"
    }
    puts $file "END $via"
}
puts $file "END LIBRARY"
close $file
read_lef -library cells $vias
file delete $vias
create_non_default_rule -technology [get_technologies] -name wide
create_non_default_rule_layer -non_default_rule non_default_rule:wide -layer_name M2 -width 0.2 -spacing 0.2
expect_error "no name" "rcx_write_test_layout: takes a name, then options*" {rcx_write_test_layout}
expect_error "no name" "rcx_write_test_layout: takes a name, then options*" {rcx_write_test_layout -directory $folder}
expect_error "a value" "rcx_write_test_layout: takes a name, then options*" {rcx_write_test_layout tiles -directory}
expect_error "an option" "rcx_write_test_layout: unknown option -x" {rcx_write_test_layout tiles -x 1}
expect_error "a name" "rcx_write_test_layout: \"a b\" can't be a design's name*" {rcx_write_test_layout "a b"}
expect_error "a layer" "rcx_write_test_layout: M9 isn't a routing layer" {rcx_write_test_layout tiles -directory $folder -max_layer M9}
expect_error "a rule" "rcx_write_test_layout: the technology has no non-default rule a b" {rcx_write_test_layout tiles -directory $folder -rules {wide {a b}}}

# What a P&R tool or an extractor would read: the netlist and the layout match.
set designs [get_designs]
set files [rcx_write_test_layout tiles -directory $folder -min_layer layer:M1 -max_layer layer:M2 -rules non_default_rule:wide]
expect "the files" $files [list $folder/tiles.def $folder/tiles.v $folder/tiles.tiles]
expect "no change to the database" [get_designs] $designs
lassign $files def verilog list
read_verilog -netlist -library tiles $verilog
read_def -library tiles $def
link
current_schematic [get_schematics -of design:tiles]
current_layout [get_layouts -of design:tiles]
set routes 0
foreach route [get_routes] {
    set name [get_properties $route .name]
    if {$name eq "VSS"} {
        continue
    }
    expect "the net of $name" [get_properties $route .net] net:$name
    incr routes
}
# Apart from those that the netlist has for its ports.
expect "every net" $routes [expr {[llength [get_nets]] - [llength [get_ports]]}]
set file [open $list]
set lines [split [read $file] "\n"]
close $file
expect "wide wires" [expr {[llength [lsearch -all -regexp $lines {^tile_\d+ +- +M2 +0.2 }]] > 0}] 1

# Read back, as if extracted: 2 ohm a micron, and 0.1 fF to ground and 0.05 to
# each wire beside, or this times as much. The check called length has more.
proc extract {path lines times more} {
    set file [open $path w]
    puts $file "*SPEF \"IEEE 1481-1998\"\n*DESIGN \"tiles\"\n*PROGRAM \"Tests\"\n*VERSION \"1\"\n*DIVIDER /\n*DELIMITER :\n*BUS_DELIMITER \[ \]"
    puts $file "*T_UNIT 1 NS\n*C_UNIT 1 FF\n*R_UNIT 1 OHM\n*L_UNIT 1 HENRY\n"
    foreach line $lines {
        if {[string match tile_* $line]} {
            lassign $line net check layer width length left right
            set ground [expr {0.1 * $length * $times * ($check eq "length" ? $more : 1.0)}]
            set ohms [expr {2.0 * $length * $times}]
            set beside [expr {0.05 * $length * $times}]
        } elseif {[string match chain_* $line]} {
            lassign $line net lower cut upper via vias lower_length upper_length
            set ground [expr {(0.1 * ($lower_length + $upper_length) + 0.02 * $vias) * $times}]
            set ohms [expr {(2.0 * ($lower_length + $upper_length) + 5.0 * $vias) * $times}]
            lassign {none none} left right
        } else {
            continue
        }
        set caps "1 ${net}_a $ground\n"
        foreach side {left right} gap [list $left $right] {
            if {$gap ne "none"} {
                append caps "[expr {$side eq "left" ? 2 : 3}] ${net}_a ${net}_${side}_a $beside\n"
                puts $file "*D_NET ${net}_$side $beside\n*CONN\n*P ${net}_${side}_a I\n*CAP\n1 ${net}_${side}_a ${net}_a $beside\n*END\n"
            }
        }
        puts $file "*D_NET $net $ground\n*CONN\n*P ${net}_a I\n*P ${net}_b O\n*CAP\n$caps*RES\n1 ${net}_a ${net}_b $ohms\n*END\n"
    }
    close $file
}
set typ $folder/typ.spef
set slow $folder/slow.spef
extract $typ $lines 1.0 1.01
extract $slow $lines 1.5 1.1
expect_error "no list" "rcx_read_test_layout: takes a model's name and a test layout's list*" {rcx_read_test_layout read}
expect_error "no list" "rcx_read_test_layout: takes a model's name and a test layout's list*" {rcx_read_test_layout read -spef $typ}
expect_error "a value" "rcx_read_test_layout: takes a model's name and a test layout's list*" {rcx_read_test_layout read $list -spef}
expect_error "no SPEF" "rcx_read_test_layout: needs -spef, with one file, or a list of corners*" {rcx_read_test_layout read $list}
expect_error "a corner alone" "rcx_read_test_layout: needs -spef, with one file, or a list of corners*" {rcx_read_test_layout read $list -spef [list typ $typ slow]}
expect_error "not a list" "rcx_read_test_layout: needs -spef, with one file, or a list of corners*" {rcx_read_test_layout read $list -spef "\{"}
expect_error "an option" "rcx_read_test_layout: unknown option -x" {rcx_read_test_layout read $list -x 1}
expect_error "a limit" "rcx_read_test_layout: -limit takes a percentage of 0 or more, got \"-1\"" {rcx_read_test_layout read $list -spef $typ -limit -1}
expect_error "a limit" "rcx_read_test_layout: -limit takes a percentage of 0 or more, got \"few\"" {rcx_read_test_layout read $list -spef $typ -limit few}
expect_error "a corner twice" "rcx_read_test_layout: corner typ is given twice" {rcx_read_test_layout read $list -spef [list typ $typ typ $slow]}
expect_error "no such list" "rcx_read_test_layout: can't read $folder/none.tiles" {rcx_read_test_layout read $folder/none.tiles -spef $typ}
expect_error "no such SPEF" "rcx_read_test_layout: *$folder/none.spef*" {rcx_read_test_layout read $list -spef $folder/none.spef}
expect_error "no model from any of them" "*there is no model read: there is *" {rcx_write_model read $path}
expect "its name" [rcx_read_test_layout read $list -spef [list typ $typ rc_corner:slow $slow]] read
# What it prints, by the C++ below the command.
rcx_write_test_layout one -directory $folder -min_layer M2 -max_layer M2
set file [open $folder/one.tiles]
extract $folder/one.spef [split [read $file] "\n"] 1.0 1.0
close $file
expect_error "one layer" "rcx_read_test_layout: the model can't be used: it has fewer than two layers" {rcx_read_test_layout one $folder/one.tiles -spef $folder/one.spef}
expect "read" [rcx_read_test_layout_cmd read $list "typ\n$typ\nslow\n$slow" 0.02 ""] 0
foreach pattern {
    "rcx: model read: 2 layers and 1 cut layer at 2 corners, from *"
    "*\nrcx: * wires of rules' widths left out: *"
    "*\nHow far the model is from what was extracted, in %, at the worst corner:\n * M1 * M2 \nnext_gap * +0.0 * +0.0 *"
    "*\nlength * -4.8\\**\n\\* are more than 2% off: TEST_LAYOUTS.md*"
} {
    expect "the checks: $pattern" [string match $pattern [rcx_last_messages_cmd]] 1
}
expect "read" [rcx_read_test_layout_cmd read $list "\n$typ" 0.02 ""] 0
expect "nothing to mark" [string first * [rcx_last_messages_cmd]] -1
expect_error "no folder" "rcx_read_test_layout: can't write $folder/none/report.txt" {rcx_read_test_layout read $list -spef $typ -report $folder/none/report.txt}
rcx_read_test_layout read $list -spef [list typ $typ slow $slow] -limit 3 -report $folder/report.txt
set report [text_of $folder/report.txt]
expect "both corners" [string match "rcx error report*\nCorner 1\n * layer 1 * layer 2 \n*\nlength * -0.5 *\nCorner 2\n*\nlength * -4.8\\**\n\\* are more than 3% off*" $report] 1
foreach name {M1 typ slow read tiles} {
    expect "$name in the report" [string first $name $report] -1
}
rcx_read_test_layout read $list -spef [list typ $typ slow $slow] -limit 20
rcx_write_model read $path
set file [open $path]
set text [read $file]
close $file
foreach pattern [list "# RC model read, written by rcx on 2*\n# Layers and vias, from the test layout $list:\n#   typ   $typ  *sha256 *\n#   slow  $slow *\n# Extractor, *Tests 1\n\nrcx_model read *" \
    "*rcx_layer M2 -width 0.1 -resistance 2 -table*rcx_via V1 -resistance 5 -capacitance 0.02\n*" "*rcx_corner slow *rcx_layer M1 -width 0.1 -resistance 3 -table*rcx_via V1 -resistance 7.5 -capacitance 0.03\n*"] {
    expect "the file: $pattern" [string match $pattern $text] 1
}
source $path
rcx_write_model read $path
set again [text_of $path]
file delete $path
# But for the time in its first line, which is when it was written.
expect "the same file" [string range $again [string first "\n" $again] end] [string range $text [string first "\n" $text] end]
file delete -force $folder

foreach command {rcx_estimate rcx_update rcx_report_layers rcx_model rcx_units rcx_layer rcx_via rcx_route_factors rcx_corner rcx_write_model rcx_write_test_layout rcx_read_test_layout rcx_write_routed_nets rcx_fit_route_factors} {
    if {![string match "$command *" [$command -help]]} {
        error "$command -help: [$command -help]"
    }
    help $command
}
