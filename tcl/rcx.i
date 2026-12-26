// rcx's SWIG declarations, %include'd into the le_tcl module (TCL_SWIG).
// These take and return plain C types; the procs in tcl/rcx.tcl wrap them.
// A function returning int returns 0 on success and 1 on failure, with the
// reason in rcx_last_error_cmd().
%{
int rcx_estimate_cmd(const char *corner, const char *model, const char *model_corner, const char *min_layer, const char *max_layer,
                     const char *pair_lengths, const char *power_layers, double max_segment, int ignore_global_routes, int replace);
int rcx_update_cmd();
int rcx_report_layers_cmd(const char *model, const char *model_corner, const char *min_layer, const char *max_layer, const char *pair_lengths);
int rcx_begin_model_cmd(const char *name, const char *notes);
int rcx_model_units_cmd(const char *length, const char *resistance, const char *capacitance);
int rcx_model_layer_cmd(const char *name, const char *width, const char *resistance, const char *ground, const char *coupling, const char *table);
int rcx_model_via_cmd(const char *name, const char *resistance, const char *capacitance);
int rcx_model_route_factors_cmd(const char *name, double resistance, double ground, double coupling, int global_routes);
int rcx_begin_corner_cmd(const char *name, double resistance_scale, double capacitance_scale);
int rcx_in_corner_cmd();
int rcx_end_corner_cmd(int keep);
int rcx_end_model_cmd(int keep);
int rcx_model_text_cmd(const char *name);
int rcx_write_test_layout_cmd(const char *name, const char *directory, const char *min_layer, const char *max_layer, const char *rules);
int rcx_read_test_layout_cmd(const char *model, const char *list, const char *files, double limit, const char *report);
int rcx_write_routed_nets_cmd(const char *path, const char *corner, const char *model, const char *model_corner, const char *min_layer,
                              const char *max_layer, const char *pair_lengths, const char *power_layers, int ignore_global_routes);
int rcx_fit_route_factors_cmd(const char *model, const char *designs, const char *check, const char *report);
const char *rcx_last_error_cmd();
const char *rcx_last_result_cmd();
const char *rcx_last_messages_cmd();
%}

int rcx_estimate_cmd(const char *corner, const char *model, const char *model_corner, const char *min_layer, const char *max_layer,
                     const char *pair_lengths, const char *power_layers, double max_segment, int ignore_global_routes, int replace);
int rcx_update_cmd();
int rcx_report_layers_cmd(const char *model, const char *model_corner, const char *min_layer, const char *max_layer, const char *pair_lengths);
int rcx_begin_model_cmd(const char *name, const char *notes);
int rcx_model_units_cmd(const char *length, const char *resistance, const char *capacitance);
int rcx_model_layer_cmd(const char *name, const char *width, const char *resistance, const char *ground, const char *coupling, const char *table);
int rcx_model_via_cmd(const char *name, const char *resistance, const char *capacitance);
int rcx_model_route_factors_cmd(const char *name, double resistance, double ground, double coupling, int global_routes);
int rcx_begin_corner_cmd(const char *name, double resistance_scale, double capacitance_scale);
int rcx_in_corner_cmd();
int rcx_end_corner_cmd(int keep);
int rcx_end_model_cmd(int keep);
int rcx_model_text_cmd(const char *name);
int rcx_write_test_layout_cmd(const char *name, const char *directory, const char *min_layer, const char *max_layer, const char *rules);
int rcx_read_test_layout_cmd(const char *model, const char *list, const char *files, double limit, const char *report);
int rcx_write_routed_nets_cmd(const char *path, const char *corner, const char *model, const char *model_corner, const char *min_layer,
                              const char *max_layer, const char *pair_lengths, const char *power_layers, int ignore_global_routes);
int rcx_fit_route_factors_cmd(const char *model, const char *designs, const char *check, const char *report);
const char *rcx_last_error_cmd();
const char *rcx_last_result_cmd();
const char *rcx_last_messages_cmd();
