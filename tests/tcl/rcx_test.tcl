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
foreach command {{rcx_units -length um -resistance ohm -capacitance fF} {rcx_layer M1 -width 1 -resistance 1 -capacitance 1} {rcx_via V1 -resistance 1} {rcx_corner c}} {
    expect_error "$command outside a block" "*[lindex $command 0]*: only works in an rcx_model block" $command
}
expect_error "no block" "rcx_model: takes a name and a block*" {rcx_model m}
expect_error "no name" "*a model needs a name" {rcx_model {} {}}
expect_error "an empty block" "rcx_model m: it has fewer than two layers" {rcx_model m {}}

# Any Tcl works in the block, which runs where rcx_model is called.
proc make_model {name ohms {also {}}} {
    rcx_model $name {
        rcx_units -length nm -resistance kohm -capacitance aF
        # Twice the LEF's capacitance: 220 aF a micron.
        for {set i 1} {$i <= 4} {incr i} {
            rcx_layer M$i -width 100 -resistance [expr {$ohms * 1e-6}] -capacitance 0.22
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
    return [expr [join [get_properties [network $net $corner] $property] +]]
}
# n1 is 11 um on M3: two vias and a wire, and two vias down again.
expect_near "R at fast" [total .res_ohms n1 fast] [expr {4 * 4 + 11 * 3}]
expect_near "R at slow" [total .res_ohms n1 late] [expr {1.5 * (4 * 4 + 11 * 3)}]
expect_near "C at fast" [total .cap_farads n1 fast] [expr {0.5e-3 * (4 * 0.05 + 11 * 0.22)}]
expect_near "C at slow" [total .cap_farads n1 late] [expr {1e-3 * (4 * 0.05 + 11 * 0.22)}]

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

# Nearby metal: 1 fF a micron if the layer below is covered. The strap on M2,
# from x = 1 to 11, covers 5 of the 6 um of each of the first two grid cells:
# 83%, and 85% of the first with 5 um of the net `in` beside it. n1 runs over
# it from x = 1.5 to 12.5 on M3, 4.5 um in the first cell.
proc make_near {name below} {
    rcx_model $name {
        rcx_units -length nm -resistance kohm -capacitance aF
        foreach layer {M1 M2 M3} {
            rcx_layer $layer -width 100 -resistance 3e-6 -capacitance 0.22 -below_capacitance $below
        }
        rcx_via V1 -resistance 0.004
        rcx_via V2 -resistance 0.004
    }
}
make_near near 1
rcx_report_layers -model near
expect "a corner" [rcx_estimate -rc_corner near -model near] rc_corner:near
expect_near "C over the strap" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 4.5 * 0.85 + 6 * 0.83)}]
rcx_write_model near $path
source $path
expect "the same model" [rcx_update] 0
make_near near 2
rcx_update
expect_near "C over the strap" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 2 * (4.5 * 0.85 + 6 * 0.83))}]
make_near near 1
# Straps that aren't drawn, in place of the one that is.
expect "a corner" [rcx_estimate -rc_corner near -model near -power_layers {{layer:M2 1 4}}] rc_corner:near
expect_near "C over straps" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 4.5 * 0.26 + 6.5 * 0.25)}]
expect "a corner" [rcx_estimate -rc_corner near -model near -power_layers {{M1 "0.5 " " 2 "}}] rc_corner:near
expect_near "C over the strap" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 4.5 * 0.85 + 6 * 0.83)}]
delete_route [get_routes VDD]
rcx_update
expect_near "C over the net in" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 4.5 * 0.01)}]
undo
undo
rcx_update
expect_near "C over the strap again" [total .cap_farads n1 near] [expr {1e-3 * (11 * 0.22 + 4.5 * 0.85 + 6 * 0.83)}]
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
    "rcx_layer M1: comes after rcx_units*" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1}
} {
    expect_error $command "rcx_model n: line 1 of the block: $pattern" [list rcx_model n $command]
}
foreach {pattern command} {
    "rcx_units: the units are given already" {rcx_units -length um -resistance ohm -capacitance fF}
    "rcx_layer: needs the layer's name first" {rcx_layer -width 1}
    "rcx_layer M1: needs -capacitance" {rcx_layer M1 -width 1 -resistance 1}
    "rcx_layer M1: -width takes a number, got \"wide\"" {rcx_layer M1 -width wide -resistance 1 -capacitance 1}
    "rcx_layer M1: -resistance takes a number, got \"NaN\"" {rcx_layer M1 -width 1 -resistance NaN -capacitance 1}
    "rcx_layer M1: unknown option -height" {rcx_layer M1 -height 1}
    "rcx_layer M1: its capacitance is 1000 fF per micron*check the unit" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1000}
    "rcx_layer M1: what metal above it adds must be a number of 0 or more, not -1" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1 -above_capacitance -1}
    "rcx_layer M1: -beside_capacitance takes a number, got \"x\"" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1 -beside_capacitance x}
    "rcx_layer M1: its capacitance is 11 fF per micron*check the unit" {rcx_layer M1 -width 1 -resistance 1 -capacitance 1 -beside_capacitance 10}
    "rcx_layer M1: its width must be a number above 0, not inf" {rcx_layer M1 -width Inf -resistance 1 -capacitance 1}
    "rcx_via V1: needs -resistance" {rcx_via V1}
    "rcx_via V1: its capacitance must be a number of 0 or more, not -1" {rcx_via V1 -resistance 1 -capacitance -1}
    "rcx_corner c: its resistance scale must be a number above 0, not 0" {rcx_corner c -resistance_scale 0}
} {
    expect_error $command "rcx_model n: line 3 of the block: $pattern" [list rcx_model n "
        rcx_units -length um -resistance ohm -capacitance fF
        $command"]
}
expect_error "no such model" "*there is no model n: there is m, near" {rcx_write_model n $path}
foreach {line text} {
    5 "# A comment\nrcx_model n {\n    rcx_units -length um -resistance ohm -capacitance fF\n\n    rcx_via V1\n}"
    7 "rcx_model \\\n  n \\\n  {\n    rcx_units -length um \\\n       -resistance ohm \\\n       -capacitance fF\n    rcx_via V1\n}"
    3 "set text {\n\n    rcx_units}\nrcx_model n \$text"
    1 "rcx_model n {rcx_units -length um -resistance ohm -capacitance fF; rcx_via V1}"
} {
    set file [open $path w]
    puts $file $text
    close $file
    set where [expr {$line == 3 ? "line 3 of the block: rcx_units: needs" : "[file tail $path] line $line: rcx_via V1: needs"}]
    expect_error $text "rcx_model n: $where -*" {source $path}
}
# Called by something that isn't a script.
after 0 [list rcx_model n "\nrcx_via V1"]
proc bgerror {message} { set ::background $message }
vwait background
expect "from the event loop" $background "rcx_model n: line 2 of the block: rcx_via V1: needs -resistance"
file delete $path

foreach command {rcx_estimate rcx_update rcx_report_layers rcx_model rcx_units rcx_layer rcx_via rcx_corner rcx_write_model} {
    if {![string match "$command *" [$command -help]]} {
        error "$command -help: [$command -help]"
    }
    help $command
}
