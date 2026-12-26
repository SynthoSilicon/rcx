# rcx's user-facing commands: each parses its flags, calls the SWIG function,
# raises its error, prints what it says and registers its help.

namespace eval rcx {
    # The flags that choose layers and their R and C, and their defaults:
    # rcx::Options.
    variable layer_defaults {-model {} -model_corner {} -min_layer {} -max_layer {} -pair_lengths {15 120}}
}

# Makes the calling command return its usage if `arguments` ask for help.
proc rcx::_help {command arguments} {
    if {"-help" in $arguments} {
        return -level 2 [dict get $::command_help $command usage]
    }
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

# Whether a value is a number, and not NaN, which `string is double` lets by.
proc rcx::_is_number {value} {
    return [expr {![catch {expr {$value + 0.0}}]}]
}

# The lengths as rcx's C++ reads them.
proc rcx::_lengths {command lengths} {
    foreach length $lengths {
        if {![rcx::_is_number $length]} {
            error "$command: -pair_lengths takes a list of lengths in microns, got \"$length\""
        }
    }
    return [join $lengths " "]
}

# The power layers as rcx's C++ reads them: a width, a pitch and a name on a
# line for each.
proc rcx::_power_layers {command layers} {
    set lines {}
    foreach layer $layers {
        if {[catch {llength $layer} count] || $count != 3 || ![rcx::_is_number [lindex $layer 1]] || ![rcx::_is_number [lindex $layer 2]]} {
            error "$command: -power_layers takes a list of {layer width pitch}, in microns, got \"$layer\""
        }
        lassign $layer name width pitch
        lappend lines "[expr {double($width)}] [expr {double($pitch)}] [rcx::_name layer $name]"
    }
    return [join $lines "\n"]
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

# Where a block's error is, by the line of its command: in the file if the block
# is written out there, else in the block, as for a block inside another, where
# Tcl has no file's line. `frame` is that of the command the block was given to,
# `how` are the error's return options.
proc rcx::_error_line {frame block how} {
    if {![regexp {.*\("uplevel" body line (\d+)\)} [dict get $how -errorinfo] -> line]} {
        return ""
    }
    set text [expr {[dict get $frame type] eq "source" ? [dict get $frame cmd] : ""}]
    # Tcl joins lines that end in a backslash, so the block has fewer.
    if {[string first $block [regsub -all {\\\n[ \t]*} $text " "]] < 0} {
        return "line $line of the block: "
    }
    set at [dict get $frame line]
    foreach part [split $text "\n"] {
        if {$line == 1} {
            break
        }
        incr at
        if {![string match {*\\} $part]} {
            incr line -1
        }
    }
    return "[file tail [dict get $frame file]] line $at: "
}

# Runs the block that the calling proc was given, where that was called. `what`
# is the command and the name of what the block fills in, and `end` the command
# that keeps it (1) or not (0).
proc rcx::_run_block {what block end} {
    # Tcl has no frame for a caller that isn't a script, such as `after`.
    if {[catch {info frame -2} frame]} {
        set frame {type eval}
    }
    set code [catch {uplevel 2 $block} message how]
    if {$code == 1} {
        $end 0
        return -code error -errorinfo [dict get $how -errorinfo] -errorcode [dict get $how -errorcode] \
            "$what: [rcx::_error_line $frame $block $how]$message"
    }
    if {$code != 0} {
        $end 0
        error "$what: a return, break or continue ended the block early"
    }
    if {[$end 1] != 0} {
        error "$what: [rcx_last_error_cmd]"
    }
}

# Carries out a command of an rcx_model block, called from its own proc.
# `kind` is what it adds, by the name that starts its arguments, or `units`.
# A flag whose default is empty has to be given, except in a corner's block,
# where what is left out is as in the model, and those in `optional`. A flag in
# `switches` takes no value.
proc rcx::_model_command {command kind arguments defaults {optional {}} {switches {}}} {
    set values {}
    if {$kind ne "units"} {
        set arguments [lassign $arguments name]
        if {$name eq "" || [string match -* $name]} {
            error "$command: needs the [expr {$kind eq "route_factors" ? "layer or via" : $kind}]'s name first"
        }
        append command " $name"
        lappend values [rcx::_name [expr {$kind eq "corner" ? "rc_corner" : "layer"}] $name]
    }
    dict for {flag value} [rcx::_options $command $arguments $defaults $switches] {
        if {$flag in $switches} {
            lappend values $value
            continue
        }
        if {$value eq "" && $flag ni $arguments && ($flag in $optional || ($kind in {layer via} && [rcx_in_corner_cmd]))} {
            lappend values ""
            continue
        }
        if {$value eq ""} {
            error "$command: needs $flag"
        }
        if {$flag eq "-table"} {
            lappend values $value
            continue
        }
        if {$kind ne "units" && ![rcx::_is_number $value]} {
            error "$command: $flag takes a number, got \"$value\""
        }
        # As C reads it, which has no octal or binary numbers.
        lappend values [expr {$kind eq "units" ? $value : $value + 0.0}]
    }
    set run [expr {$kind eq "corner" ? "rcx_begin_corner_cmd" : "rcx_model_${kind}_cmd"}]
    if {[$run {*}$values] != 0} {
        error "$command: [rcx_last_error_cmd]"
    }
}

proc rcx_estimate {args} {
    rcx::_help rcx_estimate $args
    set options [rcx::_options rcx_estimate $args [concat {-rc_corner {} -max_segment 50 -power_layers {}} $rcx::layer_defaults] {-ignore_global_routes -replace}]
    dict with options {}
    if {![rcx::_is_number ${-max_segment}]} {
        error "rcx_estimate: -max_segment takes a length in microns, got \"${-max_segment}\""
    }
    rcx::_finish rcx_estimate [rcx_estimate_cmd [rcx::_name rc_corner ${-rc_corner}] ${-model} [rcx::_name rc_corner ${-model_corner}] \
        [rcx::_name layer ${-min_layer}] [rcx::_name layer ${-max_layer}] [rcx::_lengths rcx_estimate ${-pair_lengths}] \
        [rcx::_power_layers rcx_estimate ${-power_layers}] ${-max_segment} ${-ignore_global_routes} ${-replace}]
    return [rcx_last_result_cmd]
}
register_command_help rcx_estimate \
    "rcx_estimate \[-help\] \[-rc_corner name\] \[-model name\] \[-model_corner name\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] \[-power_layers layers\] \[-max_segment um\] \[-ignore_global_routes\] \[-replace\] - Estimates the RC of every net of the current layout" \
    "Estimates the RC of every signal net of the current layout, or the only one, from where its cells are placed, before routing: the wires of its global route if a router has put one in the layout, joined to its pins, or else a short wire tree over the pins, with the resistance and capacitance that the LEF, or a model made with rcx_model, gives its layers and vias. Writes a net_parasitics object for each net at an RC corner, which a timer such as sta reads, and returns the corner's token. One undo step. Nets that already have the right RC are left alone, as are nets whose RC came from something else, such as SPEF. rcx_update brings it up to date after an edit. Docs: ESTIMATES.md." \
    {
        {-rc_corner {type str required 0 description {The RC corner to write to, by name or token, made if there is none (default: the only one, or a new one called rcx)}}}
        {-model {type str required 0 description {The model to take R and C from, made with rcx_model (default: the LEF's values)}}}
        {-model_corner {type str required 0 description {The model's corner (default: the one with the RC corner's name, or the model's only one)}}}
        {-min_layer {type str required 0 description {The lowest routing layer to put wires on (default: the second)}}}
        {-max_layer {type str required 0 description {The highest routing layer to put wires on (default: the third from the top, as the top two are taken to be for power, or the top one of four or fewer)}}}
        {-pair_lengths {type str required 0 description {Wires go on pairs of layers, one horizontal and one vertical. A branch of a net's tree this long, in microns, or longer goes on the next pair up: a rising list, one length for each pair after the first (default {15 120})}}}
        {-power_layers {type str required 0 description {A power grid that isn't drawn yet, for a model whose layers have tables: {layer width pitch} for each of its layers, in microns, where pitch is from one strap to the next, power or ground. On those layers it takes the place of the layout's special wiring (default: none, only what is drawn)}}}
        {-max_segment {type double required 0 description {Split wires into resistors no longer than this, in microns, 1 or more (default 50)}}}
        {-ignore_global_routes {type flag required 0 description {Give every net a tree, as if the layout had no global routes}}}
        {-replace {type flag required 0 description {Also replace RC that came from something else, such as SPEF}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_update {args} {
    rcx::_help rcx_update $args
    rcx::_options rcx_update $args {}
    rcx::_finish rcx_update [rcx_update_cmd]
    return [rcx_last_result_cmd]
}
register_command_help rcx_update \
    "rcx_update \[-help\] - Brings the RC estimates up to date after edits" \
    "Brings every estimate made with rcx_estimate in this session up to date, with the options it was made with, and its model as it is now. Only the nets that an edit reached are estimated again: those with a cell that moved, was swapped or was reconnected, or with another global route, or every net if the model or the layers changed. The result is the same as running rcx_estimate again. One undo step. Returns how many nets' RC changed." \
    {
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_report_layers {args} {
    rcx::_help rcx_report_layers $args
    set options [rcx::_options rcx_report_layers $args $rcx::layer_defaults]
    dict with options {}
    rcx::_finish rcx_report_layers [rcx_report_layers_cmd ${-model} [rcx::_name rc_corner ${-model_corner}] [rcx::_name layer ${-min_layer}] \
        [rcx::_name layer ${-max_layer}] [rcx::_lengths rcx_report_layers ${-pair_lengths}]]
    return
}
register_command_help rcx_report_layers \
    "rcx_report_layers \[-help\] \[-model name\] \[-model_corner name\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] - Prints the R and C of the layers rcx_estimate uses" \
    "Prints each routing layer's width, resistance and capacitance per micron at that width, the resistance and capacitance of a via to the layer above, and the lengths of the branches that rcx_estimate, given the same options, puts on it." \
    {
        {-model {type str required 0 description {As for rcx_estimate}}}
        {-model_corner {type str required 0 description {As for rcx_estimate, but needed if the model has several}}}
        {-min_layer {type str required 0 description {As for rcx_estimate}}}
        {-max_layer {type str required 0 description {As for rcx_estimate}}}
        {-pair_lengths {type str required 0 description {As for rcx_estimate}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

# --- Models ---

# The comment above the command at `frame`, if that is in a file: for a model
# that says where its values are from, and may be written to a file again.
proc rcx::_comment_above {frame} {
    if {[dict get $frame type] ne "source" || [catch {open [dict get $frame file]} file]} {
        return ""
    }
    set above {}
    try {
        for {set line 1} {$line < [dict get $frame line] && [gets $file text] >= 0} {incr line} {
            lappend above [string trim $text]
        }
    } finally {
        close $file
    }
    while {[llength $above] && [lindex $above end] eq ""} {
        set above [lrange $above 0 end-1]
    }
    set comment {}
    while {[string match "#*" [lindex $above end]]} {
        set comment [linsert $comment 0 [regsub {^# ?} [lindex $above end] ""]]
        set above [lrange $above 0 end-1]
    }
    # rcx_write_model writes this one anew.
    if {[string match "RC model *, written by rcx on *" [lindex $comment 0]]} {
        set comment [lrange $comment 1 end]
    }
    # A line each, so that an empty last one counts too.
    set lines ""
    foreach line $comment {
        append lines $line "\n"
    }
    return $lines
}

proc rcx_model {args} {
    rcx::_help rcx_model $args
    if {[llength $args] != 2} {
        error "rcx_model: takes a name and a block in braces"
    }
    lassign $args name block
    # Tcl has no frame for a caller that isn't a script, such as `after`.
    if {[catch {info frame -1} frame]} {
        set frame {type eval}
    }
    if {[rcx_begin_model_cmd $name [rcx::_comment_above $frame]] != 0} {
        error "rcx_model $name: [rcx_last_error_cmd]"
    }
    rcx::_run_block "rcx_model $name" $block rcx_end_model_cmd
    return $name
}
register_command_help rcx_model \
    "rcx_model \[-help\] <name> <block> - Makes a model of a process's R and C, for rcx_estimate -model" \
    "Makes a model of a process: the resistance and capacitance of its wires and vias, and how they differ at its corners. The block is Tcl, run where the command is, with five more commands: rcx_units, first, then rcx_layer, rcx_via, rcx_route_factors and rcx_corner. Every value is checked, and a model is only made if all are right: after an error, one of this name made before is still there. Otherwise it takes that one's place, and rcx_update brings the estimates made with it up to date. A model lasts as long as the session, isn't saved with the database, and isn't an undo step. Returns the name. The comment right above the command in a file, such as the SPEF files that it's from, stays with the model for rcx_write_model. Docs: MODEL_FILES.md." \
    {
        {<name> {type str required 1 description {The model's name}}}
        {<block> {type str required 1 description {The commands that make it, in braces}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_units {args} {
    rcx::_help rcx_units $args
    rcx::_model_command rcx_units units $args {-length {} -resistance {} -capacitance {}}
}
register_command_help rcx_units \
    "rcx_units \[-help\] -length <unit> -resistance <unit> -capacitance <unit> - Gives the units of a model's numbers" \
    "In an rcx_model block: the units of all the numbers in it. The first command of the block, given once." \
    {
        {-length {type str required 1 description {um or nm, for widths and for what resistance and capacitance are per}}}
        {-resistance {type str required 1 description {ohm or kohm}}}
        {-capacitance {type str required 1 description {F, pF, fF or aF}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_layer {args} {
    rcx::_help rcx_layer $args
    # The C++ says which of the capacitances are needed.
    rcx::_model_command rcx_layer layer $args {-width {} -resistance {} -ground_capacitance {} -coupling_capacitance {} -table {}} \
        {-ground_capacitance -coupling_capacitance -table}
}
register_command_help rcx_layer \
    "rcx_layer \[-help\] <name> -width <length> -resistance <value> (-table <table> | -ground_capacitance <value> -coupling_capacitance <value>) - Gives a model the R and C of a routing layer's wires" \
    "In an rcx_model block: the resistance and capacitance of a routing layer's wires, for each unit of their length. The capacitance is either a table, by the metal around a wire, or two values for typical surroundings. With a table, an estimate looks at the other nets' wires and the power grid around each wire. In an rcx_corner block: the values at that corner, where any may be left out." \
    {
        {<name> {type str required 1 description {The routing layer, as the LEF calls it}}}
        {-width {type double required 1 description {The width of the wires that the values are for. An estimate checks that it's the layer's WIDTH in the LEF}}}
        {-resistance {type double required 1 description {Resistance per unit of length, not per square}}}
        {-table {type str required 0 description {A line of column names, then a line for each row. gap is the distance to the wires beside, or none; above and below are how much of the next layers is covered, from 0 to 1; ground, beside, over and under are the capacitance per unit of length to each of these. above_2 and below_2 are the layers after the next ones, if they matter}}}
        {-ground_capacitance {type double required 0 description {Without a table: capacitance per unit of length to what doesn't switch, such as the substrate and the power grid, which is what SPEF gives to ground. 0 or more}}}
        {-coupling_capacitance {type double required 0 description {Without a table: capacitance per unit of length to other signals' wires, all together, which is what SPEF gives between two nets. 0 or more}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_via {args} {
    rcx::_help rcx_via $args
    rcx::_model_command rcx_via via $args [list -resistance {} -capacitance [expr {[rcx_in_corner_cmd] ? "" : 0}]]
}
register_command_help rcx_via \
    "rcx_via \[-help\] <cut_layer> -resistance <value> \[-capacitance <value>\] - Gives a model the R and C of a via" \
    "In an rcx_model block: the resistance and capacitance of one via. In an rcx_corner block: the values at that corner, where either may be left out." \
    {
        {<cut_layer> {type str required 1 description {The cut layer it goes through, as the LEF calls it}}}
        {-resistance {type double required 1 description {Resistance of one via}}}
        {-capacitance {type double required 0 description {Capacitance of one via to ground, on top of its wires' (default 0)}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_route_factors {args} {
    rcx::_help rcx_route_factors $args
    rcx::_model_command rcx_route_factors route_factors $args {-resistance 1 -ground_capacitance 1 -coupling_capacitance 1} {} {-global_routes}
}
register_command_help rcx_route_factors \
    "rcx_route_factors \[-help\] <name> \[-global_routes\] \[-resistance <factor>\] \[-ground_capacitance <factor>\] \[-coupling_capacitance <factor>\] - Gives a model what to multiply a layer's estimates by" \
    "In an rcx_model block, after the layer or via: what rcx_estimate multiplies the R and C of that layer's wires, or of that cut layer's vias, by, at every corner. An estimate can't see the detours and the extra vias that a router will make, and these make up for them on average. A global route has some of these already, so nets with one have factors of their own, given with -global_routes. rcx_fit_route_factors finds them from finished designs. Docs: ROUTE_FACTORS.md." \
    {
        {<name> {type str required 1 description {The routing layer or cut layer, as the LEF calls it}}}
        {-global_routes {type flag required 0 description {For the nets whose estimates are from global routes, which don't use the others}}}
        {-resistance {type double required 0 description {Multiplies the resistance, above 0 (default 1)}}}
        {-ground_capacitance {type double required 0 description {Multiplies the capacitance to what doesn't switch, 0 or more (default 1)}}}
        {-coupling_capacitance {type double required 0 description {Multiplies the capacitance to other signals' wires, 0 or more (default 1). Not for a cut layer}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_corner {args} {
    rcx::_help rcx_corner $args
    # The name and flags with their values, and then maybe the block.
    set block ""
    if {[llength $args] > 1 && [llength $args] % 2 == 0 && ![string match -* [lindex $args end]]} {
        set block [lindex $args end]
        set args [lrange $args 0 end-1]
    }
    rcx::_model_command rcx_corner corner $args {-resistance_scale 1 -capacitance_scale 1}
    rcx::_run_block "rcx_corner [lindex $args 0]" $block rcx_end_corner_cmd
}
register_command_help rcx_corner \
    "rcx_corner \[-help\] <name> \[-resistance_scale <factor>\] \[-capacitance_scale <factor>\] \[<block>\] - Gives a model a corner" \
    "In an rcx_model block: a corner, by what it multiplies the model's resistances and capacitances by, or by values of its own, or both. The block has rcx_layer and rcx_via commands, for layers and vias that the model has already. A value given there is used as it is, and the rest are the model's times the factors. A model without a corner has a single one that changes nothing." \
    {
        {<name> {type str required 1 description {The corner's name. An estimate for an RC corner of the same name uses it by default}}}
        {-resistance_scale {type double required 0 description {Multiplies every resistance that the block doesn't give (default 1)}}}
        {-capacitance_scale {type double required 0 description {Multiplies every capacitance that the block doesn't give, to ground and coupling alike (default 1)}}}
        {<block> {type str required 0 description {The commands that give the corner its own values, in braces}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_write_model {args} {
    rcx::_help rcx_write_model $args
    if {[llength $args] != 2} {
        error "rcx_write_model: takes a model's name and a file"
    }
    lassign $args name path
    if {[rcx_model_text_cmd $name] != 0} {
        error "rcx_write_model: [rcx_last_error_cmd]"
    }
    if {[catch {
        set file [open $path w]
        try {
            puts $file "# RC model [regsub -all {[[:cntrl:]]} $name " "], written by rcx on [clock format [clock seconds] -format {%Y-%m-%d at %H:%M}]"
            puts -nonewline $file [rcx_last_result_cmd]
        } finally {
            close $file
        }
    } message]} {
        error "rcx_write_model: $message"
    }
    return
}
register_command_help rcx_write_model \
    "rcx_write_model \[-help\] <name> <filename> - Writes a model as a Tcl file" \
    "Writes a model as an rcx_model command that makes the same one again, to the last digit, when the file is sourced." \
    {
        {<name> {type str required 1 description {The model}}}
        {<filename> {type file required 1 description {The file to write}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

# --- Test layouts ---

proc rcx_write_test_layout {args} {
    rcx::_help rcx_write_test_layout $args
    if {[llength $args] % 2 == 0 || [string match -* [lindex $args 0]]} {
        error "rcx_write_test_layout: takes a name, then options with their values"
    }
    set options [lassign $args name]
    set options [rcx::_options rcx_write_test_layout $options {-directory . -min_layer {} -max_layer {} -rules {}}]
    dict with options {}
    set rules {}
    foreach rule ${-rules} {
        lappend rules [rcx::_name non_default_rule $rule]
    }
    rcx::_finish rcx_write_test_layout [rcx_write_test_layout_cmd $name ${-directory} [rcx::_name layer ${-min_layer}] \
        [rcx::_name layer ${-max_layer}] [join $rules "\n"]]
    set files {}
    foreach ending {def v tiles} {
        lappend files [file join ${-directory} $name.$ending]
    }
    return $files
}
register_command_help rcx_write_test_layout \
    "rcx_write_test_layout \[-help\] <name> \[-directory directory\] \[-min_layer layer\] \[-max_layer layer\] \[-rules rules\] - Writes a layout of test wires, to calibrate a model with your own extractor" \
    "Writes a design of straight wires in known surroundings and of chains of vias, for the current technology. Extract it with the tool you trust, at each of your corners: the R and C it finds are what a model's tables and vias are made from. Each routing layer has wires of its usual width, and of each rule's, at several distances from the wires beside them, with nothing, a few lines or solid metal on the layers above and below. A few more check what the tables leave out. Writes name.def, name.v, a netlist for tools that need one, and name.tiles, which says what each net is. Doesn't change the database. Returns the three files. Docs: TEST_LAYOUTS.md." \
    {
        {<name> {type str required 1 description {The design's name, and that of the files}}}
        {-directory {type str required 0 description {Where to write the files, made if there is none (default: the current directory)}}}
        {-min_layer {type str required 0 description {The lowest routing layer whose wires to measure (default: the lowest there is). Vias are measured from the lowest there is}}}
        {-max_layer {type str required 0 description {The highest routing layer whose wires to measure (default: the third from the top, as the top two are taken to be for power, or the top one of four or fewer)}}}
        {-rules {type str required 0 description {Non-default rules, by name, from the LEF or made with create_non_default_rule: wires of their widths and spacings are measured too (default: none)}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_read_test_layout {args} {
    rcx::_help rcx_read_test_layout $args
    if {[llength $args] < 2 || [llength $args] % 2 || [string match -* [lindex $args 0]] || [string match -* [lindex $args 1]]} {
        error "rcx_read_test_layout: takes a model's name and a test layout's list, then options with their values"
    }
    set options [lassign $args name list]
    set options [rcx::_options rcx_read_test_layout $options {-spef {} -limit 2 -report {}}]
    dict with options {}
    if {![rcx::_is_number ${-limit}] || !(${-limit} >= 0)} {
        error "rcx_read_test_layout: -limit takes a percentage of 0 or more, got \"${-limit}\""
    }
    if {[catch {llength ${-spef}} count] || $count == 0 || ($count > 1 && $count % 2)} {
        error "rcx_read_test_layout: needs -spef, with one file, or a list of corners and their files: {typ typ.spef cworst cworst.spef}"
    }
    set files [expr {$count == 1 ? [list "" [lindex ${-spef} 0]] : ${-spef}}]
    set lines {}
    foreach {corner file} $files {
        lappend lines [rcx::_name rc_corner $corner] $file
    }
    rcx::_finish rcx_read_test_layout [rcx_read_test_layout_cmd $name $list [join $lines "\n"] [expr {${-limit} / 100.0}] ${-report}]
    return $name
}
register_command_help rcx_read_test_layout \
    "rcx_read_test_layout \[-help\] <model> <list> -spef <files> \[-limit percent\] \[-report filename\] - Makes a model from an extracted test layout" \
    "Makes a model of a process from what an extractor found in a layout that rcx_write_test_layout wrote: a table of each layer's capacitance, its resistance, and the R and C of the vias between them, at each corner. Prints how far the model is from the wires that check what its tables leave out. Needs no technology and doesn't change the database. The model is as one made with rcx_model: rcx_write_model writes it as a file, which starts with the SPEF files it's from. Returns its name. Docs: TEST_LAYOUTS.md." \
    {
        {<model> {type str required 1 description {The model's name. It takes the place of one of that name}}}
        {<list> {type file required 1 description {The test layout's list, name.tiles}}}
        {-spef {type str required 1 description {The extracted layout: one SPEF file, or a corner and a file for each corner, as {typ typ.spef cworst cworst.spef}}}}
        {-limit {type double required 0 description {Mark the checks that are further off than this, in percent (default 2)}}}
        {-report {type file required 0 description {Also write how far off the checks are to this file, at each corner, with nothing else about the process in it: layers and corners have numbers, and there are no R or C}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

# --- Route factors ---

proc rcx_write_routed_nets {args} {
    rcx::_help rcx_write_routed_nets $args
    if {![llength $args] || [string match -* [lindex $args 0]]} {
        error "rcx_write_routed_nets: takes a file, then options with their values"
    }
    set options [lassign $args path]
    set options [rcx::_options rcx_write_routed_nets $options [concat {-rc_corner {} -power_layers {}} $rcx::layer_defaults] {-ignore_global_routes}]
    dict with options {}
    if {${-model} eq ""} {
        error "rcx_write_routed_nets: needs -model"
    }
    rcx::_finish rcx_write_routed_nets [rcx_write_routed_nets_cmd $path [rcx::_name rc_corner ${-rc_corner}] ${-model} [rcx::_name rc_corner ${-model_corner}] \
        [rcx::_name layer ${-min_layer}] [rcx::_name layer ${-max_layer}] [rcx::_lengths rcx_write_routed_nets ${-pair_lengths}] \
        [rcx::_power_layers rcx_write_routed_nets ${-power_layers}] ${-ignore_global_routes}]
    return $path
}
register_command_help rcx_write_routed_nets \
    "rcx_write_routed_nets \[-help\] <filename> -model <name> \[-rc_corner name\] \[-model_corner name\] \[-min_layer layer\] \[-max_layer layer\] \[-pair_lengths lengths\] \[-power_layers layers\] \[-ignore_global_routes\] - Writes a finished design's extracted RC beside its estimates" \
    "For every signal net of the current layout, writes the R and C that an extractor found on its finished route, read with read_spef, and what rcx_estimate would give it from the placement alone, layer by layer and before any route factors. If the layout has global routes, only the nets with one, and what rcx_estimate would give them from it. rcx_fit_route_factors takes such files, one for each design. Doesn't change the database. Returns the file. Docs: ROUTE_FACTORS.md." \
    {
        {<filename> {type file required 1 description {The file to write}}}
        {-model {type str required 1 description {The model to fit route factors for}}}
        {-rc_corner {type str required 0 description {The RC corner that the SPEF was read at, by name or token (default: the only one)}}}
        {-model_corner {type str required 0 description {The model's corner (default: the one with the RC corner's name, or the model's only one)}}}
        {-min_layer {type str required 0 description {As for rcx_estimate: give the same ones there as here}}}
        {-max_layer {type str required 0 description {As for rcx_estimate}}}
        {-pair_lengths {type str required 0 description {As for rcx_estimate}}}
        {-ignore_global_routes {type flag required 0 description {Every net from the placement alone, as if the layout had no global routes}}}
        {-power_layers {type str required 0 description {As for rcx_estimate, but rarely needed, as a finished design has its power grid}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }

proc rcx_fit_route_factors {args} {
    rcx::_help rcx_fit_route_factors $args
    if {[llength $args] % 2 == 0 || [string match -* [lindex $args 0]]} {
        error "rcx_fit_route_factors: takes a model's name, then options with their values"
    }
    set options [lassign $args name]
    set options [rcx::_options rcx_fit_route_factors $options {-designs {} -check {} -report {}}]
    dict with options {}
    if {![llength ${-designs}]} {
        error "rcx_fit_route_factors: needs -designs, a list of files from rcx_write_routed_nets"
    }
    rcx::_finish rcx_fit_route_factors [rcx_fit_route_factors_cmd $name [join ${-designs} "\n"] [join ${-check} "\n"] ${-report}]
    return $name
}
register_command_help rcx_fit_route_factors \
    "rcx_fit_route_factors \[-help\] <model> -designs <files> \[-check <files>\] \[-report filename\] - Fits a model's route factors to finished designs, and reports the errors" \
    "Finds the route factors that bring the estimates of finished designs closest to what an extractor found on their routes, and puts them in the model, in place of any that it has. Files written with global routes give the factors for those (rcx_route_factors -global_routes), and leave the others as they are. rcx_update then brings the estimates made with it up to date, and rcx_write_model writes them too. Prints how far off each design's nets are, with the factors and without. Doesn't change the database. Returns the model's name. Docs: ROUTE_FACTORS.md." \
    {
        {<model> {type str required 1 description {The model, with the same values as when the files were written}}}
        {-designs {type str required 1 description {The files to fit to, from rcx_write_routed_nets}}}
        {-check {type str required 0 description {Files of designs to keep out of the fit: only their errors show how far off a new design will be}}}
        {-report {type file required 0 description {Also write the errors to this file, with nothing else about the process or the designs in it: these, their layers and files have numbers, lengths are in tracks, and there are no R, C or factors}}}
        {-help {type flag required 0 description {Show this usage message and return immediately}}}
    }
