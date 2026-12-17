"""Cycle-accurate 3x3 Mesh NoC simulator comparing v1.0 baselines (XY, West-First)
against v2.0 QCA-WF (QoS-Aware & 2-Hop Regional-Congestion-Aware West-First).

Models:
  - 3x3 2D mesh, 5-port wormhole routers, 4-entry input FIFOs
  - Atomic 4-state credit accounting (available + occupancy + forward + return == 4)
  - Glass & Ni West-First turn restrictions (deadlock-free)
  - QoS-aware aging arbitration + 2-hop Regional Congestion Index (RCI) scoring
"""

from __future__ import annotations

import argparse
from collections import deque
import csv
from dataclasses import dataclass, field
from enum import IntEnum
from pathlib import Path
import random
import statistics
from typing import Dict, List, Optional, Tuple


class Port(IntEnum):
    LOCAL = 0
    NORTH = 1
    EAST = 2
    SOUTH = 3
    WEST = 4


class FlitType(IntEnum):
    HEAD = 0
    BODY = 1
    TAIL = 2


class QoS(IntEnum):
    LOW = 0
    NORMAL = 1
    HIGH = 2
    CRITICAL = 3


class Mode(IntEnum):
    XY = 0
    WEST_FIRST = 1
    QCA_WF = 2


MODE_LABELS = {
    Mode.XY: "XY (v1.0)",
    Mode.WEST_FIRST: "West-First (v1.0)",
    Mode.QCA_WF: "QCA-WF (v2.0 Novelty)",
}

DIRECTIONAL_PRIORITY = (Port.EAST, Port.NORTH, Port.SOUTH, Port.WEST)
FIFO_DEPTH = 4
MESH_SIZE = 3
NUM_ROUTERS = MESH_SIZE * MESH_SIZE


def get_coords(router_id: int) -> Tuple[int, int]:
    return router_id % MESH_SIZE, router_id // MESH_SIZE


def get_neighbor(router_id: int, port: Port) -> int:
    x, y = get_coords(router_id)
    if port == Port.NORTH and y + 1 < MESH_SIZE:
        return (y + 1) * MESH_SIZE + x
    if port == Port.EAST and x + 1 < MESH_SIZE:
        return y * MESH_SIZE + (x + 1)
    if port == Port.SOUTH and y - 1 >= 0:
        return (y - 1) * MESH_SIZE + x
    if port == Port.WEST and x - 1 >= 0:
        return y * MESH_SIZE + (x - 1)
    return -1


def opposite_port(port: Port) -> Port:
    if port == Port.NORTH:
        return Port.SOUTH
    if port == Port.SOUTH:
        return Port.NORTH
    if port == Port.EAST:
        return Port.WEST
    if port == Port.WEST:
        return Port.EAST
    return Port.LOCAL


def compute_legal_candidates(
    router_id: int, destination: int, input_port: Port, mode: Mode
) -> List[Port]:
    if router_id == destination:
        return [Port.LOCAL]
    cx, cy = get_coords(router_id)
    dx_pos, dy_pos = get_coords(destination)
    dx = dx_pos - cx
    dy = dy_pos - cy

    if mode == Mode.XY:
        if dx > 0:
            return [Port.EAST]
        if dx < 0:
            return [Port.WEST]
        if dy > 0:
            return [Port.NORTH]
        if dy < 0:
            return [Port.SOUTH]
        return []

    # West-First (both v1.0 West-First and v2.0 QCA-WF enforce Glass & Ni turn rules)
    if dx < 0:
        if input_port in (Port.NORTH, Port.SOUTH):
            return []
        return [Port.WEST]
    cands: List[Port] = []
    if dx > 0 and get_neighbor(router_id, Port.EAST) >= 0:
        cands.append(Port.EAST)
    if dy > 0 and get_neighbor(router_id, Port.NORTH) >= 0:
        cands.append(Port.NORTH)
    elif dy < 0 and get_neighbor(router_id, Port.SOUTH) >= 0:
        cands.append(Port.SOUTH)
    return cands


@dataclass(frozen=True)
class Flit:
    flit_type: FlitType
    packet_id: int
    source: int
    destination: int
    seq: int
    qos: QoS


@dataclass
class PacketSpec:
    packet_id: int
    source: int
    destination: int
    qos: QoS
    gen_cycle: int
    length: int = 4


@dataclass
class CreditState:
    depth: int = FIFO_DEPTH
    available: int = FIFO_DEPTH
    occupancy: int = 0
    forward_pending: int = 0
    return_pending: int = 0

    def verify(self) -> None:
        total = self.available + self.occupancy + self.forward_pending + self.return_pending
        if total != self.depth:
            raise AssertionError(
                f"Credit invariant violated: {self.available}+{self.occupancy}+"
                f"{self.forward_pending}+{self.return_pending} != {self.depth}"
            )


class QoSAgingArbiter:
    def __init__(self, aging_threshold: int = 16) -> None:
        self.aging_threshold = aging_threshold
        self.pointer = 0
        self.aged_promotions = 0

    def select(
        self,
        requests: List[bool],
        qos_list: List[QoS],
        wait_cycles: List[int],
        use_qos: bool,
    ) -> Optional[int]:
        best_idx: Optional[int] = None
        best_prio = -1
        best_promoted = False
        for offset in range(5):
            idx = (self.pointer + offset) % 5
            if not requests[idx]:
                continue
            if not use_qos:
                return idx
            base = int(qos_list[idx])
            eff = base + (wait_cycles[idx] // self.aging_threshold)
            if best_idx is None or eff > best_prio:
                best_idx = idx
                best_prio = eff
                best_promoted = eff > base
        if best_idx is not None and best_promoted:
            self.aged_promotions += 1
        return best_idx

    def commit(self, granted: Optional[int]) -> None:
        if granted is not None:
            self.pointer = (granted + 1) % 5


class RouterNode:
    def __init__(self, router_id: int, mode: Mode, aging_threshold: int = 16) -> None:
        self.router_id = router_id
        self.mode = mode
        self.input_fifos: List[deque[Flit]] = [deque() for _ in range(5)]
        self.head_wait_cycles = [0] * 5
        self.arbiters = [QoSAgingArbiter(aging_threshold=aging_threshold) for _ in range(5)]
        self.reservations: List[Optional[Tuple[int, int]]] = [None] * 5  # (input_port, packet_id)
        self.credits = [CreditState() for _ in range(5)]
        self.neighbor_rci = [0] * 5
        self.local_rci = 0
        self.active_neighbors = sum(1 for p in DIRECTIONAL_PRIORITY if get_neighbor(router_id, p) >= 0)

        # Statistics
        self.head_decisions = 0
        self.rci_detours = 0
        self.qos_preemptions = 0
        self.protocol_errors = 0

    def find_reserved_output(self, input_port: int, packet_id: int) -> int:
        for out in range(5):
            res = self.reservations[out]
            if res is not None and res[0] == input_port:
                if res[1] != packet_id:
                    return -2
                return out
        return -1

    def select_output(self, candidates: List[Port], qos: QoS, pending_load: List[int], cycle: int) -> Optional[Port]:
        usable: List[Tuple[Port, int]] = []
        for p in DIRECTIONAL_PRIORITY:
            if p not in candidates:
                continue
            out = int(p)
            if self.reservations[out] is not None:
                continue
            avail = self.credits[out].available
            if avail <= 0:
                continue
            usable.append((p, avail))

        if not usable:
            return None

        if self.mode != Mode.QCA_WF:
            # v1.0: highest 1-hop available credits, fixed EAST > NORTH > SOUTH > WEST tie-break
            best_port, best_avail = usable[0]
            for p, avail in usable[1:]:
                if avail > best_avail:
                    best_port, best_avail = p, avail
            return best_port

        # v2.0 QCA-WF: 2-hop RCI + QoS sensitivity + cycle-rotating tie-breaking
        rci_weight = 4 + 2 * int(qos)
        credit_weight = 8
        load_weight = 3
        usable_map = {p: avail for p, avail in usable}
        one_hop_best = max(usable, key=lambda kv: kv[1])[0]

        best_port = None
        best_score = -10**9
        start = cycle % 4
        for offset in range(4):
            p = DIRECTIONAL_PRIORITY[(start + offset) % 4]
            if p not in usable_map:
                continue
            out = int(p)
            avail = usable_map[p]
            score = (
                credit_weight * avail
                - rci_weight * self.neighbor_rci[out]
                - load_weight * pending_load[out]
            )
            if best_port is None or score > best_score:
                best_port = p
                best_score = score

        if best_port is not None and best_port != one_hop_best:
            self.rci_detours += 1
        return best_port


def build_manifest(pattern: str, probability: float, seed: int, gen_cycles: int = 1000) -> List[PacketSpec]:
    rng = random.Random(seed)
    packets: List[PacketSpec] = []
    pid = 1
    active_until = [0] * NUM_ROUTERS

    for cycle in range(gen_cycles):
        for src in range(NUM_ROUTERS):
            if cycle < active_until[src]:
                continue
            if rng.random() >= probability:
                continue

            if pattern == "uniform":
                dst = rng.randrange(NUM_ROUTERS)
            elif pattern == "hotspot":
                dst = 4 if rng.random() < 0.70 else rng.randrange(NUM_ROUTERS)
            elif pattern == "transpose":
                x, y = get_coords(src)
                dst = x * MESH_SIZE + y
            else:
                raise ValueError(f"Unknown pattern: {pattern}")

            q_draw = rng.random()
            if q_draw < 0.15:
                qos = QoS.CRITICAL
            elif q_draw < 0.35:
                qos = QoS.HIGH
            elif q_draw < 0.75:
                qos = QoS.NORMAL
            else:
                qos = QoS.LOW

            packets.append(PacketSpec(pid, src, dst, qos, cycle, length=4))
            pid += 1
            active_until[src] = cycle + 4
    return packets


def run_simulation(
    mode: Mode,
    manifest: List[PacketSpec],
    max_cycles: int = 20000,
    aging_threshold: int = 16,
) -> Dict[str, object]:
    routers = [RouterNode(r, mode, aging_threshold=aging_threshold) for r in range(NUM_ROUTERS)]
    pe_queues: List[deque[Flit]] = [deque() for _ in range(NUM_ROUTERS)]
    pending_packets: List[List[PacketSpec]] = [[] for _ in range(NUM_ROUTERS)]
    for pkt in manifest:
        pending_packets[pkt.source].append(pkt)
    pe_pkt_idx = [0] * NUM_ROUTERS

    # In-flight link buffers (1-cycle transport) and credit returns (1-cycle return)
    link_flit_pipe: Dict[Tuple[int, Port], Optional[Flit]] = {}
    credit_return_pipe: Dict[Tuple[int, Port], int] = {}

    head_inject_cycle: Dict[int, int] = {}
    tail_recv_cycle: Dict[int, int] = {}
    qos_of_pid: Dict[int, QoS] = {pkt.packet_id: pkt.qos for pkt in manifest}
    recv_seqs: Dict[int, List[int]] = {}
    manifest_backpressure_events = 0

    for cycle in range(max_cycles):
        # 0. Offered manifest feeds PE queues (4-flit burst when PE queue has room)
        for pe in range(NUM_ROUTERS):
            while pe_pkt_idx[pe] < len(pending_packets[pe]):
                pkt = pending_packets[pe][pe_pkt_idx[pe]]
                if pkt.gen_cycle > cycle:
                    break
                if len(pe_queues[pe]) >= 16:
                    manifest_backpressure_events += 1
                    break
                for seq in range(pkt.length):
                    ftype = FlitType.HEAD if seq == 0 else (FlitType.TAIL if seq == pkt.length - 1 else FlitType.BODY)
                    pe_queues[pe].append(Flit(ftype, pkt.packet_id, pkt.source, pkt.destination, seq, pkt.qos))
                pe_pkt_idx[pe] += 1

        # 1. Propagate 2-hop RCI sideband telemetry from previous cycle
        if mode == Mode.QCA_WF:
            for r in range(NUM_ROUTERS):
                for p in DIRECTIONAL_PRIORITY:
                    nbr = get_neighbor(r, p)
                    if nbr >= 0:
                        routers[r].neighbor_rci[int(p)] = routers[nbr].local_rci

        # 2. Deliver returned credits from link return pipes to upstream CreditManagers
        for (r, p), count in list(credit_return_pipe.items()):
            if count > 0:
                c = routers[r].credits[int(p)]
                for _ in range(count):
                    c.return_pending -= 1
                    c.available += 1
                c.verify()
                credit_return_pipe[(r, p)] = 0

        # 3. Deliver in-flight link flits into downstream router input FIFOs
        for (src_r, out_p), flit in list(link_flit_pipe.items()):
            if flit is None:
                continue
            dst_r = get_neighbor(src_r, out_p)
            in_p = opposite_port(out_p)
            if len(routers[dst_r].input_fifos[int(in_p)]) < FIFO_DEPTH:
                routers[dst_r].input_fifos[int(in_p)].append(flit)
                c = routers[src_r].credits[int(out_p)]
                c.forward_pending -= 1
                c.occupancy += 1
                c.verify()
                link_flit_pipe[(src_r, out_p)] = None

        # 4. PE LOCAL injection into router LOCAL FIFO (credit-gated + QoS congestion guard)
        for r in range(NUM_ROUTERS):
            local_fifo = routers[r].input_fifos[int(Port.LOCAL)]
            if pe_queues[r] and len(local_fifo) < FIFO_DEPTH:
                front_flit = pe_queues[r][0]
                gate_low = (
                    mode == Mode.QCA_WF
                    and front_flit.flit_type == FlitType.HEAD
                    and front_flit.qos == QoS.LOW
                    and routers[r].local_rci >= 8
                    and len(local_fifo) >= 2
                )
                if not gate_low:
                    flit = pe_queues[r].popleft()
                    local_fifo.append(flit)
                    if flit.flit_type == FlitType.HEAD:
                        head_inject_cycle[flit.packet_id] = cycle

        # 5. Router tick: request -> arbitration -> crossbar -> commit
        next_link_writes: List[Tuple[int, Port, Flit]] = []
        next_credit_returns: List[Tuple[int, Port]] = []

        for r in range(NUM_ROUTERS):
            node = routers[r]
            requests = [[False] * 5 for _ in range(5)]
            req_qos = [[QoS.NORMAL] * 5 for _ in range(5)]
            pending_load = [1 if node.reservations[out] is not None else 0 for out in range(5)]

            for inp in range(5):
                if not node.input_fifos[inp]:
                    continue
                flit = node.input_fifos[inp][0]
                res_out = node.find_reserved_output(inp, flit.packet_id)
                if res_out == -2:
                    node.protocol_errors += 1
                    continue
                if res_out >= 0:
                    if flit.flit_type == FlitType.HEAD:
                        node.protocol_errors += 1
                        continue
                    if res_out == int(Port.LOCAL) or node.credits[res_out].available > 0:
                        requests[res_out][inp] = True
                        req_qos[res_out][inp] = flit.qos
                    continue

                if flit.flit_type != FlitType.HEAD:
                    node.protocol_errors += 1
                    continue

                if flit.destination == r:
                    local_out = int(Port.LOCAL)
                    if node.reservations[local_out] is None:
                        requests[local_out][inp] = True
                        req_qos[local_out][inp] = flit.qos
                    continue

                cands = compute_legal_candidates(r, flit.destination, Port(inp), mode)
                chosen = node.select_output(cands, flit.qos, pending_load, cycle)
                if chosen is not None:
                    out = int(chosen)
                    requests[out][inp] = True
                    req_qos[out][inp] = flit.qos
                    pending_load[out] += 1

            # Arbitration and crossbar commit
            popped_inputs = set()
            for out in range(5):
                granted = node.arbiters[out].select(
                    requests[out], req_qos[out], node.head_wait_cycles, use_qos=(mode == Mode.QCA_WF)
                )
                if granted is not None:
                    req_qos_vals = [int(req_qos[out][i]) for i in range(5) if requests[out][i]]
                    if len(req_qos_vals) > 1 and int(req_qos[out][granted]) > min(req_qos_vals):
                        node.qos_preemptions += 1
                node.arbiters[out].commit(granted)
                if granted is None:
                    continue

                popped_inputs.add(granted)
                node.head_wait_cycles[granted] = 0
                flit = node.input_fifos[granted].popleft()
                if flit.flit_type == FlitType.HEAD:
                    node.head_decisions += 1
                    node.reservations[out] = (granted, flit.packet_id)
                elif flit.flit_type == FlitType.TAIL:
                    node.reservations[out] = None

                # Upstream credit return if input came from neighbor router
                if granted != int(Port.LOCAL):
                    nbr = get_neighbor(r, Port(granted))
                    opp = opposite_port(Port(granted))
                    next_credit_returns.append((nbr, opp))

                if out == int(Port.LOCAL):
                    # Eject to destination PE
                    if flit.destination != r:
                        raise AssertionError(f"Misrouted flit pid={flit.packet_id} at r={r}")
                    recv_seqs.setdefault(flit.packet_id, []).append(flit.seq)
                    if flit.flit_type == FlitType.TAIL:
                        tail_recv_cycle[flit.packet_id] = cycle
                else:
                    # Send across outgoing link
                    c = node.credits[out]
                    c.available -= 1
                    c.forward_pending += 1
                    c.verify()
                    next_link_writes.append((r, Port(out), flit))

            for inp in range(5):
                if inp not in popped_inputs:
                    if node.input_fifos[inp]:
                        node.head_wait_cycles[inp] += 1
                    else:
                        node.head_wait_cycles[inp] = 0

            # Update 4-bit RCI for next cycle
            total_occ = sum(len(q) for q in node.input_fifos)
            stalled = sum(
                1
                for p in DIRECTIONAL_PRIORITY
                if get_neighbor(r, p) >= 0 and node.credits[int(p)].available == 0
            )
            local_p = min(15, total_occ + 2 * stalled)
            nbr_sum = sum(node.neighbor_rci[int(p)] for p in DIRECTIONAL_PRIORITY if get_neighbor(r, p) >= 0)
            mean_nbr = nbr_sum // max(1, node.active_neighbors)
            node.local_rci = min(15, local_p + (mean_nbr // 2))

        for src_r, out_p, flit in next_link_writes:
            if link_flit_pipe.get((src_r, out_p)) is not None:
                raise AssertionError(f"Link overwrite at r={src_r} port={out_p}")
            link_flit_pipe[(src_r, out_p)] = flit

        for nbr_r, opp_p in next_credit_returns:
            c = routers[nbr_r].credits[int(opp_p)]
            c.occupancy -= 1
            c.return_pending += 1
            c.verify()
            credit_return_pipe[(nbr_r, opp_p)] = credit_return_pipe.get((nbr_r, opp_p), 0) + 1

        if len(tail_recv_cycle) == len(manifest):
            drain_end = cycle
            break
    else:
        raise RuntimeError(
            f"{MODE_LABELS[mode]} failed to drain within {max_cycles} cycles "
            f"({len(tail_recv_cycle)}/{len(manifest)} delivered)"
        )

    # Verify packet integrity and per-QoS metrics
    lat_by_qos: Dict[QoS, List[int]] = {q: [] for q in QoS}
    all_lats: List[int] = []
    for pkt in manifest:
        seqs = recv_seqs.get(pkt.packet_id, [])
        if seqs != list(range(pkt.length)):
            raise AssertionError(f"Corrupted flit sequence for pid={pkt.packet_id}: {seqs}")
        lat = tail_recv_cycle[pkt.packet_id] - head_inject_cycle[pkt.packet_id] + 1
        all_lats.append(lat)
        lat_by_qos[pkt.qos].append(lat)

    def p95(vals: List[int]) -> float:
        if not vals:
            return 0.0
        s = sorted(vals)
        idx = min(len(s) - 1, int(0.95 * len(s)))
        return float(s[idx])

    aged_promos = sum(a.aged_promotions for r in routers for a in r.arbiters)
    rci_detours = sum(r.rci_detours for r in routers)
    qos_preemptions = sum(r.qos_preemptions for r in routers)
    proto_errs = sum(r.protocol_errors for r in routers)
    if proto_errs != 0:
        raise AssertionError(f"Protocol errors detected: {proto_errs}")

    return {
        "mode": MODE_LABELS[mode],
        "packets": len(manifest),
        "overall_mean": statistics.mean(all_lats),
        "overall_p95": p95(all_lats),
        "critical_mean": statistics.mean(lat_by_qos[QoS.CRITICAL]) if lat_by_qos[QoS.CRITICAL] else 0.0,
        "critical_p95": p95(lat_by_qos[QoS.CRITICAL]),
        "high_mean": statistics.mean(lat_by_qos[QoS.HIGH]) if lat_by_qos[QoS.HIGH] else 0.0,
        "normal_mean": statistics.mean(lat_by_qos[QoS.NORMAL]) if lat_by_qos[QoS.NORMAL] else 0.0,
        "low_mean": statistics.mean(lat_by_qos[QoS.LOW]) if lat_by_qos[QoS.LOW] else 0.0,
        "low_max": max(lat_by_qos[QoS.LOW]) if lat_by_qos[QoS.LOW] else 0,
        "completion_cycle": drain_end,
        "rci_detours": rci_detours,
        "qos_preemptions": qos_preemptions,
        "aged_promotions": aged_promos,
        "backpressure_events": manifest_backpressure_events,
    }


def run_benchmark_suite(output_dir: Path, generate_plots: bool = True) -> List[Dict[str, object]]:
    output_dir.mkdir(parents=True, exist_ok=True)
    patterns = ["uniform", "hotspot", "transpose"]
    probs = [0.05, 0.10, 0.20, 0.30]
    seeds = [101, 202, 303]
    modes = [Mode.XY, Mode.WEST_FIRST, Mode.QCA_WF]

    rows: List[Dict[str, object]] = []
    for pat in patterns:
        for prob in probs:
            for seed in seeds:
                manifest = build_manifest(pat, prob, seed, gen_cycles=800)
                for mode in modes:
                    res = run_simulation(mode, manifest)
                    res.update({"pattern": pat, "probability": prob, "seed": seed})
                    rows.append(res)

    runs_csv = output_dir / "qca_benchmark_runs.csv"
    fieldnames = [
        "pattern", "probability", "seed", "mode", "packets",
        "overall_mean", "overall_p95", "critical_mean", "critical_p95",
        "high_mean", "normal_mean", "low_mean", "low_max",
        "completion_cycle", "rci_detours", "qos_preemptions",
        "aged_promotions", "backpressure_events",
    ]
    with runs_csv.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        for r in rows:
            writer.writerow({k: f"{r[k]:.3f}" if isinstance(r[k], float) else r[k] for k in fieldnames})

    # Aggregate mean across seeds
    summary_rows: List[Dict[str, object]] = []
    for pat in patterns:
        for prob in probs:
            for mode in modes:
                mlabel = MODE_LABELS[mode]
                sub = [r for r in rows if r["pattern"] == pat and r["probability"] == prob and r["mode"] == mlabel]
                summary_rows.append({
                    "pattern": pat,
                    "probability": prob,
                    "mode": mlabel,
                    "overall_mean": statistics.mean(float(r["overall_mean"]) for r in sub),
                    "overall_p95": statistics.mean(float(r["overall_p95"]) for r in sub),
                    "critical_mean": statistics.mean(float(r["critical_mean"]) for r in sub),
                    "critical_p95": statistics.mean(float(r["critical_p95"]) for r in sub),
                    "high_mean": statistics.mean(float(r["high_mean"]) for r in sub),
                    "normal_mean": statistics.mean(float(r["normal_mean"]) for r in sub),
                    "low_mean": statistics.mean(float(r["low_mean"]) for r in sub),
                    "rci_detours": int(statistics.mean(int(r["rci_detours"]) for r in sub)),
                    "qos_preemptions": int(statistics.mean(int(r["qos_preemptions"]) for r in sub)),
                    "aged_promotions": int(statistics.mean(int(r["aged_promotions"]) for r in sub)),
                })

    summary_csv = output_dir / "qca_benchmark_summary.csv"
    s_fields = list(summary_rows[0].keys())
    with summary_csv.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=s_fields)
        writer.writeheader()
        for r in summary_rows:
            writer.writerow({k: f"{r[k]:.3f}" if isinstance(r[k], float) else r[k] for k in s_fields})

    if generate_plots:
        plot_results(summary_rows, output_dir)

    return summary_rows


def plot_results(summary_rows: List[Dict[str, object]], output_dir: Path) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np

    colors = {
        "XY (v1.0)": "#4C78A8",
        "West-First (v1.0)": "#F58518",
        "QCA-WF (v2.0 Novelty)": "#54A24B",
    }

    # 1. QoS Class Latency under Hotspot PE4 (p=0.20)
    fig, ax = plt.subplots(figsize=(8.5, 4.8), dpi=150)
    qos_cols = [("critical_mean", "CRITICAL"), ("high_mean", "HIGH"),
                ("normal_mean", "NORMAL"), ("low_mean", "LOW")]
    x = np.arange(len(qos_cols))
    width = 0.26
    sub_hs = {r["mode"]: r for r in summary_rows if r["pattern"] == "hotspot" and r["probability"] == 0.20}
    for i, mlabel in enumerate(["XY (v1.0)", "West-First (v1.0)", "QCA-WF (v2.0 Novelty)"]):
        vals = [float(sub_hs[mlabel][col]) for col, _ in qos_cols]
        bars = ax.bar(x + (i - 1) * width, vals, width, label=mlabel, color=colors[mlabel])
        for bar, v in zip(bars, vals):
            ax.text(bar.get_x() + bar.get_width() / 2, v + 0.8, f"{v:.1f}", ha="center", va="bottom", fontsize=8)
    ax.set_xticks(x)
    ax.set_xticklabels([lbl for _, lbl in qos_cols])
    ax.set_ylabel("Mean Packet Latency (cycles)")
    ax.set_title("Hotspot PE4 (p=0.20): Per-QoS Packet Latency (XY vs West-First vs QCA-WF)")
    ax.legend()
    ax.grid(axis="y", linestyle="--", alpha=0.4)
    fig.tight_layout()
    fig.savefig(output_dir / "qca_qos_latency_comparison.png")
    plt.close(fig)

    # 2. CRITICAL P95 Tail Latency across Traffic Patterns (p=0.20)
    fig, ax = plt.subplots(figsize=(8.2, 4.6), dpi=150)
    patterns = ["uniform", "hotspot", "transpose"]
    x2 = np.arange(len(patterns))
    for i, mlabel in enumerate(["XY (v1.0)", "West-First (v1.0)", "QCA-WF (v2.0 Novelty)"]):
        vals = [
            float(next(r for r in summary_rows if r["pattern"] == p and r["probability"] == 0.20 and r["mode"] == mlabel)["critical_p95"])
            for p in patterns
        ]
        bars = ax.bar(x2 + (i - 1) * width, vals, width, label=mlabel, color=colors[mlabel])
        for bar, v in zip(bars, vals):
            ax.text(bar.get_x() + bar.get_width() / 2, v + 0.8, f"{v:.1f}", ha="center", va="bottom", fontsize=8)
    ax.set_xticks(x2)
    ax.set_xticklabels(["Uniform", "Hotspot (PE4)", "Transpose"])
    ax.set_ylabel("CRITICAL P95 Latency (cycles)")
    ax.set_title("CRITICAL Flow P95 Tail Latency Across Traffic Patterns (p=0.20)")
    ax.legend()
    ax.grid(axis="y", linestyle="--", alpha=0.4)
    fig.tight_layout()
    fig.savefig(output_dir / "qca_hotspot_tail_latency.png")
    plt.close(fig)

    # 3. Load Sweep: CRITICAL vs Overall Mean across Hotspot & Transpose
    fig, axes = plt.subplots(1, 2, figsize=(11.5, 4.4), dpi=150)
    probs = [0.05, 0.10, 0.20, 0.30]
    for ax_i, (pat, title) in enumerate([("hotspot", "Hotspot PE4"), ("transpose", "Transpose")]):
        a = axes[ax_i]
        for mlabel in ["XY (v1.0)", "West-First (v1.0)", "QCA-WF (v2.0 Novelty)"]:
            crit_y = [float(next(r for r in summary_rows if r["pattern"] == pat and r["probability"] == pr and r["mode"] == mlabel)["critical_mean"]) for pr in probs]
            ov_y = [float(next(r for r in summary_rows if r["pattern"] == pat and r["probability"] == pr and r["mode"] == mlabel)["overall_mean"]) for pr in probs]
            a.plot(probs, crit_y, marker="o", linewidth=2.2, color=colors[mlabel], label=f"{mlabel} CRITICAL")
            a.plot(probs, ov_y, marker="s", linestyle="--", alpha=0.75, color=colors[mlabel], label=f"{mlabel} Overall")
        a.set_title(f"{title}: Load Sweep")
        a.set_xlabel("Injection Probability")
        a.set_ylabel("Mean Latency (cycles)")
        a.grid(True, linestyle="--", alpha=0.4)
    axes[1].legend(fontsize=7.5, loc="upper left")
    fig.tight_layout()
    fig.savefig(output_dir / "qca_load_sweep_comparison.png")
    plt.close(fig)


def main() -> None:
    parser = argparse.ArgumentParser(description="QCA-WF NoC Novelty Simulator & Benchmark")
    parser.add_argument("--verify", action="store_true", help="Run verification assertions on benchmark results")
    parser.add_argument("--no-plots", action="store_true", help="Skip PNG generation")
    parser.add_argument(
        "--out",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "results",
        help="Output directory for CSVs and PNG charts",
    )
    args = parser.parse_args()

    summary = run_benchmark_suite(args.out, generate_plots=not args.no_plots)
    print("pattern   prob  mode                      overall  CRIT_mean  CRIT_P95  LOW_mean  detours  preempts  aged")
    for r in summary:
        print(
            f"{r['pattern']:9s} {r['probability']:<5.2f} {r['mode']:25s} "
            f"{r['overall_mean']:7.2f}  {r['critical_mean']:9.2f}  {r['critical_p95']:8.2f}  "
            f"{r['low_mean']:8.2f}  {r['rci_detours']:7d}  {r['qos_preemptions']:8d}  {r['aged_promotions']:4d}"
        )

    if args.verify:
        hs20 = {r["mode"]: r for r in summary if r["pattern"] == "hotspot" and r["probability"] == 0.20}
        wf = hs20["West-First (v1.0)"]
        qca = hs20["QCA-WF (v2.0 Novelty)"]
        assert qca["critical_mean"] < wf["critical_mean"], "Expected QCA-WF to improve CRITICAL mean under hotspot"
        assert qca["critical_p95"] < wf["critical_p95"], "Expected QCA-WF to improve CRITICAL P95 under hotspot"
        assert qca["rci_detours"] > 0 and qca["qos_preemptions"] > 0, "Expected active RCI detours and QoS preemptions"
        print("\n[PASS] QCA-WF benchmark verification assertions passed.")


if __name__ == "__main__":
    main()
