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

foreach command {rcx_estimate rcx_update rcx_report_layers} {
    if {![string match "$command *" [$command -help]]} {
        error "$command -help: [$command -help]"
    }
    help $command
}
