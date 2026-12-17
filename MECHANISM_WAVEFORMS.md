# Reading the R6-to-R4 mechanism waveforms

Generate fresh files with `packet_demo.bat`. Close old GTKWave windows before reopening the updated files.

Start with one router:

```powershell
.\open_waveforms.bat packet_xy_r6
.\open_waveforms.bat packet_xy_r7
.\open_waveforms.bat packet_xy_r4
.\open_waveforms.bat packet_west_first_r6
.\open_waveforms.bat packet_west_first_r7
.\open_waveforms.bat packet_west_first_r4
```

`packet_xy` and `packet_west_first` show overview layouts. The 76-signal VCD contains all three routers; each router layout selects only its relevant signals plus clock/reset/mode and PE endpoints. The original channel-only layouts are still available as `packet_xy_transfers` and `packet_west_first_transfers`.

## The three kinds of signal

| Prefix | Meaning |
|---|---|
| observed | An actual successful FIFO-channel read or write recorded by the testbench. |
| sampled | A public getter or saved HEAD route observed after clock activity, on the 5 ns observation grid. |
| inferred | An internal action reconstructed from the unchanged wrapper/core code for this specific unblocked run. This is not a separately probed internal signal. |

Event pulses last 1 ns for visibility. They do not represent hardware valid/ready pulse widths or phase durations. Read flit sequence/type alongside the associated event pulse; a retained value alone does not indicate a transfer. Unknown values before the first observation are shown as x.

Arbitration is represented by the inferred successful grant event, not a separately measured arbitration-start time. Request, grant, crossbar and reservation updates occur within one core tick. Do not interpret them as separate clock stages. FIFO occupancy and available credits are sampled 5 ns after that edge; the observation time does not add a pipeline stage.

The reconstruction checks each transfer's following-edge output-channel write against the observed HEAD decision and the post-transfer credit state. It also checks the one-edge separation between input acceptance and core transfer. It fails rather than export this interpretation if those conditions do not hold. It is not intended for arbitrary blocked workloads.

## R6 example: XY

| Time | What to look for |
|---|---|
| 30 ns | PE6 injection pulse, sequence 0 (HEAD). |
| 40 ns | R6 observed input FIFO read and inferred core FIFO entry for HEAD. |
| 45 ns | R6 LOCAL FIFO occupancy sample becomes 1. |
| 50 ns | Inferred HEAD routing, output request, grant and crossbar pulses. Output reservation becomes 1; spend-credit and queue-upstream-return pulses occur. |
| 55 ns | Committed HEAD route is observed: output 2 (EAST), legal mask 4 (EAST only), EAST credits 3. |
| 60 ns | HEAD is actually written from R6 EAST toward R7 WEST. BODY[1] has its inferred core transfer at the same edge. |
| 70 ns | BODY[1] leaves R6; BODY[2] has its core transfer. |
| 80 ns | BODY[2] leaves R6; TAIL crosses the core and releases R6's output reservation. |
| 85 ns | EAST credits sample is 0. |
| 90 ns | TAIL leaves R6 EAST. |
| 115/125/135/145 ns | Returned-credit availability pulses coincide with available-credit samples increasing 1/2/3/4. |

R7 and R4 show the same mechanisms at later times. R7 HEAD core transfer is at 80 ns, through WEST to SOUTH; R4 HEAD core transfer is at 110 ns, through NORTH to LOCAL. PE4's four delivery pulses occur at 130, 140, 150 and 160 ns. Packet latency is (160-30)/10 = 13 cycles. Later credit recovery does not extend delivery latency.

FIFO occupancy can stay at 1 while different flits pass through it because a pop and replacement push can happen in the same tick. Use sequence/type and transfer pulses to identify the flit.

## Codes

- Sequence 0/1/2/3 = HEAD/BODY/BODY/TAIL in packet 66.
- Flit type 0/1/2 = HEAD/BODY/TAIL.
- Output 0/1/2/3/4 = LOCAL/NORTH/EAST/SOUTH/WEST.
- Legal-candidate mask weights: LOCAL=1, NORTH=2, EAST=4, SOUTH=8, WEST=16. Add weights for multiple legal choices.
- Routing mode 0=XY, 1=West-First.

At R6, XY has legal mask 4. West-First has mask 12 (EAST+SOUTH). Both choose output 2 (EAST) because the West-First candidates have equal credits and EAST has tie priority. Thus identical movement is expected here. These waveforms cannot establish an adaptive performance advantage. The separate controlled congestion experiment is needed to show a changed choice when EAST has no credits.

Queued upstream credit return and received downstream credit availability are different events, for different neighboring buffers. The inferred upstream-return pulse marks a slot freed in this router. The sampled returned-credit-available pulse marks a later increase in this router's permission to send downstream; it does not identify an individual credit-return-channel handshake.

## Evidence and limitations

The simulation and export are in `src/noc_packet_walkthrough_tb.cpp`. The unchanged `include/systemc_router.h` queues core outputs and flushes them on the following edge; `include/router.h` implements request generation, arbitration, crossbar transfer, commit/reservation changes and credit updates. No internal arbitration/reservation getters were added. These educational waveform exports combine observed events, sampled state and explicitly named reconstructions; they are not RTL waveforms or physical implementation measurements.
