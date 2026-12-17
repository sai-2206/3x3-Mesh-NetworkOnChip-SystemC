# Testbench consolidation map

Current workflow note: a third source, src/noc_packet_walkthrough_tb.cpp, is now added for the evaluator's per-flit demonstration. The table below maps the 38 legacy programs into the original two consolidated sources. Quick mode selects 17 distinct behavioral jobs; full mode retains all historical names. Default traffic analysis uses one probability/seed and six matched runs; the 150-run study is optional in run_analysis.bat -Extended or full regression.

All 38 original current source programs are represented in these two translation units. The obsolete signal-port router test is adapted to the current FIFO interface rather than copied verbatim. No old .cpp files are needed to compile the packaged project. Each program is namespaced to isolate globals and its entry point is dispatched by the master runner.

| Original source | New source | Case name |
|---|---|---|
| src/arbiter_test.cpp | src/noc_verification_tb.cpp | arbiter_test |
| src/credit_cycle_test.cpp | src/noc_verification_tb.cpp | credit_cycle_test |
| src/credit_test.cpp | src/noc_verification_tb.cpp | credit_test |
| src/crossbar_test.cpp | src/noc_verification_tb.cpp | crossbar_test |
| src/deterministic_routing_demo.cpp | src/noc_verification_tb.cpp | deterministic_routing_demo |
| src/fifo_test.cpp | src/noc_verification_tb.cpp | fifo_test |
| src/flit_test.cpp | src/noc_verification_tb.cpp | flit_test |
| src/processing_element_test.cpp | src/noc_verification_tb.cpp | processing_element_test |
| src/reservation_test.cpp | src/noc_verification_tb.cpp | reservation_test |
| src/router_adaptive_test.cpp | src/noc_verification_tb.cpp | router_adaptive_test |
| src/router_fifo_replacement_test.cpp | src/noc_verification_tb.cpp | router_fifo_replacement_test |
| src/router_reservation_test.cpp | src/noc_verification_tb.cpp | router_reservation_test |
| src/router_test.cpp | src/noc_verification_tb.cpp | router_test |
| src/routing_test.cpp | src/noc_verification_tb.cpp | routing_test |
| src/systemc_backpressure_smoke.cpp | src/noc_verification_tb.cpp | systemc_backpressure_smoke |
| src/systemc_fifo_smoke.cpp | src/noc_verification_tb.cpp | systemc_fifo_smoke |
| src/systemc_mesh_smoke.cpp | src/noc_verification_tb.cpp | systemc_mesh_smoke |
| src/systemc_mesh_waveform_demo.cpp | src/noc_verification_tb.cpp | systemc_mesh_waveform_demo |
| src/systemc_multi_packet_smoke.cpp | src/noc_verification_tb.cpp | systemc_multi_packet_smoke |
| src/systemc_noc_fixed_manifest_test.cpp | src/noc_manifest_tb.cpp | systemc_noc_fixed_manifest_test |
| src/systemc_noc_smoke.cpp | src/noc_verification_tb.cpp | systemc_noc_smoke |
| src/systemc_noc_traffic_sweep.cpp | src/noc_verification_tb.cpp | systemc_noc_traffic_sweep |
| src/systemc_noc_traffic_test.cpp | src/noc_verification_tb.cpp | systemc_noc_traffic_test |
| src/systemc_noc_uniform_random_latency.cpp | src/noc_verification_tb.cpp | systemc_noc_uniform_random_latency |
| src/systemc_noc_uniform_random_latency_010.cpp | src/noc_verification_tb.cpp | systemc_noc_uniform_random_latency_010 |
| src/systemc_noc_west_first_hotspot_latency.cpp | src/noc_verification_tb.cpp | systemc_noc_west_first_hotspot_latency |
| src/systemc_noc_west_first_hotspot_test.cpp | src/noc_verification_tb.cpp | systemc_noc_west_first_hotspot_test |
| src/systemc_noc_west_first_test.cpp | src/noc_verification_tb.cpp | systemc_noc_west_first_test |
| src/systemc_noc_west_first_transpose_test.cpp | src/noc_verification_tb.cpp | systemc_noc_west_first_transpose_test |
| src/systemc_noc_xy_hotspot_baseline.cpp | src/noc_verification_tb.cpp | systemc_noc_xy_hotspot_baseline |
| src/systemc_noc_xy_hotspot_latency.cpp | src/noc_verification_tb.cpp | systemc_noc_xy_hotspot_latency |
| src/systemc_router_smoke.cpp | src/noc_verification_tb.cpp | systemc_router_smoke |
| src/systemc_router_test.cpp | src/noc_verification_tb.cpp | systemc_router_test |
| src/systemc_test.cpp | src/noc_verification_tb.cpp | systemc_test |
| src/systemc_traffic_generator_test.cpp | src/noc_verification_tb.cpp | systemc_traffic_generator_test |
| src/systemc_two_router_smoke.cpp | src/noc_verification_tb.cpp | systemc_two_router_smoke |
| src/systemc_waveform_demo.cpp | src/noc_verification_tb.cpp | systemc_waveform_demo |
| src/traffic_generator_test.cpp | src/noc_verification_tb.cpp | traffic_generator_test |

See README.md for all verified compatibility adjustments. Initial consolidation changes: processing_element_test now supplies PE ID 0 and a null latency monitor to the existing three-argument header constructor. systemc_router_test is adapted to FIFO ports; its redundant host main is omitted. systemc_router_smoke binds credit ports. The deterministic demo permits local source==destination delivery. Behavioral test objectives are retained. Additional verified testbench corrections, if necessary, are documented in README.md.

## Shared traffic refactor

The ten systemc_noc_traffic / uniform / hotspot / transpose experiment names now dispatch configurations to traffic::run_traffic_test. They do not each contain a duplicated simulation setup. The generic engine preserves the original continuously consumed versus buffered-reception timing variants and adds payload/order checks. Unique component and network integration tests remain independent. Original case names remain available for compatibility.

The manifest executable uses the same experiment structure compiled against the unchanged manifest header family. --compare preserves the 500-cycle numerical baseline. --study adds 150 matched runs covering both modes, all three traffic patterns, five probabilities and five seeds at 2000 cycles. See results/REFACTOR_VERIFICATION.txt for checks against the 56 earlier top-level jobs and their recorded numerical fields.
