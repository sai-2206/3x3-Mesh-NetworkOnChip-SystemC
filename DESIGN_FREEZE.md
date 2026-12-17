# NoC project — design freeze v1.0

Status: FROZEN BASELINE. Date: 14 November 2026.

This is the final software simulation/evaluation baseline. The project is frozen as a versioned snapshot, not by changing Windows file permissions. Normal building, simulation and result regeneration remain available. Any later source/workflow change should be treated as a new version and validated again.

## Implemented scope

- 3x3 mesh: nine routers and nine processing elements; 72-bit flit representation.
- Five router ports, four-entry core input FIFOs, output arbitration, crossbar, wormhole output reservations and credit-based flow control.
- XY routing and credit-aware, partially adaptive West-First routing. West-First selects among legal, usable candidates using available downstream credits; it does not measure congestion along an entire route.
- All 21 implementation headers remain byte-for-byte identical to the original ZIP.
- Three testbench sources: component/integration verification, matched traffic comparison, and the evaluator packet walkthrough.
- Default comparison: XY and West-First, each with uniform/hotspot/transpose traffic; probability 0.10, seed 101, 2000 generation cycles, four-flit packets and a 10 ns clock. This is the repeatable presentation setting, not a claim of a universally best probability/seed.
- Optional extended study retained for broader evidence. It is separate from the six default demonstration runs.
- Fixed packet 66 from R6 to R4: four flits; both modes take R6 -> R7 -> R4 without background congestion; 4/4 delivery and 13-cycle packet latency.
- Original waveform experiments and the newer measured packet/event, detailed-mechanism and simplified teaching waveform exports are retained.

## Final validation for this snapshot

`run_full.bat` rebuilt all three executables and exited 0 on 14 November 2026.

| Check | Result |
|---|---|
| Top-level full regression | 57/57 PASS |
| Extended study, included within the regression | 150/150 PASS |
| Default matched traffic comparison | 6/6 PASS |
| Packet walkthrough | Both modes: 4/4 flits, 13 cycles; integrity/order/path/protocol checks PASS |
| Original implementation headers | 21/21 byte-for-byte matches |
| Original waveform regression | 5/5 fingerprint matches, ignoring creation dates |
| Complete waveform-data audit | 15 VCDs, 21 layouts and existing FST preview PASS |

Evidence: `results/logs/design_freeze_validation.log`, `results/verification_summary.csv`, `results/study_summary.csv`, `results/single_analysis_summary.csv`, `results/WORKFLOW_FULL.txt` and `results/WAVEFORM_AUDIT.md`.

## Presentation sequence

1. Explain topology, FIFO buffering, HEAD routing, request/grant/crossbar, output reservations and credits.
2. Run `packet_demo.bat -Routing xy` and explain the aligned terminal sequence.
3. Open `open_waveforms.bat clear_xy_r6`, then clear_xy_r7 and clear_xy_r4. Use clear_west_first_r6/r7/r4 for West-First.
4. Explain why both modes have the same uncongested packet timing. Use the separate controlled experiment/congestion waveform to demonstrate West-First's legal SOUTH choice when EAST has zero credits.
5. Present the six matched traffic comparisons and their three performance graphs. Discuss the actual results rather than claiming one algorithm always wins.

## Claims and interpretation boundaries

- CORE*, _i and the detailed inferred signals are explicitly reconstructed from unchanged code and checked against observations. They are not direct internal hardware probes. Request, grant and crossbar are actions within a single core tick, not separately measured pipeline stages.
- _s signals are sampled observations. Initial x values in the teaching views mean not yet sampled. SENT/stage-block widths are display annotations, not hardware-valid durations.
- The old single-router congestion example demonstrates a local HEAD decision, not complete end-to-end congested packet delivery.
- The original east_credit_return_request flag stays high after 190 ns; do not count its rising edges as returned-credit count. Available-credit recovery is separately checked.
- These are SystemC/C++ simulation results. This freeze does not claim RTL synthesis, FPGA/ASIC implementation, hardware timing closure, area or measured power.

## Keeping the baseline fixed

Run `verify_design_lock.bat` before evaluation. It verifies SHA-256 hashes for implementation headers, testbench sources, scripts, launchers, reference files, VS Code configuration and documentation using `DESIGN_LOCK_SHA256.json`. It also detects added source/workflow files.

Generated `bin/` and `results/` files are deliberately outside the source manifest so rerunning the project does not break the lock. The complete baseline, including validation outputs, is preserved in the separately named `NoC_Consolidated_v1.0_FROZEN.zip`. Its companion `.sha256` file checks archive integrity. Keep that named archive as the reference and make future experiments in a separate copy.

Reopen the design only for a demonstrated defect or an explicit change in project requirements. New routing modes, extra random seeds and additional presentation formats are not required to reproduce this frozen baseline.
