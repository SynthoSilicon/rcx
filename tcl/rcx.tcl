# rcx's user-facing commands: each parses its flags, calls the SWIG function,
# raises its error, prints what it says and registers its help.

namespace eval rcx {
    # The flags that choose layers, and their defaults: rcx::Options.
    variable layer_defaults {-min_layer {} -max_layer {} -pair_lengths {15 120}}
}

# Reads `args` over `defaults`, a list of flags and values. A flag in `switches`
# takes no value and is 1 when given.
proc rcx::_options {command arguments defaults {switches {}}} {
    set options $defaults
    foreach switch $switches {
        dict set options $switch 0
    }
    for {set i 0} {$i < [llength $arguments]} {incr i} {
        set flag [lindex $arguments $i]
        if {$flag in $switches} {
            dict set options $flag 1
        } elseif {![dict exists $defaults $flag]} {
            error "$command: unknown option $flag"
        } elseif {[incr i] >= [llength $arguments]} {
            error "$command: $flag needs a value"
        } else {
            dict set options $flag [lindex $arguments $i]
        }
    }
    return $options
}

# The lengths as rcx's C++ reads them.
proc rcx::_lengths {command lengths} {
    foreach length $lengths {
        if {![string is double -strict $length]} {
            error "$command: -pair_lengths takes a list of lengths in microns, got \"$length\""
        }
    }
    return [join $lengths " "]
}

# A layer or RC corner by its name or its token.
proc rcx::_name {kind value} {
    if {[string match "$kind:*" $value]} {
        return [string range $value [string length "$kind:"] end]
    }
    return $value
}

# Raises the error a SWIG command recorded, or prints what it has to say.
proc rcx::_finish {command status} {
    if {$status != 0} {
        error "$command: [rcx_last_error_cmd]"
    }
    puts -nonewline [rcx_last_messages_cmd]
}

proc rcx_estimate {args} {
    set usage "rcx_estimate \[-help\] \[-rc_corner name\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] \[-max_segment um\] \[-replace\]"
    if {[lsearch -exact $args "-help"] >= 0} {
        return "$usage - Estimates the RC of every net of the current layout"
    }
    set options [rcx::_options rcx_estimate $args [concat {-rc_corner {} -max_segment 50} $rcx::layer_defaults] {-replace}]
    dict with options {}
    if {![string is double -strict ${-max_segment}]} {
        error "rcx_estimate: -max_segment takes a length in microns, got \"${-max_segment}\""
    }
    rcx::_finish rcx_estimate [rcx_estimate_cmd [rcx::_name rc_corner ${-rc_corner}] [rcx::_name layer ${-min_layer}] \
        [rcx::_name layer ${-max_layer}] [rcx::_lengths rcx_estimate ${-pair_lengths}] ${-max_segment} ${-replace}]
    return [rcx_last_result_cmd]
}
register_command_help rcx_estimate \
    "rcx_estimate \[-help\] \[-rc_corner name\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] \[-max_segment um\] \[-replace\]" \
    "Estimates the RC of every signal net of the current layout, or the only one, from where its cells are placed, before routing: a short wire tree over the net's pins, with the resistance and capacitance the LEF gives its layers and vias. Writes a net_parasitics object for each net at an RC corner, which a timer such as sta reads, and returns the corner's token. One undo step. Nets that already have the right RC are left alone, as are nets whose RC came from something else, such as SPEF. rcx_update brings it up to date after an edit. Docs: ESTIMATES.md." \
    {
        {-rc_corner {type str required 0 description {The RC corner to write to, by name or token, made if there is none (default: the only one, or a new one called rcx)}}}
        {-min_layer {type str required 0 description {The lowest routing layer to put wires on (default: the second)}}}
        {-max_layer {type str required 0 description {The highest routing layer to put wires on (default: the third from the top, as the top two are taken to be for power, or the top one of four or fewer)}}}
        {-pair_lengths {type str required 0 description {Wires go on pairs of layers, one horizontal and one vertical. A branch of a net's tree this long, in microns, or longer goes on the next pair up: a rising list, one length for each pair after the first (default {15 120})}}}
        {-max_segment {type double required 0 description {Split wires into resistors no longer than this, in microns, 1 or more (default 50)}}}
        {-replace {type flag required 0 description {Also replace RC that came from something else, such as SPEF}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_update {args} {
    if {[lsearch -exact $args "-help"] >= 0} {
        return "rcx_update \[-help\] - Brings the RC estimates up to date after edits"
    }
    rcx::_options rcx_update $args {}
    rcx::_finish rcx_update [rcx_update_cmd]
    return [rcx_last_result_cmd]
}
register_command_help rcx_update \
    "rcx_update \[-help\]" \
    "Brings every estimate made with rcx_estimate in this session up to date, with the options it was made with. Only the nets that an edit reached are estimated again: those with a cell that moved, was swapped or was reconnected. The result is the same as running rcx_estimate again. One undo step. Returns how many nets' RC changed." \
    {
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_report_layers {args} {
    if {[lsearch -exact $args "-help"] >= 0} {
        return "rcx_report_layers \[-help\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] - Prints the R and C of the layers rcx_estimate uses"
    }
    set options [rcx::_options rcx_report_layers $args $rcx::layer_defaults]
    dict with options {}
    rcx::_finish rcx_report_layers [rcx_report_layers_cmd [rcx::_name layer ${-min_layer}] [rcx::_name layer ${-max_layer}] \
        [rcx::_lengths rcx_report_layers ${-pair_lengths}]]
    return
}
register_command_help rcx_report_layers \
    "rcx_report_layers \[-help\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\]" \
    "Prints each routing layer's width, resistance and capacitance per micron at that width, the resistance of a via to the layer above, and the lengths of the branches that rcx_estimate, given the same options, puts on it." \
    {
        {-min_layer {type str required 0 description {As for rcx_estimate}}}
        {-max_layer {type str required 0 description {As for rcx_estimate}}}
        {-pair_lengths {type str required 0 description {As for rcx_estimate}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }
