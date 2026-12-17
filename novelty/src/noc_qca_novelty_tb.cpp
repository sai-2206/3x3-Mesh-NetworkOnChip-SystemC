#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <systemc>
#include <vector>

#include "flit.h"
#include "packet_latency.h"
#include "processing_element.h"
#include "systemc_mesh.h"
#include "qca_router.h"

namespace {

using noc::Flit;
using noc::FlitType;
using noc::Port;
using noc::QoS;
using noc::novelty::CongestionMonitor;
using noc::novelty::QCARouterCore;
using noc::novelty::QoSAgingArbiter;
using noc::novelty::SystemCQCAMesh;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

void test_qos_aging_arbiter() {
    QoSAgingArbiter arb(4);
    QoSAgingArbiter::RequestVector reqs{true, true, false, false, false};
    QoSAgingArbiter::QoSVector qos{QoS::LOW, QoS::CRITICAL, QoS::NORMAL, QoS::NORMAL, QoS::NORMAL};

    // Cycle 0..11: CRITICAL (port 1) wins over LOW (port 0), while LOW accumulates age.
    for (int c = 0; c < 12; ++c) {
        const auto g = arb.select(reqs, qos);
        require(g.valid && g.input_index == 1, "CRITICAL should preempt fresh LOW");
        require(arb.commit(reqs, g.input_index), "Commit should succeed");
    }

    // After 12 waiting cycles (12 / 4 = 3 boost), LOW effective priority == 0 + 3 == 3 == CRITICAL.
    // Tie-break with priority_pointer == (1 + 1) % 5 == 2 wraps to 0 before 1, so LOW wins!
    const auto promoted = arb.select(reqs, qos);
    require(promoted.valid && promoted.input_index == 0, "Aged LOW must preempt to prevent starvation");
    require(promoted.aged_promotion, "Aged promotion flag must be set");
    std::cout << "[PASS] QoSAgingArbiter priority + anti-starvation aging verified.\n";
}

void test_congestion_monitor() {
    CongestionMonitor mon;
    mon.update_neighbor_rci(static_cast<std::size_t>(Port::EAST), 14);
    mon.update_neighbor_rci(static_cast<std::size_t>(Port::SOUTH), 2);
    const uint8_t rci = mon.recompute(6, 2, 2);
    // local = min(15, 6 + 4) = 10; mean_neighbor = (14 + 2)/2 = 8; combined = 10 + 4 = 14
    require(rci == 14, "CongestionMonitor RCI math mismatch");
    require(mon.recompute(20, 10, 2) <= 15, "CongestionMonitor must clamp to 4-bit max 15");
    std::cout << "[PASS] CongestionMonitor 4-bit RCI calculation verified.\n";
}

void test_qca_two_hop_detour() {
    QCARouterCore router(6); // Bottom-left router (0, 2) -> target PE4 (1, 1) has EAST & SOUTH minimal ports
    router.set_neighbor_rci(Port::EAST, 15);  // Downstream EAST is heavily congested 2-hops away
    router.set_neighbor_rci(Port::SOUTH, 1);  // Downstream SOUTH is clear

    const Flit head = noc::make_flit(FlitType::HEAD, 42, 6, 4, 0, QoS::CRITICAL, 0xCAFE0001u);
    require(router.offer_flit(Port::LOCAL, head), "Offer HEAD failed");

    // Tick 1 ingresses HEAD into FIFO; Tick 2 routes & transmits HEAD
    router.tick();
    const auto res = router.tick();
    require(res.protocol_errors == 0, "Zero protocol errors expected");
    require(res.output_valid[static_cast<std::size_t>(Port::SOUTH)],
            "QCA-WF must detour CRITICAL HEAD via SOUTH when EAST RCI=15");
    require(router.get_statistics().rci_detour_decisions == 1,
            "RCI detour counter should increment");
    std::cout << "[PASS] QCARouterCore 2-hop RCI detour verified (EAST RCI=15 avoided -> SOUTH).\n";
}

struct MixedPacketSpec {
    uint16_t packet_id;
    uint8_t src;
    uint8_t dst;
    QoS qos;
    uint64_t inject_cycle;
};

struct MeshRunMetrics {
    std::string name;
    std::size_t total_packets = 0;
    std::array<std::size_t, 4> count_by_qos{};
    std::array<double, 4> mean_latency_by_qos{};
    double overall_mean_cycles = 0.0;
    double critical_p95_cycles = 0.0;
    std::size_t total_protocol_errors = 0;
};

std::vector<MixedPacketSpec> build_mixed_workload(unsigned seed, bool hotspot_mode) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> src_dist(0, 8);
    std::uniform_int_distribution<int> dst_dist(0, 8);
    std::uniform_real_distribution<double> prob(0.0, 1.0);

    std::vector<MixedPacketSpec> specs;
    uint16_t pid = 1;
    for (uint64_t cycle = 0; cycle < 800; cycle += 4) {
        for (int src = 0; src < 9; ++src) {
            if (prob(rng) > 0.25) continue;
            int dst = hotspot_mode ? 4 : dst_dist(rng);
            if (hotspot_mode && prob(rng) < 0.20) dst = dst_dist(rng);
            if (dst == src) dst = (src + 1) % 9;

            const double qdraw = prob(rng);
            QoS qos = QoS::NORMAL;
            if (qdraw < 0.15) qos = QoS::CRITICAL;
            else if (qdraw < 0.35) qos = QoS::HIGH;
            else if (qdraw >= 0.75) qos = QoS::LOW;

            specs.push_back({pid++, static_cast<uint8_t>(src), static_cast<uint8_t>(dst), qos, cycle});
        }
    }
    return specs;
}

template <typename MeshType>
struct MeshBenchHarness {
    std::string label;
    noc::PacketLatencyMonitor latency_mon;
    std::unique_ptr<MeshType> mesh;
    sc_core::sc_vector<noc::ProcessingElement> pes;
    sc_core::sc_vector<sc_core::sc_fifo<Flit>> tx_fifos;
    sc_core::sc_vector<sc_core::sc_fifo<Flit>> rx_fifos;
    sc_core::sc_vector<sc_core::sc_fifo<Flit>> pe_to_r;
    sc_core::sc_vector<sc_core::sc_fifo<Flit>> r_to_pe;
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>> pe_cred_ret;
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>> r_cred_out;

    std::array<std::vector<MixedPacketSpec>, 9> by_pe{};
    std::array<std::size_t, 9> pe_idx{};
    std::size_t received_flits = 0;
    std::size_t expected_flits = 0;

    MeshBenchHarness(
        const char* inst_name,
        const std::string& lbl,
        sc_core::sc_clock& clk,
        sc_core::sc_signal<bool>& reset,
        const std::vector<MixedPacketSpec>& workload,
        noc::RoutingMode legacy_mode = noc::RoutingMode::XY)
        : label(lbl),
          pes((std::string(inst_name) + "_pes").c_str()),
          tx_fifos((std::string(inst_name) + "_tx_fifos").c_str(), 9),
          rx_fifos((std::string(inst_name) + "_rx_fifos").c_str(), 9),
          pe_to_r((std::string(inst_name) + "_pe_to_r").c_str(), 9),
          r_to_pe((std::string(inst_name) + "_r_to_pe").c_str(), 9),
          pe_cred_ret((std::string(inst_name) + "_pe_cred_ret").c_str(), 9),
          r_cred_out((std::string(inst_name) + "_r_cred_out").c_str(), 9),
          expected_flits(workload.size() * 4) {
        if constexpr (std::is_same_v<MeshType, SystemCQCAMesh>) {
            (void)legacy_mode;
            mesh = std::make_unique<MeshType>(inst_name);
        } else {
            mesh = std::make_unique<MeshType>(inst_name, legacy_mode);
        }
        mesh->clk(clk);
        mesh->reset(reset);
        pes.init(9, [&](const char* n, std::size_t idx) {
            return new noc::ProcessingElement(n, static_cast<unsigned>(idx), &latency_mon);
        });
        for (int i = 0; i < 9; ++i) {
            pes[i].clk(clk);
            pes[i].reset(reset);
            pes[i].traffic_in(tx_fifos[i]);
            pes[i].received_out(rx_fifos[i]);
            pes[i].router_tx(pe_to_r[i]);
            pes[i].router_rx(r_to_pe[i]);
            pes[i].router_tx_credit(r_cred_out[i]);
            pes[i].router_rx_credit(pe_cred_ret[i]);

            mesh->pe_tx[i](pe_to_r[i]);
            mesh->pe_rx[i](r_to_pe[i]);
            mesh->pe_credit_out[i](r_cred_out[i]);
            mesh->pe_credit_return[i](pe_cred_ret[i]);
        }
        for (const auto& pkt : workload) {
            by_pe[pkt.src].push_back(pkt);
        }
    }

    void step_io(uint64_t cycle) {
        for (int pe = 0; pe < 9; ++pe) {
            if (pe_idx[pe] < by_pe[pe].size() &&
                by_pe[pe][pe_idx[pe]].inject_cycle <= cycle &&
                tx_fifos[pe].num_free() >= 4) {
                const auto& p = by_pe[pe][pe_idx[pe]++];
                for (uint8_t seq = 0; seq < 4; ++seq) {
                    const FlitType ft = (seq == 0) ? FlitType::HEAD
                                      : (seq == 3 ? FlitType::TAIL : FlitType::BODY);
                    tx_fifos[pe].nb_write(noc::make_flit(
                        ft, p.packet_id, p.src, p.dst, seq, p.qos, 0xA0000000u | p.packet_id));
                }
            }
            Flit rx{};
            while (rx_fifos[pe].nb_read(rx)) {
                require(noc::is_valid_flit(rx), "Invalid received flit");
                require(noc::get_destination(rx) == pe, "Misrouted flit destination");
                ++received_flits;
            }
        }
    }

    bool done() const {
        return received_flits >= expected_flits;
    }

    MeshRunMetrics collect(
        const std::vector<MixedPacketSpec>& workload,
        const std::map<uint16_t, QoS>& qos_by_pid) const {
        require(received_flits == expected_flits, label + " failed to drain all flits");

        MeshRunMetrics metrics;
        metrics.name = label;
        metrics.total_packets = workload.size();

        std::array<double, 4> sum_lat{};
        std::vector<double> crit_lats;
        double total_lat = 0.0;
        const auto& records = latency_mon.get_records();
        require(records.size() == workload.size(), label + " latency record count mismatch");

        for (const auto& rec : records) {
            const double cyc = rec.latency.to_seconds() * 1e9 / 10.0;
            const auto q = static_cast<std::size_t>(qos_by_pid.at(rec.packet_id));
            ++metrics.count_by_qos[q];
            sum_lat[q] += cyc;
            total_lat += cyc;
            if (q == static_cast<std::size_t>(QoS::CRITICAL)) {
                crit_lats.push_back(cyc);
            }
        }
        for (std::size_t q = 0; q < 4; ++q) {
            metrics.mean_latency_by_qos[q] =
                metrics.count_by_qos[q] > 0 ? sum_lat[q] / metrics.count_by_qos[q] : 0.0;
        }
        metrics.overall_mean_cycles = total_lat / records.size();
        if (!crit_lats.empty()) {
            std::sort(crit_lats.begin(), crit_lats.end());
            const std::size_t idx = std::min(
                crit_lats.size() - 1,
                static_cast<std::size_t>(0.95 * static_cast<double>(crit_lats.size())));
            metrics.critical_p95_cycles = crit_lats[idx];
        }
        for (int r = 0; r < 9; ++r) {
            metrics.total_protocol_errors += mesh->get_protocol_error_count(r);
        }
        require(metrics.total_protocol_errors == 0, label + " recorded protocol errors");
        return metrics;
    }
};

} // namespace

int sc_main(int argc, char* argv[]) {
    bool verify_only = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--verify") {
            verify_only = true;
        }
    }

    try {
        test_qos_aging_arbiter();
        test_congestion_monitor();
        test_qca_two_hop_detour();

        const auto workload = build_mixed_workload(101, true);
        std::map<uint16_t, QoS> qos_by_pid;
        for (const auto& pkt : workload) {
            qos_by_pid[pkt.packet_id] = pkt.qos;
        }

        // Elaborate all three meshes once before sc_start() (SystemC single-elaboration rule).
        sc_core::sc_clock clk("clk", 10, sc_core::SC_NS);
        sc_core::sc_signal<bool> reset{"reset"};

        MeshBenchHarness<SystemCMesh> xy_bench(
            "xy_mesh", "XY (v1.0)", clk, reset, workload, noc::RoutingMode::XY);
        MeshBenchHarness<SystemCMesh> wf_bench(
            "wf_mesh", "West-First (v1.0)", clk, reset, workload, noc::RoutingMode::WEST_FIRST);
        MeshBenchHarness<SystemCQCAMesh> qca_bench(
            "qca_mesh", "QCA-WF (v2.0 Novelty)", clk, reset, workload);

        reset.write(true);
        sc_core::sc_start(30, sc_core::SC_NS);
        reset.write(false);

        for (uint64_t cycle = 0; cycle < 8000; ++cycle) {
            xy_bench.step_io(cycle);
            wf_bench.step_io(cycle);
            qca_bench.step_io(cycle);
            sc_core::sc_start(10, sc_core::SC_NS);
            if (xy_bench.done() && wf_bench.done() && qca_bench.done()) {
                break;
            }
        }

        const auto xy = xy_bench.collect(workload, qos_by_pid);
        const auto wf = wf_bench.collect(workload, qos_by_pid);
        const auto qca = qca_bench.collect(workload, qos_by_pid);

        std::cout << "\n=== Mixed-QoS Hotspot Benchmark (" << workload.size() << " packets) ===\n";
        std::cout << std::left << std::setw(24) << "Architecture"
                  << std::right << std::setw(12) << "Overall"
                  << std::setw(12) << "CRITICAL"
                  << std::setw(12) << "CRIT_P95"
                  << std::setw(12) << "HIGH"
                  << std::setw(12) << "LOW" << "\n";
        for (const auto& m : {xy, wf, qca}) {
            std::cout << std::left << std::setw(24) << m.name
                      << std::right << std::fixed << std::setprecision(2)
                      << std::setw(12) << m.overall_mean_cycles
                      << std::setw(12) << m.mean_latency_by_qos[3]
                      << std::setw(12) << m.critical_p95_cycles
                      << std::setw(12) << m.mean_latency_by_qos[2]
                      << std::setw(12) << m.mean_latency_by_qos[0] << "\n";
        }

        if (verify_only) {
            require(qca.mean_latency_by_qos[3] <= wf.mean_latency_by_qos[3],
                    "QCA-WF CRITICAL latency should improve over v1.0 West-First");
        }
        std::cout << "\n[PASS] QCA-WF SystemC novelty verification complete.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] " << ex.what() << "\n";
        return 1;
    }
}
