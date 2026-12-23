// rcx's SWIG declarations, %include'd into the le_tcl module (TCL_SWIG).
// These take and return plain C types; the procs in tcl/rcx.tcl wrap them.
// A function returning int returns 0 on success and 1 on failure, with the
// reason in rcx_last_error_cmd().
%{
int rcx_estimate_cmd(const char *corner, const char *min_layer, const char *max_layer, const char *pair_lengths, double max_segment, int replace);
int rcx_update_cmd();
int rcx_report_layers_cmd(const char *min_layer, const char *max_layer, const char *pair_lengths);
const char *rcx_last_error_cmd();
const char *rcx_last_result_cmd();
const char *rcx_last_messages_cmd();
%}

int rcx_estimate_cmd(const char *corner, const char *min_layer, const char *max_layer, const char *pair_lengths, double max_segment, int replace);
int rcx_update_cmd();
int rcx_report_layers_cmd(const char *min_layer, const char *max_layer, const char *pair_lengths);
const char *rcx_last_error_cmd();
const char *rcx_last_result_cmd();
const char *rcx_last_messages_cmd();
