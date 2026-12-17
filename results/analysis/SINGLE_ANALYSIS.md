# Six combinations at one repeatable setting

Packet-start probability: 0.1; seed: 101; generation cycles: 2000. Four-flit packets, 10 ns clock, hotspot PE4.

| Traffic | Routing | Packets | Average cycles | P95 cycles | Drain cycles | Manifest backpressure |
|---|---|---:|---:|---:|---:|---:|
| uniform | XY | 1276 | 17.163 | 31 | 25 | 0 |
| uniform | West-First | 1276 | 17.174 | 30 | 25 | 0 |
| hotspot | XY | 1292 | 85.1656 | 205 | 5769 | 46510 |
| hotspot | West-First | 1292 | 92.4706 | 205 | 5764 | 46324 |
| transpose | XY | 1292 | 17.1741 | 36 | 65 | 0 |
| transpose | West-First | 1292 | 14.9102 | 36 | 27 | 0 |

Each routing pair replays an identical offered manifest. This one-seed, one-probability experiment is suitable for demonstration and a comparison at the stated setting. It does not establish performance across random seeds, loads, packet lengths or traffic applications.
Latency measures successful PE HEAD injection to destination TAIL delivery and excludes earlier source-queue waiting. Inspect drain duration and backpressure too. The figures are finite-run results, not steady-state saturation throughput.
The separate run_analysis.bat -Extended command retains the optional multi-seed, multi-load study. The old multi-seed report remains ANALYSIS.md; this report is SINGLE_ANALYSIS.md to keep the two result sets distinct.
