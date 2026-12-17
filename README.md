# 3×3 Mesh Network-on-Chip Using SystemC

A cycle-accurate **3×3 2D Mesh Network-on-Chip (NoC)** simulator, verification suite, and waveform/traffic analyzer written in **C++20 / SystemC 3.0.2** (with an accompanying Python cycle-accurate extension suite). The repository preserves the frozen `v1.0` baseline (all 21 implementation headers in `include/` and 3 SystemC testbenches in `src/`) alongside the **QCA-WF** (`v2.0`) QoS-aware and 2-hop congestion-aware adaptive routing extension in `novelty/`.

> **Frozen baseline integrity:** All 21 implementation headers in `include/` remain byte-for-byte identical to `v1.0` (`scripts/verify_headers.ps1`). See [DESIGN_FREEZE.md](DESIGN_FREEZE.md) and run `verify_design_lock.bat` to verify integrity.

---

## Architecture Overview

- **Topology:** 3×3 2D mesh (`R0`–`R8`, coordinates `(x, y)` with `router_id = y * 3 + x`), 9 routers and 9 Processing Elements (`PE0`–`PE8`).
- **Router Microarchitecture (`RouterCore` / `SystemCRouter`):**
  - **5 bidirectional ports:** `LOCAL (0)`, `NORTH (1)`, `EAST (2)`, `SOUTH (3)`, `WEST (4)`.
  - **Input buffering:** 4-entry `InputFIFO` per input port (`FIFO_DEPTH = 4`).
  - **5×5 Crossbar & Wormhole Reservations:** `HEAD` flits acquire an entry in `OutputReservationTable`; `BODY` flits follow the established reservation; `TAIL` flits release it.
  - **Atomic 4-Stage Credit Flow Control (`CreditManager`):** Enforces conservation on every clock cycle:
    $$\text{available\_credits} + \text{fifo\_occupancy} + \text{forward\_pending} + \text{return\_pending} = 4$$
- **72-Bit Flit Format (`include/flit.h`):**

| Bits | Width | Field | Description |
|---:|---:|---|---|
| `71:70` | 2 | `FlitType` | `HEAD (00)`, `BODY (01)`, `TAIL (10)`, `INVALID (11)` |
| `69:54` | 16 | `packet_id` | Unique packet identifier |
| `53:50` | 4 | `source` | Source router/PE ID (`0..8`) |
| `49:46` | 4 | `destination` | Destination router/PE ID (`0..8`) |
| `45:38` | 8 | `sequence` | Flit sequence (`0` for `HEAD`, `> 0` for `BODY`/`TAIL`) |
| `37:36` | 2 | `QoS` | `LOW (00)`, `NORMAL (01)`, `HIGH (10)`, `CRITICAL (11)` |
| `35:4` | 32 | `payload` | 32-bit data payload |
| `3:0` | 4 | `reserved` | Reserved (validated as `0`) |

---

## Algorithms Used

### 1. Deterministic XY Routing (`RoutingMode::XY`, `include/routing.h`)
Dimension-ordered minimal routing that eliminates cyclic channel dependencies (deadlock-free by turn prohibition from Y to X):
- Let $\Delta x = x_{\text{dst}} - x_{\text{cur}}$ and $\Delta y = y_{\text{dst}} - y_{\text{cur}}$.
- If $\Delta x > 0 \rightarrow$ route `EAST`; if $\Delta x < 0 \rightarrow$ route `WEST`.
- Only when $\Delta x = 0$: if $\Delta y > 0 \rightarrow$ route `NORTH`; if $\Delta y < 0 \rightarrow$ route `SOUTH`.
- When $\Delta x = 0$ and $\Delta y = 0 \rightarrow$ eject via `LOCAL`.
- **Trade-off:** Simple and predictable, but always traverses the same X-then-Y path even when an alternate minimal path is uncongested.

### 2. Credit-Aware Partially Adaptive West-First Routing (`RoutingMode::WEST_FIRST`, `include/routing.h`, `include/router.h`)
Implements the **Glass & Ni (1992) West-First** deadlock-free turn model combined with 1-hop credit lookahead and **Round-Robin** arbitration:
- **Turn Restrictions (`compute_route`):**
  - If $\Delta x < 0$ (destination is west): `WEST` must be taken first. Turns `NORTH → WEST` and `SOUTH → WEST` are prohibited (`RouteStatus::INVALID_TURN`).
  - If $\Delta x \ge 0$: minimal candidates are `EAST` (if $\Delta x > 0$) and `NORTH`/`SOUTH` (if $\Delta y \ne 0$), giving adaptivity in the east/north/south quadrants without creating cycles.
- **1-Hop Credit Selection (`select_candidate`):** Filters legal candidates to unreserved ports with `available_credits > 0`, picks the port with the highest immediate downstream credits, and breaks equal-credit ties using fixed priority `EAST > NORTH > SOUTH > WEST`.
- **Output Arbitration (`RoundRobinArbiter`):** Grants one requesting input per output port in rotating order and advances the priority pointer upon `HEAD` commit.
- **Observed Limitation (`v1.0`):** Under heavy hotspot congestion (e.g., `PE4`), 1-hop credit visibility cannot detect downstream stalls 2 hops away, static `EAST > NORTH > SOUTH > WEST` tie-breaking adds directional bias, and `QoS` bits in `flit.h` are unused.

### 3. QCA-WF: QoS-Aware & 2-Hop Regional-Congestion-Aware West-First (`novelty/`)
Extends the `v1.0` architecture (`QCARouterCore` / `SystemCQCAMesh`) while preserving Glass & Ni West-First deadlock freedom, wormhole reservations, and the 4-stage credit invariant:
1. **4-Bit Regional Congestion Index (`CongestionMonitor`, `novelty/include/congestion_monitor.h`):**
   Each router computes a 4-bit congestion metric (`0..15`) every cycle and exchanges it with neighbors over sideband telemetry:
   $$\text{local} = \min\!\big(15,\; \text{total\_fifo\_occ} + 2 \cdot \text{stalled\_outputs}\big), \qquad \text{RCI} = \min\!\left(15,\; \text{local} + \left\lfloor \frac{\overline{\text{neighbor\_RCI}}}{2} \right\rfloor\right)$$
   This exposes 2-hop backpressure before immediate 1-hop credits hit zero.
2. **QoS-Sensitive Port Scoring & Cycle-Rotating Tie-Breaking (`novelty/include/qca_router.h`):**
   Eligible West-First candidates are scored as:
   $$\text{Score}(p, \text{qos}) = 8 \cdot \text{credits}[p] - (4 + 2 \cdot \text{qos}) \cdot \text{neighbor\_RCI}[p] - 3 \cdot \text{pending\_load}[p]$$
   using a cycle-rotating cursor (`cycle % 4`) instead of fixed directional priority. Higher-`QoS` packets detour more aggressively around congested 2-hop paths.
3. **Starvation-Free QoS Aging Arbiter & Congestion-Gated Admission (`novelty/include/qos_arbiter.h`):**
   - Activates the 2-bit `QoS` field (`LOW`, `NORMAL`, `HIGH`, `CRITICAL`) during `HEAD` arbitration using effective priority:
     $$\text{eff\_prio}(i) = \text{base\_qos}(i) + \left\lfloor \frac{\text{wait\_cycles}(i)}{16} \right\rfloor$$
     with round-robin tie-breaking, guaranteeing bounded wait times (zero starvation for `LOW` flows).
   - When `local_rci >= 8` and `LOCAL` FIFO occupancy `>= 2`, new `LOW` `HEAD` injections wait at the NI boundary so 2 buffer slots remain available to prevent Head-of-Line blocking of `CRITICAL` packets.

### 4. Router 6-Phase Clock Cycle (`RouterCore::tick` / `QCARouterCore::tick`)
1. **Request Generation:** Reserved `BODY`/`TAIL` flits request their locked output; unreserved `HEAD` flits run routing + candidate selection.
2. **Output Arbitration:** Independent per-output arbiter grants at most one input per output.
3. **Crossbar Transfer:** `5×5` non-blocking crossbar routes granted flits from input FIFO heads.
4. **Commit & Reservations:** Dequeues granted flits, returns upstream credits, acquires reservations on `HEAD`, releases reservations on `TAIL`.
5. **Ingress FIFO Writes:** Accepts newly offered flits into freed/available FIFO slots.
6. **Credit Pipeline & Telemetry:** Advances `CreditManager::cycle()` atomically and updates RCI.

---

## Performance Summary

### `v1.0` Single-Setting Comparison (`probability = 0.10`, `seed = 101`, `2000` cycles, `PE4` hotspot)
| Traffic | Routing | Packets | Average cycles | P95 cycles | Drain cycles |
|---|---|---:|---:|---:|---:|
| uniform | XY | 1276 | 17.163 | 31 | 25 |
| uniform | West-First | 1276 | 17.174 | 30 | 25 |
| hotspot | XY | 1292 | 85.1656 | 205 | 5769 |
| hotspot | West-First | 1292 | 92.4706 | 205 | 5764 |
| transpose | XY | 1292 | 17.1741 | 36 | 65 |
| transpose | West-First | 1292 | 14.9102 | 36 | 27 |

### `QCA-WF` Mixed-QoS Benchmark (3-seed averages, 15% `CRITICAL`, 20% `HIGH`, 40% `NORMAL`, 25% `LOW`)
| Pattern | Prob | Mode | Overall Mean | CRITICAL Mean | CRITICAL P95 | LOW Mean | RCI Detours | Aged Promotions |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| uniform | 0.30 | XY (v1.0) | 11.20 | 11.78 | 25.33 | 11.22 | 0 | 0 |
| uniform | 0.30 | West-First (v1.0) | 12.03 | 12.19 | 27.33 | 12.14 | 0 | 0 |
| uniform | 0.30 | **QCA-WF (v2.0)** | **11.13** | **9.39** | **17.00** | 13.12 | 66 | 32 |
| hotspot | 0.20 | XY (v1.0) | 43.54 | 42.28 | 121.33 | 42.09 | 0 | 0 |
| hotspot | 0.20 | West-First (v1.0) | 47.39 | 45.62 | 116.00 | 45.85 | 0 | 0 |
| hotspot | 0.20 | **QCA-WF (v2.0)** | 47.97 | **32.90** | **97.00** | 60.11 | 7 | 943 |
| transpose | 0.20 | XY (v1.0) | 8.84 | 9.10 | 21.00 | 8.76 | 0 | 0 |
| transpose | 0.20 | West-First (v1.0) | 7.40 | 7.44 | 17.00 | 7.38 | 0 | 0 |
| transpose | 0.20 | **QCA-WF (v2.0)** | **7.24** | **6.66** | **11.67** | 8.21 | 96 | 10 |

![Hotspot Per-QoS Latency](novelty/results/qca_qos_latency_comparison.png)
![Load Sweep Comparison](novelty/results/qca_load_sweep_comparison.png)

---

## Repository Structure

| Path | Purpose |
|---|---|
| `include/` | 21 frozen `v1.0` SystemC/C++20 NoC headers (`flit.h`, `routing.h`, `router.h`, `credit_manager.h`, `systemc_mesh.h`, etc.) |
| `src/noc_verification_tb.cpp` | Component tests, integration tests, and shared traffic verification engine |
| `src/noc_manifest_tb.cpp` | Matched traffic analysis (`--compare` 500-cycle baseline and `--study` 150-run sweep) |
| `src/noc_packet_walkthrough_tb.cpp` | Timestamped `R6 -> R7 -> R4 -> PE4` per-flit walkthrough & mechanism VCD export |
| `novelty/` | QCA-WF C++20/SystemC extension (`include/`, `src/`), Python simulator (`sim/`), tests (`tests/`), and benchmark outputs (`results/`) |
| `scripts/` | PowerShell graph/analysis scripts, design-lock & header SHA-256 verifiers, and Python waveform auditor |
| `results/` | Pre-generated `v1.0` CSV summaries, PNG charts, VCD waveforms, GTKWave `.gtkw` layouts, and audit reports |
| `.github/workflows/ci.yml` | Automated CI: `v1.0` design-lock check, Python QCA-WF verification, and portable SystemC build |

---

## Build & Run Commands

### Windows (`v1.0` MSYS2 UCRT64 + SystemC 3.0.2 Workflows)
Set `$env:SYSTEMC_ROOT` if SystemC is installed in a custom path (defaults to `build.ps1`), then run in PowerShell:

```powershell
.\run_all.bat          # Quick verification + single-setting analysis + packet walkthrough + 5 VCDs
.\run_quick.bat        # Same default quick workflow
.\run_full.bat         # All 57 historical regression jobs + 150-run study + baseline verification
.\run_analysis.bat     # 6 matched traffic runs (p=0.10, seed=101, 2000 cycles)
.\run_analysis.bat -Extended  # Full 150-run multi-seed, multi-load study
.\packet_demo.bat      # R6-to-R4 packet walkthrough for XY and West-First + timing graphs/VCDs
.\verify_design_lock.bat      # Verify SHA-256 integrity of frozen v1.0 files
```

Add `-SkipBuild` to reuse precompiled binaries. Use `.\open_waveforms.bat` (or `.\open_waveforms.bat clear_xy_r6`, `mesh_packet`, `mesh_credit`, `congestion`) to launch GTKWave, and `.\generate_packet_graphs.bat` / `.\open_packet_graphs.bat` for presentation diagrams.

### Cross-Platform (`QCA-WF` Extension & CMake)

```powershell
# Python unit tests + cycle-accurate benchmark + PNG chart generation
python -m unittest -v novelty/tests/test_novelty.py
python novelty/sim/qca_noc_sim.py --verify

# Portable C++20 / SystemC build (Linux, macOS, or Windows)
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target noc_qca_novelty_tb
./bin/noc_qca_novelty_tb --verify
```

---

## Further Documentation & Scope Notes

- [PACKET_WALKTHROUGH.md](PACKET_WALKTHROUGH.md) — Detailed `R6 -> R4` flit-by-flit walkthrough and router-only congestion check.
- [MECHANISM_WAVEFORMS.md](MECHANISM_WAVEFORMS.md) — 76-signal mechanism VCD and simplified 14-row teaching waveform guide.
- [TEST_COVERAGE.md](TEST_COVERAGE.md) — Mapping of the 38 legacy test cases into the consolidated testbenches.
- [novelty/README.md](novelty/README.md) — Mathematical formulation and detailed benchmark breakdown for QCA-WF.
- [results/WAVEFORM_AUDIT.md](results/WAVEFORM_AUDIT.md) — Complete audit of the 15 VCD traces and 21 GTKWave layouts.
- **Scope boundary:** All latency, throughput, and waveform figures come from cycle-accurate SystemC/C++20 and Python simulation models; no RTL synthesis, FPGA/ASIC timing closure, area, or power measurements are claimed.
