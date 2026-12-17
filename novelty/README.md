# QCA-WF (`v2.0` Novelty Extension): QoS-Aware & 2-Hop Regional-Congestion-Aware West-First NoC

## Why `v1.0` Lacked Architectural Novelty

The frozen `v1.0` baseline implements two standard textbook routing algorithms on a 3×3 2D mesh:
1. **Deterministic XY routing**
2. **1-hop credit-aware West-First routing** (Glass & Ni 1992 turn model + local downstream credit tie-breaking with fixed `EAST > NORTH > SOUTH > WEST` priority)

Inspecting `v1.0`'s own `results/analysis/ANALYSIS.md` and `include/` headers exposes three concrete limitations:
- **Hotspot degradation**: Standard credit-aware West-First performs *worse* than deterministic XY on Hotspot PE4 (`91.63` vs `85.34` cycles at `p=0.20`, worse in 5/5 seeds) and Uniform (`25.33` vs `24.02` cycles at `p=0.20`) because 1-hop credit lookahead cannot see downstream congestion 2 hops away and static `EAST > NORTH > SOUTH > WEST` tie-breaking creates directional funneling.
- **Dormant QoS bits**: `include/flit.h` defines `QoS` (`LOW=0`, `NORMAL=1`, `HIGH=2`, `CRITICAL=3`) in bits `[37:36]`, yet `router.h` and `arbiter.h` ignore `get_qos(flit)` completely.
- **Head-of-Line (HoL) hotspot blocking**: Under shared 4-entry wormhole input FIFOs, `LOW` hotspot floods trap `CRITICAL` packets behind congested queues.

## What QCA-WF (`v2.0`) Introduces

All `v1.0` invariants remain intact (deadlock-free Glass & Ni West-First turn restrictions, wormhole `OutputReservationTable` atomicity, and `CreditManager`'s `available + occupancy + forward_pending + return_pending == 4`). QCA-WF adds three coordinated microarchitectural mechanisms:

1. **4-Bit Regional Congestion Index (`CongestionMonitor`)** (`novelty/include/congestion_monitor.h`):
   Each router summarizes local FIFO occupancy and stalled output ports (`local = min(15, occ + 2 * stalled)`) plus damped neighbor RCI (`RCI = min(15, local + mean(neighbor_RCI) / 2)`), propagated over a 4-bit sideband channel so upstream routers detect 2-hop backpressure before immediate credits reach zero.
2. **QoS-Sensitive Adaptive Port Scoring & Symmetric Tie-Breaking** (`novelty/include/qca_router.h`):
   Legal minimal West-First candidates are scored as:
   $$\text{Score}(p, \text{qos}) = 8 \cdot \text{credits}[p] - (4 + 2 \cdot \text{qos}) \cdot \text{neighbor\_RCI}[p] - 3 \cdot \text{pending\_load}[p]$$
   with a cycle-rotating search cursor (`cycle % 4`) eliminating fixed directional bias.
3. **Starvation-Free QoS Aging Arbiter + Congestion-Gated Admission** (`novelty/include/qos_arbiter.h`, `qca_router.h`):
   `HEAD` flits arbitrate by effective priority $\text{eff\_prio} = \text{base\_qos} + \lfloor \text{wait\_cycles} / 16 \rfloor$ with round-robin tie-breaking, guaranteeing bounded wait times (zero starvation for `LOW`). When `local_rci >= 8` and `LOCAL` FIFO occupancy `>= 2`, new `LOW` `HEAD` injections defer at the NI boundary to preserve 2 FIFO slots for `HIGH`/`CRITICAL` traffic.

## Measured Results (Cycle-Accurate Benchmark Suite)

Evaluated via `novelty/sim/qca_noc_sim.py` across 3 seeds (`101, 202, 303`), 3 traffic patterns (`uniform`, `hotspot`, `transpose`), and mixed QoS flows (`15% CRITICAL`, `20% HIGH`, `40% NORMAL`, `25% LOW`):

| Pattern | Prob | Mode | Overall Mean | CRITICAL Mean | CRITICAL P95 | LOW Mean | RCI Detours | Aged Promotions |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| uniform | 0.30 | XY (v1.0) | 11.20 | 11.78 | 25.33 | 11.22 | 0 | 0 |
| uniform | 0.30 | West-First (v1.0) | 12.03 | 12.19 | 27.33 | 12.14 | 0 | 0 |
| uniform | 0.30 | **QCA-WF (v2.0)** | **11.13** | **9.39** | **17.00** | 13.12 | 66 | 32 |
| hotspot | 0.20 | XY (v1.0) | 43.54 | 42.28 | 121.33 | 42.09 | 0 | 0 |
| hotspot | 0.20 | West-First (v1.0) | 47.39 | 45.62 | 116.00 | 45.85 | 0 | 0 |
| hotspot | 0.20 | **QCA-WF (v2.0)** | 47.97 | **32.90** | **97.00** | 60.11 | 7 | 943 |
| hotspot | 0.30 | XY (v1.0) | 43.25 | 38.93 | 114.67 | 43.36 | 0 | 0 |
| hotspot | 0.30 | West-First (v1.0) | 47.64 | 44.18 | 105.00 | 48.04 | 0 | 0 |
| hotspot | 0.30 | **QCA-WF (v2.0)** | 47.84 | **28.71** | **91.00** | 61.49 | 3 | 1169 |
| transpose | 0.20 | XY (v1.0) | 8.84 | 9.10 | 21.00 | 8.76 | 0 | 0 |
| transpose | 0.20 | West-First (v1.0) | 7.40 | 7.44 | 17.00 | 7.38 | 0 | 0 |
| transpose | 0.20 | **QCA-WF (v2.0)** | **7.24** | **6.66** | **11.67** | 8.21 | 96 | 10 |

Generated artifacts:
- `novelty/results/qca_benchmark_runs.csv`
- `novelty/results/qca_benchmark_summary.csv`
- `novelty/results/qca_qos_latency_comparison.png`
- `novelty/results/qca_hotspot_tail_latency.png`
- `novelty/results/qca_load_sweep_comparison.png`

## Running Locally & in CI

```powershell
# Python unit tests + cycle-accurate benchmark + PNG generation
python -m unittest -v novelty/tests/test_novelty.py
python novelty/sim/qca_noc_sim.py --verify

# Portable C++20 / SystemC build (requires CMake + SystemC 3.0.x)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target noc_qca_novelty_tb
./bin/noc_qca_novelty_tb --verify
```
