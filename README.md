> Frozen baseline v1.0: see [DESIGN_FREEZE.md](DESIGN_FREEZE.md). Run `verify_design_lock.bat` to check frozen source integrity.

# NoC verification and evaluator demonstration

Open this NoC_Consolidated folder itself in VS Code. All 21 include headers remain byte-for-byte identical to the original ZIP. There are now three testbench sources:

| Source | Purpose |
|---|---|
| src/noc_verification_tb.cpp | Quick checks, full historical regression, and the shared traffic engine |
| src/noc_manifest_tb.cpp | Matched traffic analysis at one setting or an optional extended study |
| src/noc_packet_walkthrough_tb.cpp | Timestamped R6-to-R4 flit journey for both routing modes |

The third testbench was added for the evaluator demonstration. No implementation header was edited.

## Everyday workflow

In the VS Code terminal run:

```powershell
.\run_all.bat
```

This defaults to quick mode: 17 selected verification jobs, six traffic-analysis runs at probability 0.10 and seed 101, the packet walkthrough for both routing modes, and generation/verification of the original five VCD traces. It generates three single-setting graphs. It does not run every historical case or the 150-run study.

Ctrl+Shift+B runs the same quick workflow. Terminal > Run Task offers each workflow separately. The tasks and batch files supply the compiler and SystemC linker settings.

## Run modes

| Command | Action |
|---|---|
| run_quick.bat | Same default quick workflow as run_all.bat |
| run_analysis.bat | Six matched traffic runs at one probability and seed |
| run_full.bat | All 57 historical regression jobs, including the 150-run study, followed by the new demonstration and single-setting analysis |
| packet_demo.bat | Full-mesh packet journey for XY and West-First, plus separate router-only credit examples |
| generate_waveforms.bat | Regenerate and verify the five original VCD traces |
| open_waveforms.bat | Open the three saved main GTKWave views |
| build.bat | Compile all three testbench executables |

Commands build first by default. Add -SkipBuild to reuse compiled executables. Rebuild after source changes. Full regression retains repeated historical names for comparison with prior results; quick mode selects distinct behavioral checks.

## Evaluator packet walkthrough

```powershell
.\packet_demo.bat
.\packet_demo.bat -Routing xy
.\packet_demo.bat -Routing west_first
.\packet_demo.bat -Explain
.\packet_demo.bat -Timeline
.\packet_demo.bat -Compact
```

The testbench instantiates nine existing SystemCRouters and nine existing ProcessingElements, with the original mesh connections and buffer depths. Testbench-only FIFO subclasses call the original SystemC FIFO operations and observe successful reads/writes without changing their timing. The printed path is collected from those operations and checked; it is not just an expected path printed as a result.

The terminal reports each HEAD/BODY/TAIL injection, input-staging acceptance, link transfer, local ejection and destination delivery. It also samples FIFO occupancy, credits and committed HEAD routing traces. ACCEPT means a wrapper read a transport channel into input staging; it is not a separately observed internal core-FIFO write. Sample timestamps are labelled separately from exact channel-event timestamps.

The default output is a chronological table with four aligned columns: TIME, FLIT, STATE and DETAILS. States describe the mechanism: PE injection, Input buffering, Enter router FIFO, Routing, Permission check, Request output, Arbitration, Crossbar transfer, Reserve output, Spend credit, Return input slot, Follow reservation, Release output, Send to next router, Send to PE4 and Packet delivery. Each action occupies one line. Internal actions carry `*`: they are reconstructed from unchanged router/wrapper code for this unblocked four-flit experiment, with timing checked against saved HEAD decisions and every flit's post-transfer credit state. They are not separately instrumented probes. Rows at the same timestamp share a clock edge; display order does not specify the scheduling order of different modules. Sending permission rows show later credit recovery at the observation time. Use a terminal at least 112 characters wide to avoid visual wrapping.

With no background traffic, both modes use R6 EAST -> R7 SOUTH -> R4 LOCAL -> PE4. West-First has EAST/SOUTH candidates at R6, but EAST wins the equal-credit tie. HEAD establishes an output reservation, BODY follows it, and TAIL releases it. Received flits are checked bit for bit, and every flit's ordered channel stages are checked.

Each mode also runs an explicitly separate router-only credit experiment. A background packet consumes all EAST credits at R6 and downstream dequeues are withheld. XY waits for EAST; West-First transfers the target HEAD through legal SOUTH. This verifies a local decision, not a complete congested end-to-end delivery.

The fixed packet does not need an injection probability or seed. See PACKET_WALKTHROUGH.md and results/logs/packet_walkthrough_both.log.

## West-First and credits

West-First defines legal turns: required westward movement precedes vertical movement, and prohibited turns are rejected. RouterCore then selects the highest-credit usable legal candidate, excluding reserved or zero-credit outputs. Equal-credit priority is EAST, NORTH, SOUTH, WEST. This implementation is credit-aware, partially adaptive West-First; it does not know congestion along every complete path. See include/routing.h and include/router.h.

## One probability and seed

The default analysis runs XY and West-First with uniform, hotspot and transpose traffic. Defaults are probability 0.10, seed 101, 2000 generation cycles, four-flit packets, a 10 ns clock and hotspot PE4. Each routing pair replays an identical offered manifest.

```powershell
.\run_analysis.bat
.\run_analysis.bat -Probability 0.10 -Seed 101 -Cycles 2000
```

One setting is appropriate for repeatable demonstration and comparison at that setting. It does not establish a universal best routing mode, probability or seed. Latency excludes source waiting before successful HEAD injection, so inspect backpressure and drain duration too.

The default report is results/analysis/SINGLE_ANALYSIS.md; raw data is single_runs.csv. Three graphs in results/graphs use the single_ prefix. They are distinct from the original 500-cycle baseline and the optional multi-seed study.

```powershell
.\run_analysis.bat -Extended
```

The optional study uses probabilities 0.02, 0.05, 0.10, 0.20, 0.30 and seeds 101, 202, 303, 404, 505 at 2000 cycles: 150 runs. Its report remains results/analysis/ANALYSIS.md. The nine study_ graphs average per-seed results; their P95 values are averages of per-run P95 values, not pooled percentiles. Five seeds do not establish statistical convergence.

## Original-result regression

The original controlled comparison remains probability 0.20, seed 101 and 500 generation cycles:

```powershell
.\run_full.bat
.\bin\noc_manifest_tb.exe --compare
```

It reproduces hash 0xdbf648429815e464 with 505 packets and 2020 flits per mode. XY average/P95/drain values are 23.503/48/148 cycles; West-First values are 25.7089/58/239. Full mode verifies original fixed/dynamic CSV numbers, five VCD fingerprints and 202 recorded numerical fields from the 56 pre-refactor jobs. The extended study is the 57th top-level job.

Quick and full summaries are separate. Running quick mode does not overwrite the full-regression summary or claim every old case was rerun.

## GTKWave

```powershell
.\open_waveforms.bat
.\open_waveforms.bat mesh_packet
.\open_waveforms.bat mesh_credit
.\open_waveforms.bat congestion
```

The launcher passes generated VCDs and the original saved signal selections. It detects C:\msys64\ucrt64\bin\gtkwave.exe or GTKWave on PATH; set GTKWAVE_EXE for another location. Press F if needed to fit the time range. Creation dates are excluded when comparing the original VCD fingerprints. New terminal instrumentation does not change the original waveform experiments.

## Outputs and setup

- results/quick_summary.csv: selected verification jobs.
- results/verification_summary.csv: full historical regression.
- results/single_analysis_summary.csv: six default analysis runs.
- results/analysis/SINGLE_ANALYSIS.md: default one-setting report.
- results/analysis/ANALYSIS.md: optional extended report.
- results/graphs/: separately named single-setting, regression and study PNGs.
- results/waveforms/: original VCD traces and GTKWave layouts.
- results/logs/: build, case and packet-walkthrough logs.
- results/WORKFLOW_QUICK.txt and WORKFLOW_FULL.txt: latest completed workflow status.

Configure compiler/SystemC paths in build.ps1 for another machine; SYSTEMC_ROOT overrides its SystemC path. The configured environment is MSYS2 UCRT64 g++, C++20 and SystemC 3.0.2. Graphs use Windows PowerShell's .NET charting library; Python and matplotlib are not required.

TEST_COVERAGE.md maps legacy cases. Passing selected workloads is not exhaustive correctness. No FPGA/ASIC synthesis, hardware frequency, resource or power result is claimed.

Optional packet views: `-Explain` prints the paragraph explanation, `-Timeline` retains raw state samples, and `-Compact` groups main transport events. The default is the mechanism flow table.

## R6 to R4 timing graphs and matching event waveforms

Run `packet_demo.bat` to execute both modes and automatically regenerate two measured timing graphs:
- `results/graphs/packet_r6_r4_xy.png`
- `results/graphs/packet_r6_r4_west_first.png`

Each graph follows HEAD[0], BODY[1], BODY[2] and TAIL[3] through PE6 injection, R6-to-R7 transmission, R7-to-R4 transmission, R4-to-PE4 transmission and PE4 delivery. The horizontal axis is absolute simulation time in ns. Lines connect measured events; their slopes do not represent physical flit speed. This is one packet without background traffic, not a throughput or saturation study. Both modes have the same measured timing in this experiment.

The same run exports `results/analysis/packet_r6_r4_xy.csv` and `packet_r6_r4_west_first.csv`, and matching VCD/GTKWave layouts in `results/waveforms`. Run `open_waveforms.bat packet_xy_transfers` or `open_waveforms.bat packet_west_first_transfers` to open the original 12-signal event waveforms. Each contains 12 signals: clock, reset, and a transfer pulse plus two-bit flit sequence at each of the five measured points. Transfer pulses last 1 ns to mark successful channel operations; they are event markers, not hardware valid/ready handshakes. Read sequence only when its transfer pulse is high. Sequence 0/1/2/3 identifies HEAD/BODY/BODY/TAIL for this fixed packet. These exports contain no inferred arbitration/reservation probes and are separate from the five original waveform-regression files.

Use `packet_demo.bat -Routing xy` or `-Routing west_first` to refresh just that mode's outputs. Regenerating the graph alone from existing CSVs is possible with `powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\plot_packet.ps1`.

## Router-mechanism waveforms

`packet_demo.bat` now also creates separate 76-signal mechanism VCDs. `open_waveforms.bat packet_xy` and `open_waveforms.bat packet_west_first` open their overview layouts. Start with `open_waveforms.bat packet_xy_r6` to see all R6 signals; substitute r7/r4, or packet_west_first_r6/r7/r4, for other views. All per-router views share the corresponding mechanism VCD.

See MECHANISM_WAVEFORMS.md for interpretation, event timing and the distinction between observations and reconstructions. The earlier five original regression VCDs and the 12-signal channel-only VCDs remain separate.

## Presentation diagrams matching the terminal

Run `generate_packet_graphs.bat` to generate six aligned router diagrams from existing exports (R6, R7 and R4 for both routing modes). Run `open_packet_graphs.bat` to open the local HTML viewer; select routing mode and router at the top. The diagrams are normal PNG images, suitable for presentation slides. They show one row per flit, input acceptance and FIFO occupancy, core request/grant/crossbar activity, per-flit credit consumption, actual output-channel writes, reservation acquisition/release and the sampled credit recovery staircase. Internal reconstructed actions retain an asterisk.

To redraw the diagrams from the existing measured CSV and mechanism VCD exports without running the simulator, use `generate_packet_graphs.bat`. It requires both modes' exports for the full viewer. No Python, internet or GTKWave is needed for these diagrams. Outputs: `results/graphs/packet_explained.html` and `packet_explained_{xy|west_first}_r{6|7|4}.png`. Terminal output and the existing graph/VCD outputs are retained.

## Simplified GTKWave teaching views and complete audit

Run `packet_demo.bat` to refresh packet measurements and automatically generate the 14-row simplified teaching VCDs. It no longer automatically generates the presentation diagrams. Run `generate_teaching_waveforms.bat` to regenerate just these views from existing mechanism VCDs. Open with `open_waveforms.bat clear_xy_r6` or `clear_west_first_r6`; substitute r7/r4 for the other routers. Each view contains four flit-stage rows, readable direction, routing/request/grant/crossbar markers, reservation, FIFO occupancy, credits and returned-credit availability. CORE* and _i are code-based reconstructions; _s are sampled values. FIFO begins at observed channel input acceptance, CORE* at the checked core-transfer edge, SENT at actual channel output. A label's display duration is not a hardware-valid pulse duration.

The complete audit is `results/WAVEFORM_AUDIT.md`. Recheck existing files with `python scripts/audit_waveforms.py` (Python is only needed for this optional audit). The audit checks every VCD/layout and the FST preview, original reference hashes, packet events, simplified-view consistency, congestion decision and credit histories. Original single-router packet/credit layouts are supplied for `open_waveforms.bat router_packet` and `router_credit`.
