#ifndef NOC_QCA_ROUTER_H
#define NOC_QCA_ROUTER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <systemc>
#include <vector>

#include "congestion_monitor.h"
#include "credit_manager.h"
#include "crossbar.h"
#include "flit.h"
#include "input_fifo.h"
#include "output_reservation.h"
#include "qos_arbiter.h"
#include "routing.h"

namespace noc::novelty {

struct QCARoutingStatistics {
    std::size_t successful_head_decisions = 0;
    std::size_t adaptive_alternative_decisions = 0;
    std::size_t rci_detour_decisions = 0;
    std::size_t qos_preemptions = 0;
    std::size_t aged_promotions = 0;
    std::size_t contention_events = 0;
    std::array<std::size_t, 4> head_grants_by_qos{};
    std::array<std::size_t, 5> output_selections{};
};

/**
 * QCA-WF: QoS-Aware & 2-Hop Regional-Congestion-Aware West-First RouterCore.
 *
 * Preserves Glass & Ni West-First deadlock freedom and v1.0's atomic 4-stage
 * CreditManager invariant while replacing blind 1-hop fixed-priority selection
 * and QoS-agnostic RoundRobin arbitration with:
 *   1. 2-hop Regional Congestion Index (RCI) scoring for legal minimal ports.
 *   2. Cycle-rotating tie-breaking to eliminate static directional bias.
 *   3. Starvation-free QoS aging arbitration over the flit.h QoS field.
 */
class QCARouterCore {
public:
    static constexpr std::size_t NUM_PORTS = 5;
    static constexpr std::size_t FIFO_DEPTH = 4;

    using FlitArray = std::array<noc::Flit, NUM_PORTS>;
    using BoolArray = std::array<bool, NUM_PORTS>;
    using CountArray = std::array<std::size_t, NUM_PORTS>;

    struct CycleResult {
        FlitArray output_flits{};
        BoolArray output_valid{};
        BoolArray input_accepted{};
        CountArray input_credit_returns{};
        uint8_t local_rci = 0;
        std::size_t transfer_count = 0;
        std::size_t protocol_errors = 0;
    };

private:
    int router_id;
    std::size_t active_directional_neighbors = 0;

    std::array<noc::InputFIFO, NUM_PORTS> input_fifos{};
    std::array<std::size_t, NUM_PORTS> head_wait_cycles{};
    std::array<QoSAgingArbiter, NUM_PORTS> arbiters{};
    noc::OutputReservationTable reservations{};
    std::array<noc::CreditManager, NUM_PORTS> credits{
        noc::CreditManager{FIFO_DEPTH},
        noc::CreditManager{FIFO_DEPTH},
        noc::CreditManager{FIFO_DEPTH},
        noc::CreditManager{FIFO_DEPTH},
        noc::CreditManager{FIFO_DEPTH}
    };
    noc::Crossbar crossbar{};
    CongestionMonitor congestion_monitor{};

    BoolArray ingress_valid{};
    FlitArray ingress_flits{};
    CountArray downstream_dequeue_events{};
    CountArray credit_return_due{};
    CountArray input_credit_returns{};

    std::size_t protocol_error_count = 0;
    uint64_t cycle_count = 0;
    QCARoutingStatistics stats{};

    static constexpr std::array<noc::Port, 4> DIRECTIONAL_PORTS = {
        noc::Port::EAST,
        noc::Port::NORTH,
        noc::Port::SOUTH,
        noc::Port::WEST
    };

    int find_reserved_output(std::size_t input, uint16_t packet_id) const {
        int found = -1;
        for (std::size_t output = 0; output < NUM_PORTS; ++output) {
            const auto entry = reservations.get_reservation(output);
            if (entry.valid && entry.input_index == input) {
                if (entry.packet_id != packet_id || found != -1) {
                    return -2;
                }
                found = static_cast<int>(output);
            }
        }
        return found;
    }

    int select_xy_output(int destination, noc::Port input) const {
        const auto xy = noc::compute_route(
            router_id, destination, input, noc::RoutingMode::XY);
        if (xy.status != noc::RouteStatus::SUCCESS) {
            return -1;
        }
        for (std::size_t output = 1; output < NUM_PORTS; ++output) {
            if (xy.candidates[output]) {
                return static_cast<int>(output);
            }
        }
        return -1;
    }

    /**
     * Score legal West-First candidates using 1-hop credits, 2-hop neighbor RCI,
     * QoS urgency sensitivity, and cycle-rotating tie-breaking.
     */
    int select_qca_candidate(
        const noc::RoutingResult& route,
        noc::QoS qos,
        const std::array<std::size_t, NUM_PORTS>& pending_load,
        bool& used_rci_detour) const {
        used_rci_detour = false;
        if (route.status != noc::RouteStatus::SUCCESS) {
            return -1;
        }

        // Higher QoS classes weight 2-hop congestion avoidance more strongly.
        const int rci_weight = 4 + 2 * static_cast<int>(qos);
        constexpr int credit_weight = 8;
        constexpr int load_weight = 3;

        int best_output = -1;
        int best_score = std::numeric_limits<int>::min();
        int one_hop_first_choice = -1;
        std::size_t one_hop_best_credits = 0;

        // Compute what v1.0 fixed-priority 1-hop West-First (EAST > NORTH > SOUTH > WEST)
        // would choose so rci_detour_decisions accurately counts 2-hop / RCI deviations.
        for (noc::Port candidate : DIRECTIONAL_PORTS) {
            if (!route.contains(candidate)) {
                continue;
            }
            const std::size_t output = static_cast<std::size_t>(candidate);
            if (!reservations.can_start_head(output)) {
                continue;
            }
            const std::size_t avail = credits[output].get_available_credits();
            if (avail == 0) {
                continue;
            }
            if (one_hop_first_choice < 0 || avail > one_hop_best_credits) {
                one_hop_first_choice = static_cast<int>(output);
                one_hop_best_credits = avail;
            }
        }

        const std::size_t start = static_cast<std::size_t>(cycle_count % 4ULL);
        for (std::size_t offset = 0; offset < 4; ++offset) {
            const noc::Port candidate = DIRECTIONAL_PORTS[(start + offset) % 4];
            if (!route.contains(candidate)) {
                continue;
            }
            const std::size_t output = static_cast<std::size_t>(candidate);
            if (!reservations.can_start_head(output)) {
                continue;
            }
            const std::size_t avail = credits[output].get_available_credits();
            if (avail == 0) {
                continue;
            }

            const int rci = static_cast<int>(congestion_monitor.get_neighbor_rci(output));
            const int score = credit_weight * static_cast<int>(avail)
                            - rci_weight * rci
                            - load_weight * static_cast<int>(pending_load[output]);

            if (best_output < 0 || score > best_score) {
                best_output = static_cast<int>(output);
                best_score = score;
            }
        }

        if (best_output >= 0 && one_hop_first_choice >= 0 &&
            best_output != one_hop_first_choice) {
            used_rci_detour = true;
        }
        return best_output;
    }

    void advance_credit_pipelines(const BoolArray& send_events) {
        for (std::size_t output = 0; output < NUM_PORTS; ++output) {
            const bool return_event = credit_return_due[output] > 0;
            const bool dequeue_event = downstream_dequeue_events[output] > 0;
            const bool arrival_event = credits[output].get_forward_pending() > 0;

            const noc::CreditManager::CycleEvents events{
                send_events[output],
                arrival_event,
                dequeue_event,
                return_event
            };
            const auto result = credits[output].cycle(events);
            if (send_events[output] && !result.send_accepted) {
                throw std::logic_error("QCA credit send failed after granted transfer");
            }
            if (result.dequeue_accepted) {
                --downstream_dequeue_events[output];
                ++credit_return_due[output];
            }
            if (result.return_accepted) {
                --credit_return_due[output];
            }
        }
    }

public:
    explicit QCARouterCore(int id) : router_id(id) {
        if (router_id < 0 || router_id >= noc::NUM_ROUTERS) {
            throw std::invalid_argument("Invalid router ID");
        }
        for (noc::Port p : DIRECTIONAL_PORTS) {
            if (noc::get_neighbor(router_id, p) >= 0) {
                ++active_directional_neighbors;
            }
        }
        reset();
    }

    void reset() {
        for (auto& fifo : input_fifos) fifo.reset();
        head_wait_cycles.fill(0);
        for (auto& arb : arbiters) arb.reset();
        reservations.reset();
        for (auto& credit : credits) credit.reset();
        crossbar.reset();
        congestion_monitor.reset();

        ingress_valid.fill(false);
        ingress_flits.fill(noc::Flit{});
        downstream_dequeue_events.fill(0);
        credit_return_due.fill(0);
        input_credit_returns.fill(0);
        protocol_error_count = 0;
        cycle_count = 0;
        stats = QCARoutingStatistics{};
    }

    void set_neighbor_rci(noc::Port port, uint8_t rci) {
        congestion_monitor.update_neighbor_rci(static_cast<std::size_t>(port), rci);
    }

    uint8_t get_regional_rci() const {
        return congestion_monitor.get_regional_rci();
    }

    const QCARoutingStatistics& get_statistics() const {
        return stats;
    }

    std::size_t get_protocol_error_count() const {
        return protocol_error_count;
    }

    std::size_t get_available_credits(noc::Port output) const {
        return credits[static_cast<std::size_t>(output)].get_available_credits();
    }

    std::size_t get_fifo_occupancy(noc::Port input) const {
        return input_fifos[static_cast<std::size_t>(input)].size();
    }

    bool offer_flit(noc::Port input, const noc::Flit& flit) {
        const auto idx = static_cast<std::size_t>(input);
        if (idx >= NUM_PORTS || ingress_valid[idx] || !noc::is_valid_flit(flit)) {
            return false;
        }
        // Congestion-gated QoS admission: preserve 2 LOCAL FIFO slots under heavy
        // regional congestion so LOW HEADs do not cause HoL blocking for CRITICAL.
        if (input == noc::Port::LOCAL &&
            noc::get_flit_type(flit) == noc::FlitType::HEAD &&
            noc::get_qos(flit) == noc::QoS::LOW &&
            congestion_monitor.get_regional_rci() >= 8 &&
            input_fifos[idx].size() >= 2) {
            return false;
        }
        ingress_flits[idx] = flit;
        ingress_valid[idx] = true;
        return true;
    }

    bool notify_downstream_dequeue(noc::Port output) {
        const auto idx = static_cast<std::size_t>(output);
        if (idx >= NUM_PORTS) {
            return false;
        }
        const std::size_t occ = credits[idx].get_fifo_occupancy();
        if (downstream_dequeue_events[idx] >= occ) {
            return false;
        }
        ++downstream_dequeue_events[idx];
        return true;
    }

    CycleResult tick() {
        CycleResult result{};
        BoolArray send_events{};

        std::array<QoSAgingArbiter::RequestVector, NUM_PORTS> requests{};
        std::array<QoSAgingArbiter::QoSVector, NUM_PORTS> request_qos{};
        std::array<bool, NUM_PORTS> head_used_rci_detour{};
        std::array<int, NUM_PORTS> head_xy_output{};
        head_xy_output.fill(-1);

        for (std::size_t out = 0; out < NUM_PORTS; ++out) {
            requests[out].fill(false);
            request_qos[out].fill(noc::QoS::NORMAL);
        }

        // First pass: collect pending load per output from reserved wormhole tails/bodies
        std::array<std::size_t, NUM_PORTS> pending_output_load{};
        for (std::size_t out = 0; out < NUM_PORTS; ++out) {
            if (reservations.is_reserved(out)) {
                pending_output_load[out] += 1;
            }
        }

        // PHASE 1: Request generation (reserved BODY/TAIL vs adaptive QCA-WF HEAD)
        for (std::size_t input = 0; input < NUM_PORTS; ++input) {
            if (input_fifos[input].empty()) {
                continue;
            }
            const noc::Flit& head = input_fifos[input].front();
            if (!noc::is_valid_flit(head)) {
                ++protocol_error_count;
                continue;
            }
            const noc::FlitType type = noc::get_flit_type(head);
            const uint16_t packet_id = noc::get_packet_id(head);
            const uint8_t destination = noc::get_destination(head);
            const noc::QoS qos = noc::get_qos(head);

            const int reserved_output = find_reserved_output(input, packet_id);
            if (reserved_output == -2) {
                ++protocol_error_count;
                continue;
            }
            if (reserved_output >= 0) {
                if (type == noc::FlitType::HEAD) {
                    ++protocol_error_count;
                    continue;
                }
                const auto out = static_cast<std::size_t>(reserved_output);
                if (credits[out].can_send()) {
                    requests[out][input] = true;
                    request_qos[out][input] = qos;
                }
                continue;
            }

            if (type != noc::FlitType::HEAD) {
                ++protocol_error_count;
                continue;
            }

            if (destination == router_id) {
                const auto local_out = static_cast<std::size_t>(noc::Port::LOCAL);
                if (reservations.can_start_head(local_out) && credits[local_out].can_send()) {
                    requests[local_out][input] = true;
                    request_qos[local_out][input] = qos;
                    head_xy_output[input] = static_cast<int>(local_out);
                }
                continue;
            }

            const auto route = noc::compute_route(
                router_id, destination, static_cast<noc::Port>(input), noc::RoutingMode::WEST_FIRST);
            if (route.status != noc::RouteStatus::SUCCESS) {
                ++protocol_error_count;
                continue;
            }

            bool detour = false;
            const int output = select_qca_candidate(route, qos, pending_output_load, detour);
            if (output < 0) {
                continue;
            }

            const auto out_idx = static_cast<std::size_t>(output);
            requests[out_idx][input] = true;
            request_qos[out_idx][input] = qos;
            ++pending_output_load[out_idx];
            head_used_rci_detour[input] = detour;
            head_xy_output[input] = select_xy_output(destination, static_cast<noc::Port>(input));
        }

        // PHASE 2: Starvation-free QoS-aging arbitration
        std::array<int, NUM_PORTS> granted_input{};
        std::array<bool, NUM_PORTS> granted_aged{};
        granted_input.fill(-1);
        granted_aged.fill(false);

        for (std::size_t out = 0; out < NUM_PORTS; ++out) {
            std::size_t req_count = 0;
            noc::QoS min_req_qos = noc::QoS::CRITICAL;
            for (std::size_t in = 0; in < NUM_PORTS; ++in) {
                if (requests[out][in]) {
                    ++req_count;
                    if (static_cast<uint8_t>(request_qos[out][in]) <
                        static_cast<uint8_t>(min_req_qos)) {
                        min_req_qos = request_qos[out][in];
                    }
                }
            }
            if (req_count > 1) {
                ++stats.contention_events;
            }
            const auto grant = arbiters[out].select(
                requests[out], request_qos[out], head_wait_cycles);
            if (grant.valid) {
                granted_input[out] = static_cast<int>(grant.input_index);
                granted_aged[out] = grant.aged_promotion;
                if (req_count > 1 &&
                    static_cast<uint8_t>(request_qos[out][grant.input_index]) >
                    static_cast<uint8_t>(min_req_qos)) {
                    ++stats.qos_preemptions;
                }
            } else {
                arbiters[out].tick_waiting(requests[out]);
            }
        }

        // PHASE 3: Crossbar
        crossbar.reset();
        for (std::size_t out = 0; out < NUM_PORTS; ++out) {
            if (granted_input[out] >= 0) {
                if (!crossbar.connect(static_cast<std::size_t>(granted_input[out]), out)) {
                    throw std::logic_error("QCA crossbar connection conflict");
                }
            }
        }
        FlitArray input_flits{};
        FlitArray output_flits{};
        for (std::size_t in = 0; in < NUM_PORTS; ++in) {
            if (!input_fifos[in].empty()) {
                input_flits[in] = input_fifos[in].front();
            }
        }
        const auto xbar = crossbar.transfer(input_flits, output_flits);

        // PHASE 4: Commit transfers
        BoolArray popped_inputs{};
        for (std::size_t out = 0; out < NUM_PORTS; ++out) {
            const int in = granted_input[out];
            if (in < 0) {
                continue;
            }
            const auto in_idx = static_cast<std::size_t>(in);
            popped_inputs[in_idx] = true;
            head_wait_cycles[in_idx] = 0;
            if (!xbar.transferred[in_idx]) {
                throw std::logic_error("QCA granted transfer missed crossbar");
            }
            const noc::Flit& flit = output_flits[out];
            const noc::FlitType type = noc::get_flit_type(flit);
            const uint16_t packet_id = noc::get_packet_id(flit);
            const noc::QoS qos = noc::get_qos(flit);

            if (type == noc::FlitType::HEAD) {
                ++stats.successful_head_decisions;
                ++stats.output_selections[out];
                ++stats.head_grants_by_qos[static_cast<std::size_t>(qos)];
                if (head_xy_output[in_idx] >= 0 &&
                    static_cast<int>(out) != head_xy_output[in_idx]) {
                    ++stats.adaptive_alternative_decisions;
                }
                if (head_used_rci_detour[in_idx]) {
                    ++stats.rci_detour_decisions;
                }
                if (granted_aged[out]) {
                    ++stats.aged_promotions;
                }
            }

            send_events[out] = true;
            const auto pop_res = input_fifos[in_idx].cycle(false, noc::Flit{}, true);
            if (!pop_res.pop_accepted) {
                throw std::logic_error("QCA input FIFO dequeue failed");
            }
            ++input_credit_returns[in_idx];

            if (type == noc::FlitType::HEAD) {
                if (!reservations.acquire(out, in_idx, packet_id)) {
                    throw std::logic_error("QCA could not acquire reservation");
                }
                if (!arbiters[out].commit(requests[out], in_idx)) {
                    throw std::logic_error("QCA arbiter commit failed");
                }
            } else if (type == noc::FlitType::TAIL) {
                if (!reservations.release(out, in_idx, packet_id)) {
                    throw std::logic_error("QCA could not release reservation");
                }
            }

            result.output_flits[out] = flit;
            result.output_valid[out] = true;
            ++result.transfer_count;
        }

        for (std::size_t in = 0; in < NUM_PORTS; ++in) {
            if (!popped_inputs[in]) {
                if (!input_fifos[in].empty()) {
                    ++head_wait_cycles[in];
                } else {
                    head_wait_cycles[in] = 0;
                }
            }
        }

        // PHASE 5: Ingress FIFO writes
        for (std::size_t in = 0; in < NUM_PORTS; ++in) {
            const auto push_res = input_fifos[in].cycle(ingress_valid[in], ingress_flits[in], false);
            result.input_accepted[in] = push_res.push_accepted;
            if (push_res.push_accepted) {
                ingress_valid[in] = false;
            }
        }

        // PHASE 6: Credit pipeline & regional congestion index update
        advance_credit_pipelines(send_events);
        result.input_credit_returns = input_credit_returns;
        input_credit_returns.fill(0);
        result.protocol_errors = protocol_error_count;

        std::size_t total_occ = 0;
        std::size_t stalled = 0;
        for (std::size_t p = 0; p < NUM_PORTS; ++p) {
            total_occ += input_fifos[p].size();
            if (p > 0 && noc::get_neighbor(router_id, static_cast<noc::Port>(p)) >= 0 &&
                credits[p].get_available_credits() == 0) {
                ++stalled;
            }
        }
        result.local_rci = congestion_monitor.recompute(
            total_occ, stalled, active_directional_neighbors);

        ++cycle_count;
        return result;
    }
};

class SystemCQCARouter : public sc_core::sc_module {
public:
    static constexpr std::size_t NUM_PORTS = 5;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    sc_core::sc_vector<sc_core::sc_fifo_in<noc::Flit>> in_flit;
    sc_core::sc_vector<sc_core::sc_fifo_out<noc::Flit>> out_flit;
    sc_core::sc_vector<sc_core::sc_fifo_in<unsigned>> credit_in;
    sc_core::sc_vector<sc_core::sc_fifo_out<unsigned>> credit_out;

    // 4-bit Regional Congestion Index sideband signals
    sc_core::sc_vector<sc_core::sc_in<unsigned>> rci_in;
    sc_core::sc_vector<sc_core::sc_out<unsigned>> rci_out;

private:
    QCARouterCore core;
    std::array<noc::Flit, NUM_PORTS> staged_flits{};
    std::array<bool, NUM_PORTS> staged_valid{};
    std::array<bool, NUM_PORTS> staged_offered{};
    std::array<noc::Flit, NUM_PORTS> pending_output_flits{};
    std::array<bool, NUM_PORTS> pending_output_valid{};
    std::array<unsigned, NUM_PORTS> pending_credit_returns{};

    void clock_edge() {
        if (reset.read()) {
            core.reset();
            staged_valid.fill(false);
            staged_offered.fill(false);
            pending_output_valid.fill(false);
            pending_credit_returns.fill(0);
            for (std::size_t i = 0; i < NUM_PORTS; ++i) {
                rci_out[i].write(0);
            }
            return;
        }

        // Sample 2-hop neighbor RCI telemetry
        for (std::size_t i = 1; i < NUM_PORTS; ++i) {
            core.set_neighbor_rci(
                static_cast<noc::Port>(i),
                static_cast<uint8_t>(rci_in[i].read()));
        }

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            unsigned returned_credits = 0;
            if (credit_in[i].nb_read(returned_credits)) {
                for (unsigned c = 0; c < returned_credits; ++c) {
                    if (!core.notify_downstream_dequeue(static_cast<noc::Port>(i))) {
                        SC_REPORT_ERROR("SystemCQCARouter", "Invalid credit notification");
                    }
                }
            }
        }

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (pending_credit_returns[i] > 0) {
                if (credit_out[i].nb_write(pending_credit_returns[i])) {
                    pending_credit_returns[i] = 0;
                }
            }
        }

        bool output_blocked = false;
        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (pending_output_valid[i]) {
                if (out_flit[i].nb_write(pending_output_flits[i])) {
                    pending_output_valid[i] = false;
                } else {
                    output_blocked = true;
                }
            }
        }
        if (output_blocked) {
            return;
        }

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (!staged_valid[i]) {
                noc::Flit received{};
                if (in_flit[i].nb_read(received)) {
                    staged_flits[i] = received;
                    staged_valid[i] = true;
                    staged_offered[i] = false;
                }
            }
            if (staged_valid[i] && !staged_offered[i]) {
                staged_offered[i] = core.offer_flit(static_cast<noc::Port>(i), staged_flits[i]);
            }
        }

        const auto result = core.tick();

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (result.input_accepted[i]) {
                staged_valid[i] = false;
                staged_offered[i] = false;
            }
            pending_credit_returns[i] += static_cast<unsigned>(result.input_credit_returns[i]);
            if (result.output_valid[i]) {
                pending_output_flits[i] = result.output_flits[i];
                pending_output_valid[i] = true;
            }
            rci_out[i].write(result.local_rci);
        }
    }

public:
    SystemCQCARouter(sc_core::sc_module_name name, int router_id)
        : sc_core::sc_module(name),
          in_flit("in_flit", NUM_PORTS),
          out_flit("out_flit", NUM_PORTS),
          credit_in("credit_in", NUM_PORTS),
          credit_out("credit_out", NUM_PORTS),
          rci_in("rci_in", NUM_PORTS),
          rci_out("rci_out", NUM_PORTS),
          core(router_id) {
        staged_valid.fill(false);
        staged_offered.fill(false);
        pending_output_valid.fill(false);
        pending_credit_returns.fill(0);

        SC_METHOD(clock_edge);
        sensitive << clk.pos();
        dont_initialize();
    }

    const QCARoutingStatistics& get_statistics() const { return core.get_statistics(); }
    std::size_t get_protocol_error_count() const { return core.get_protocol_error_count(); }
    uint8_t get_regional_rci() const { return core.get_regional_rci(); }
};

class SystemCQCAMesh : public sc_core::sc_module {
public:
    static constexpr int ROWS = 3;
    static constexpr int COLS = 3;
    static constexpr int NUM_ROUTERS = ROWS * COLS;
    static constexpr int NUM_PORTS = 5;
    static constexpr int NUM_CHANNELS = NUM_ROUTERS * NUM_PORTS;
    static constexpr int LINK_FIFO_DEPTH = 4;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    sc_core::sc_vector<sc_core::sc_fifo_in<noc::Flit>> pe_tx{"pe_tx", NUM_ROUTERS};
    sc_core::sc_vector<sc_core::sc_fifo_out<noc::Flit>> pe_rx{"pe_rx", NUM_ROUTERS};
    sc_core::sc_vector<sc_core::sc_fifo_in<unsigned>> pe_credit_return{"pe_credit_return", NUM_ROUTERS};
    sc_core::sc_vector<sc_core::sc_fifo_out<unsigned>> pe_credit_out{"pe_credit_out", NUM_ROUTERS};

private:
    sc_core::sc_vector<SystemCQCARouter> routers{"routers"};
    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>> link_flits{"link_flits"};
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>> link_credits{"link_credits"};
    sc_core::sc_vector<sc_core::sc_signal<unsigned>> link_rci{"link_rci", NUM_CHANNELS};

    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>> boundary_inputs{"boundary_inputs"};
    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>> boundary_outputs{"boundary_outputs"};
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>> boundary_credit_inputs{"boundary_credit_inputs"};
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>> boundary_credit_outputs{"boundary_credit_outputs"};
    sc_core::sc_vector<sc_core::sc_signal<unsigned>> boundary_rci_in{"boundary_rci_in", NUM_CHANNELS};
    sc_core::sc_vector<sc_core::sc_signal<unsigned>> boundary_rci_out{"boundary_rci_out", NUM_CHANNELS};

    static int channel_index(int router_id, noc::Port port) {
        return router_id * NUM_PORTS + static_cast<int>(port);
    }

    static noc::Port opposite_port(noc::Port port) {
        switch (port) {
            case noc::Port::NORTH: return noc::Port::SOUTH;
            case noc::Port::SOUTH: return noc::Port::NORTH;
            case noc::Port::EAST:  return noc::Port::WEST;
            case noc::Port::WEST:  return noc::Port::EAST;
            default:               return noc::Port::LOCAL;
        }
    }

public:
    explicit SystemCQCAMesh(sc_core::sc_module_name name)
        : sc_core::sc_module(name) {
        routers.init(NUM_ROUTERS, [](const char* n, std::size_t idx) {
            return new SystemCQCARouter(n, static_cast<int>(idx));
        });
        link_flits.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<noc::Flit>(n, LINK_FIFO_DEPTH);
        });
        link_credits.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<unsigned>(n, LINK_FIFO_DEPTH);
        });
        boundary_inputs.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<noc::Flit>(n);
        });
        boundary_outputs.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<noc::Flit>(n);
        });
        boundary_credit_inputs.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<unsigned>(n);
        });
        boundary_credit_outputs.init(NUM_CHANNELS, [](const char* n, std::size_t) {
            return new sc_core::sc_fifo<unsigned>(n);
        });

        for (int r = 0; r < NUM_ROUTERS; ++r) {
            routers[r].clk(clk);
            routers[r].reset(reset);

            const std::size_t local = static_cast<std::size_t>(noc::Port::LOCAL);
            const int local_idx = channel_index(r, noc::Port::LOCAL);
            routers[r].in_flit[local](pe_tx[r]);
            routers[r].out_flit[local](pe_rx[r]);
            routers[r].credit_in[local](pe_credit_return[r]);
            routers[r].credit_out[local](pe_credit_out[r]);
            routers[r].rci_in[local](boundary_rci_in[local_idx]);
            routers[r].rci_out[local](boundary_rci_out[local_idx]);

            for (int p = 1; p < NUM_PORTS; ++p) {
                const auto port = static_cast<noc::Port>(p);
                const int neighbor = noc::get_neighbor(r, port);
                const int idx = channel_index(r, port);

                if (neighbor >= 0) {
                    const auto opp = static_cast<std::size_t>(opposite_port(port));
                    routers[r].out_flit[p](link_flits[idx]);
                    routers[neighbor].in_flit[opp](link_flits[idx]);
                    routers[r].credit_in[p](link_credits[idx]);
                    routers[neighbor].credit_out[opp](link_credits[idx]);
                    // Neighbor broadcasts its RCI on opp; router r reads it on port p
                    routers[neighbor].rci_out[opp](link_rci[idx]);
                    routers[r].rci_in[p](link_rci[idx]);
                } else {
                    routers[r].in_flit[p](boundary_inputs[idx]);
                    routers[r].out_flit[p](boundary_outputs[idx]);
                    routers[r].credit_in[p](boundary_credit_inputs[idx]);
                    routers[r].credit_out[p](boundary_credit_outputs[idx]);
                    routers[r].rci_in[p](boundary_rci_in[idx]);
                    routers[r].rci_out[p](boundary_rci_out[idx]);
                }
            }
        }
    }

    const QCARoutingStatistics& get_statistics(int router_id) const {
        return routers[router_id].get_statistics();
    }

    std::size_t get_protocol_error_count(int router_id) const {
        return routers[router_id].get_protocol_error_count();
    }
};

} // namespace noc::novelty

#endif // NOC_QCA_ROUTER_H
