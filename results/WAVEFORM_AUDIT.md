# Waveform audit

**PASS: 15 VCD files, 21 saved layouts, and the existing FST preview.**

| VCD | Signals | End time (ns) | Result |
|---|---:|---:|---|
| congestion_routing.vcd | 12 | 280 | PASS |
| credit_flow_control.vcd | 8 | 280 | PASS |
| mesh_credit_flow_control.vcd | 9 | 1720 | PASS |
| mesh_packet_transmission.vcd | 9 | 1720 | PASS |
| packet_clear_west_first_r4.vcd | 14 | 200 | PASS |
| packet_clear_west_first_r6.vcd | 14 | 200 | PASS |
| packet_clear_west_first_r7.vcd | 14 | 200 | PASS |
| packet_clear_xy_r4.vcd | 14 | 200 | PASS |
| packet_clear_xy_r6.vcd | 14 | 200 | PASS |
| packet_clear_xy_r7.vcd | 14 | 200 | PASS |
| packet_r6_r4_west_first.vcd | 12 | 200 | PASS |
| packet_r6_r4_west_first_mechanisms.vcd | 76 | 200 | PASS |
| packet_r6_r4_xy.vcd | 12 | 200 | PASS |
| packet_r6_r4_xy_mechanisms.vcd | 76 | 200 | PASS |
| packet_transmission.vcd | 12 | 280 | PASS |

Checks: original five fingerprints; VCD syntax/width/time checks; GTKWave VCD-to-FST parsing for every VCD; layout signal paths; original mesh delivery counters; congestion decision; credit accounting; measured packet CSV events; all router reservations, legal candidates and credit histories; six simplified views; FST roundtrip.

## Interpretation limits

- This is a file/data audit, not a visual inspection of every GTKWave window or proof of all possible router workloads.
- Inferred/internal educational signals are reconstructed from unchanged code, not direct internal probes. Request/grant/crossbar share a clock edge.
- CORE* and SENT block widths are display annotations, not hardware execution or valid-pulse durations.
- Sampled state is observed 5 ns after the core edge in the mesh packet experiments. Unknown x before first sample is expected.
- The original east_credit_return_request remains high from 190 ns to trace end because the bench writes false/true in the same delta on successive requests and does not clear the final flag. Do not count its rising edges as the number of returned credits. Credit accounting/recovery itself passes.
- The congestion trace checks one local West-First HEAD decision, not end-to-end delivery on a congested alternative path.
- Matching XY/West-First clear views are expected for this uncongested packet. Their legal-candidate masks differ at R6 in the mechanism files.
- Original mesh transmission/reception counters are sampled; their updates are not exact channel-transfer timestamps.
- packet_clear_xy_r6_check.fst is a redundant parser-validation preview, not another experiment.
