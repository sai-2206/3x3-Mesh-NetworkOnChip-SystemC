# R6 to R4 evaluator packet walkthrough

Run packet_demo.bat in the VS Code terminal. The testbench executes a fresh mesh simulation for each routing mode and prints successful channel operations, not an assumed route.

## Reading the output

- [t=60 ns] is absolute simulation time, not wall-clock time or packet latency.
- HEAD[0], BODY[1], BODY[2] and TAIL[3] identify type and sequence within the one packet.
- LINK R6 EAST -> R7 WEST is one inter-router transfer: the sender's EAST output connects to the neighbor's WEST input.
- INJECT means the PE wrote the flit into its local router transport channel.
- ACCEPT means the receiving router wrapper read a transport channel into input staging.
- EJECT means the destination router wrote its LOCAL output toward the destination PE.
- DELIVER means that PE successfully wrote the flit into its external receive FIFO.
- SAMPLE STATE reports observations after clock activity. FIFO=1/4 is one occupied core input-FIFO slot out of four; credits=3/4 is three available sending permissions.
- SAMPLE COMMIT is a newly observed successful HEAD routing decision. legal lists allowed outputs, credits gives the decision's saved credit snapshot, and core_cycle is the local router counter, not the flit sequence or a nanosecond timestamp.

Events interleave because the routers pipeline flits. At 90 ns, TAIL[3] can leave R6 while HEAD[0] leaves R7. They are different flits progressing at different routers during the same clock interval.

The default output is a chronological table with four aligned columns: TIME, FLIT, STATE and DETAILS. States describe the mechanism: PE injection, Input buffering, Enter router FIFO, Routing, Permission check, Request output, Arbitration, Crossbar transfer, Reserve output, Spend credit, Return input slot, Follow reservation, Release output, Send to next router, Send to PE4 and Packet delivery. Each action occupies one line. Internal actions carry `*`: they are reconstructed from unchanged router/wrapper code for this unblocked four-flit experiment, with timing checked against saved HEAD decisions and every flit's post-transfer credit state. They are not separately instrumented probes. Rows at the same timestamp share a clock edge; display order does not specify the scheduling order of different modules. Sending permission rows show later credit recovery at the observation time. Use a terminal at least 112 characters wide to avoid visual wrapping.

Use `packet_demo.bat -Routing xy` to learn XY first, or `packet_demo.bat` for both routing modes. Use `packet_demo.bat -Explain` for the earlier paragraph explanation. Use `packet_demo.bat -Timeline` for the previous chronological four-column trace, or `packet_demo.bat -Compact` for grouped main transfers. The -Timeline, -Compact and -Explain options are mutually exclusive. All views preserve the simulation, measured transfer times and verification checks. Detailed logs have `_timeline` suffixes; compact logs have `_compact` suffixes. The default flow-table log is `results/logs/packet_walkthrough_both.log`.

For the reviewed uncongested run, both modes take the same path: R6=(0,2) EAST to R7=(1,2), then SOUTH to R4=(1,1), then LOCAL to PE4. The code's y coordinate increases northward.

| Flit | PE6 injects | R6 EAST link transmits | R7 SOUTH link transmits | R4 LOCAL ejects | PE4 delivers to receive FIFO |
|---|---:|---:|---:|---:|---:|
| HEAD 0 | 30 ns | 60 ns | 90 ns | 120 ns | 130 ns |
| BODY 1 | 40 ns | 70 ns | 100 ns | 130 ns | 140 ns |
| BODY 2 | 50 ns | 80 ns | 110 ns | 140 ns | 150 ns |
| TAIL 3 | 60 ns | 90 ns | 120 ns | 150 ns | 160 ns |

These are successful FIFO-channel operation times. Input-staging acceptance and sampled FIFO/credit states are printed separately. A sample at 55 ns observes earlier clock activity; it does not introduce a new clock edge or pipeline stage.

Packet latency is successful HEAD injection to successful TAIL delivery: (160 - 30) ns / 10 ns per cycle = 13 cycles. The four-flit packet has ID 66, source 6, destination 4, NORMAL QoS and payloads 0xA5000000 through 0xA5000003. All 72 encoded bits and the ordered stages of each flit are checked.

XY has only EAST as the initial candidate. West-First has EAST and SOUTH, each with four credits; EAST wins its tie priority. Adaptive capability therefore does not require these uncongested paths to differ.

The separate controlled router-only example consumes all EAST credits while withholding downstream dequeue notifications. With EAST=0 and SOUTH=4, XY waits; West-First can transfer the target HEAD SOUTH. It stops after checking this local decision. Do not describe it as complete delivery through R6 -> R3 -> R4.

The existing router, PE, FIFO, routing and credit implementations are unchanged. A testbench-only sc_fifo subclass observes successful transport operations. Full measured output is saved to results/logs/packet_walkthrough_both.log. Injection probability and seed apply to the separate synthetic-traffic analysis, not this explicitly constructed packet.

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
