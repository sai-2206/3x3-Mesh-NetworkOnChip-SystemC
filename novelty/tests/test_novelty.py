import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sim"))

from qca_noc_sim import (  # noqa: E402
    Mode,
    Port,
    QoS,
    QoSAgingArbiter,
    RouterNode,
    build_manifest,
    compute_legal_candidates,
    run_simulation,
)


class TestQCANovelty(unittest.TestCase):
    def test_west_first_turn_restrictions_preserved(self) -> None:
        # From R4 (1,1) heading west to R0 (0,0) arriving from NORTH or SOUTH is illegal.
        self.assertEqual(compute_legal_candidates(4, 0, Port.NORTH, Mode.QCA_WF), [])
        self.assertEqual(compute_legal_candidates(4, 0, Port.SOUTH, Mode.QCA_WF), [])
        # Arriving from EAST or LOCAL is legal and must go WEST.
        self.assertEqual(compute_legal_candidates(4, 0, Port.EAST, Mode.QCA_WF), [Port.WEST])
        self.assertEqual(compute_legal_candidates(4, 0, Port.LOCAL, Mode.QCA_WF), [Port.WEST])

    def test_qos_arbiter_priority_and_anti_starvation(self) -> None:
        arb = QoSAgingArbiter(aging_threshold=4)
        reqs = [True, True, False, False, False]
        qos = [QoS.LOW, QoS.CRITICAL, QoS.NORMAL, QoS.NORMAL, QoS.NORMAL]
        wait_cycles = [0, 0, 0, 0, 0]

        for _ in range(12):
            g = arb.select(reqs, qos, wait_cycles, use_qos=True)
            self.assertEqual(g, 1)
            arb.commit(g)
            wait_cycles[0] += 1

        # After 12 cycles of waiting, LOW reaches effective priority 0 + 12//4 = 3 == CRITICAL
        # and pointer=2 wraps past 0 before 1, so LOW must win.
        promoted = arb.select(reqs, qos, wait_cycles, use_qos=True)
        self.assertEqual(promoted, 0)
        self.assertGreaterEqual(arb.aged_promotions, 1)

    def test_two_hop_rci_detour_avoids_congested_east(self) -> None:
        node = RouterNode(router_id=6, mode=Mode.QCA_WF)
        # R6 -> R4 has minimal candidates EAST (R7) and SOUTH (R3).
        node.neighbor_rci[int(Port.EAST)] = 15
        node.neighbor_rci[int(Port.SOUTH)] = 1
        cands = compute_legal_candidates(6, 4, Port.LOCAL, Mode.QCA_WF)
        chosen = node.select_output(cands, QoS.CRITICAL, [0] * 5, cycle=0)
        self.assertEqual(chosen, Port.SOUTH)
        self.assertEqual(node.rci_detours, 1)

    def test_mixed_qos_hotspot_end_to_end(self) -> None:
        manifest = build_manifest("hotspot", 0.20, seed=101, gen_cycles=500)
        xy = run_simulation(Mode.XY, manifest)
        wf = run_simulation(Mode.WEST_FIRST, manifest)
        qca = run_simulation(Mode.QCA_WF, manifest)

        self.assertEqual(xy["packets"], wf["packets"])
        self.assertEqual(wf["packets"], qca["packets"])
        self.assertLess(qca["critical_mean"], wf["critical_mean"])
        self.assertLess(qca["critical_p95"], wf["critical_p95"])
        self.assertGreater(qca["rci_detours"], 0)
        self.assertGreater(qca["qos_preemptions"], 0)
        self.assertGreater(qca["low_max"], 0)


if __name__ == "__main__":
    unittest.main()
