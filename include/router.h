
#ifndef ROUTER_H
#define ROUTER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

#include "flit.h"
#include "input_fifo.h"
#include "routing.h"
#include "arbiter.h"
#include "output_reservation.h"
#include "credit_manager.h"
#include "crossbar.h"

namespace noc {

struct RoutingDecisionTrace {
    uint64_t cycle = 0;
    uint16_t packet_id = 0;
    uint8_t source = 0;
    uint8_t destination = 0;
    int router_id = -1;
    Port input_port = Port::LOCAL;
    Port output_port = Port::LOCAL;
    bool adaptive_alternative = false;
    bool credit_override = false;
    std::array<bool, 5> legal_candidates{};
    std::array<std::size_t, 5> available_credits{};
};

struct RoutingStatistics {
    std::size_t successful_head_decisions = 0;
    std::size_t xy_equivalent_decisions = 0;
    std::size_t adaptive_alternative_decisions = 0;
    std::size_t credit_override_decisions = 0;
    std::size_t contention_events = 0;
    std::array<std::size_t, 5> output_selections{};
};

class RouterCore {

public:
    static constexpr std::size_t NUM_PORTS = 5;
    static constexpr std::size_t FIFO_DEPTH = 4;

    using FlitArray = std::array<Flit, NUM_PORTS>;
    using BoolArray = std::array<bool, NUM_PORTS>;
    using CountArray = std::array<std::size_t, NUM_PORTS>;

    struct CycleResult {
        FlitArray output_flits{};
        BoolArray output_valid{};
        BoolArray input_accepted{};
        CountArray input_credit_returns{};

        std::size_t transfer_count = 0;
        std::size_t protocol_errors = 0;
    };

private:

    int router_id;
    RoutingMode routing_mode;

    // Five input FIFOs.
    std::array<InputFIFO, NUM_PORTS> input_fifos{};

    // Independent round-robin arbiter per output.
    std::array<RoundRobinArbiter, NUM_PORTS> arbiters{};

    // Wormhole output reservations.
    OutputReservationTable reservations{};

    // One credit manager per output.
    std::array<CreditManager, NUM_PORTS> credits{
        CreditManager{FIFO_DEPTH},
        CreditManager{FIFO_DEPTH},
        CreditManager{FIFO_DEPTH},
        CreditManager{FIFO_DEPTH},
        CreditManager{FIFO_DEPTH}
    };

    // 5x5 crossbar.
    Crossbar crossbar{};

    // Pending ingress requests.
    BoolArray ingress_valid{};
    FlitArray ingress_flits{};

    // Registered downstream events.
    CountArray downstream_dequeue_events{};
    CountArray credit_return_due{};

    // Credits returned to upstream input ports.
    CountArray input_credit_returns{};

    std::size_t protocol_error_count = 0;
    uint64_t cycle_count = 0;

    RoutingStatistics routing_statistics{};
    std::vector<RoutingDecisionTrace> routing_trace{};

    // Routing metadata is captured when a HEAD requests an output
    // and committed only if that HEAD successfully crosses the crossbar.
    std::array<int, NUM_PORTS> requested_output{};
    std::array<int, NUM_PORTS> requested_xy_output{};
    std::array<bool, NUM_PORTS> requested_credit_override{};
    std::array<std::array<bool, NUM_PORTS>, NUM_PORTS> requested_candidates{};
    std::array<CountArray, NUM_PORTS> requested_credit_snapshot{};

    // Adaptive routing tie-breaking priority.
    static constexpr std::array<Port, 4>
    ADAPTIVE_PRIORITY = {
        Port::EAST,
        Port::NORTH,
        Port::SOUTH,
        Port::WEST
    };

    // ----------------------------------------------
    // FIND EXISTING PACKET RESERVATION
    // ----------------------------------------------

    int find_reserved_output(
        std::size_t input,
        uint16_t packet_id) const
    {
        int found = -1;

        for (std::size_t output = 0;
             output < NUM_PORTS;
             ++output)
        {
            const auto entry =
                reservations.get_reservation(output);

            if (entry.valid &&
                entry.input_index == input)
            {
                if (entry.packet_id != packet_id) {
                    return -2;
                }

                if (found != -1) {
                    return -2;
                }

                found = static_cast<int>(output);
            }
        }

        return found;
    }

    // ----------------------------------------------
    // ADAPTIVE ROUTING CANDIDATE SELECTION
    // ----------------------------------------------

    int select_candidate(
        const RoutingResult& route) const
    {
        if (route.status != RouteStatus::SUCCESS) {
            return -1;
        }

        int best_output = -1;
        std::size_t best_credits = 0;

        // Select the eligible output with the highest
        // available credits.
        //
        // Candidate iteration order provides tie-breaking:
        // EAST > NORTH > SOUTH > WEST.

        for (Port candidate : ADAPTIVE_PRIORITY) {

            if (!route.contains(candidate)) {
                continue;
            }

            const std::size_t output =
                static_cast<std::size_t>(candidate);

            // A new HEAD cannot use an output reserved
            // by another packet.
            if (!reservations.can_start_head(output)) {
                continue;
            }

            const std::size_t available =
                credits[output].get_available_credits();

            if (available == 0) {
                continue;
            }

            // Strict greater-than preserves the earlier
            // candidate when available credits are equal.
            if (best_output < 0 ||
                available > best_credits)
            {
                best_output = static_cast<int>(output);
                best_credits = available;
            }
        }

        return best_output;
    }

    int select_xy_output(int destination, Port input) const
    {
        const RoutingResult xy_route = compute_route(
            router_id, destination, input, RoutingMode::XY);

        if (xy_route.status != RouteStatus::SUCCESS) {
            return -1;
        }

        // XY has exactly one minimal candidate for a non-local destination.
        for (std::size_t output = 1; output < NUM_PORTS; ++output) {
            if (xy_route.candidates[output]) {
                return static_cast<int>(output);
            }
        }
        return -1;
    }

    bool credit_selection_overrode_priority(
        const RoutingResult& route, int selected_output) const
    {
        // The first currently usable candidate is the tie-priority choice.
        // A different selected output means the credit comparison changed it.
        for (Port candidate : ADAPTIVE_PRIORITY) {
            if (!route.contains(candidate)) continue;
            const std::size_t output = static_cast<std::size_t>(candidate);
            if (!reservations.can_start_head(output)) continue;
            if (credits[output].get_available_credits() == 0) continue;
            return static_cast<int>(output) != selected_output;
        }
        return false;
    }

    // ----------------------------------------------
    // ATOMIC CREDIT PIPELINE UPDATE
    // ----------------------------------------------

    void advance_credit_pipelines(
        const BoolArray& send_events)
    {
        for (std::size_t output = 0;
             output < NUM_PORTS;
             ++output)
        {
            // Events that existed before this clock edge.
            const bool return_event =
                credit_return_due[output] > 0;

            const bool dequeue_event =
                downstream_dequeue_events[output] > 0;

            const bool arrival_event =
                credits[output].get_forward_pending() > 0;

            const CreditManager::CycleEvents events{
                send_events[output],
                arrival_event,
                dequeue_event,
                return_event
            };

            // All events are evaluated from one pre-edge snapshot.
            const auto result = credits[output].cycle(events);

            if (send_events[output] &&
                !result.send_accepted)
            {
                throw std::logic_error(
                    "Credit send failed after a granted transfer");
            }

            // Consume accepted registered events.
            if (result.dequeue_accepted) {
                --downstream_dequeue_events[output];
                ++credit_return_due[output];
            }

            if (result.return_accepted) {
                --credit_return_due[output];
            }

            // If the downstream FIFO is full, an arrival
            // remains in forward_pending and is retried later.
        }
    }

public:

    // ----------------------------------------------
    // CONSTRUCTOR
    // ----------------------------------------------

    explicit RouterCore(
        int id,
        RoutingMode mode = RoutingMode::WEST_FIRST)
        : router_id(id),
          routing_mode(mode)
    {
        if (router_id < 0 ||
            router_id >= NUM_ROUTERS)
        {
            throw std::invalid_argument(
                "Invalid router ID");
        }

        reset();
    }

    // ----------------------------------------------
    // RESET
    // ----------------------------------------------

    void reset()
    {
        for (auto& fifo : input_fifos) {
            fifo.reset();
        }

        for (auto& arbiter : arbiters) {
            arbiter.reset();
        }

        reservations.reset();

        for (auto& credit : credits) {
            credit.reset();
        }

        crossbar.reset();

        ingress_valid.fill(false);
        ingress_flits.fill(Flit{});

        downstream_dequeue_events.fill(0);
        credit_return_due.fill(0);
        input_credit_returns.fill(0);

        protocol_error_count = 0;
        cycle_count = 0;
        routing_statistics = RoutingStatistics{};
        routing_trace.clear();
        requested_output.fill(-1);
        requested_xy_output.fill(-1);
        requested_credit_override.fill(false);
        for (auto& candidates : requested_candidates) candidates.fill(false);
        for (auto& snapshot : requested_credit_snapshot) snapshot.fill(0);
    }

    // ----------------------------------------------
    // BASIC STATUS
    // ----------------------------------------------

    int get_router_id() const {
        return router_id;
    }

    RoutingMode get_routing_mode() const {
        return routing_mode;
    }

    std::size_t get_protocol_error_count() const {
        return protocol_error_count;
    }

    const RoutingStatistics& get_routing_statistics() const {
        return routing_statistics;
    }

    const std::vector<RoutingDecisionTrace>& get_routing_trace() const {
        return routing_trace;
    }

    // ----------------------------------------------
    // INPUT INTERFACE
    // ----------------------------------------------

    // Submit one flit to an input port.
    // The flit enters the FIFO during the next tick.

    bool offer_flit(
        Port input,
        const Flit& flit)
    {
        const auto index =
            static_cast<std::size_t>(input);

        if (index >= NUM_PORTS) {
            return false;
        }

        if (ingress_valid[index]) {
            return false;
        }

        if (!is_valid_flit(flit)) {
            return false;
        }

        ingress_flits[index] = flit;
        ingress_valid[index] = true;

        return true;
    }

    // ----------------------------------------------
    // DOWNSTREAM CREDIT INTERFACE
    // ----------------------------------------------

    // Notify the sender that one flit has been removed
    // from the downstream FIFO associated with this output.
    //
    // The credit is returned through the registered pipeline.

    bool notify_downstream_dequeue(Port output)
    {
        const auto index =
            static_cast<std::size_t>(output);

        if (index >= NUM_PORTS) {
            return false;
        }

        const std::size_t occupancy =
            credits[index].get_fifo_occupancy();

        // Prevent scheduling more dequeues than the number
        // of flits currently occupying the downstream FIFO.
        if (downstream_dequeue_events[index] >= occupancy) {
            return false;
        }

        ++downstream_dequeue_events[index];

        return true;
    }

    // ----------------------------------------------
    // STATUS INTERFACE
    // ----------------------------------------------

    std::size_t get_fifo_occupancy(Port input) const
    {
        const auto index =
            static_cast<std::size_t>(input);

        if (index >= NUM_PORTS) {
            throw std::out_of_range(
                "Invalid input port");
        }

        return input_fifos[index].size();
    }

    std::size_t get_available_credits(Port output) const
    {
        const auto index =
            static_cast<std::size_t>(output);

        if (index >= NUM_PORTS) {
            throw std::out_of_range(
                "Invalid output port");
        }

        return credits[index].get_available_credits();
    }

    bool is_output_reserved(Port output) const
    {
        const auto index =
            static_cast<std::size_t>(output);

        if (index >= NUM_PORTS) {
            throw std::out_of_range(
                "Invalid output port");
        }

        return reservations.is_reserved(index);
    }

    // ----------------------------------------------
    // INPUT CREDIT RETURN INTERFACE
    // ----------------------------------------------

    CountArray take_input_credit_returns()
    {
        CountArray result = input_credit_returns;

        input_credit_returns.fill(0);

        return result;
    }

    // ----------------------------------------------
    // ONE CLOCK CYCLE
    // ----------------------------------------------

    CycleResult tick()
    {
        CycleResult result{};

        // All routing and arbitration decisions use the
        // pre-edge FIFO and reservation state.

        BoolArray send_events{};
        requested_output.fill(-1);
        requested_xy_output.fill(-1);
        requested_credit_override.fill(false);
        for (auto& candidates : requested_candidates) candidates.fill(false);
        for (auto& snapshot : requested_credit_snapshot) {
            for (std::size_t p = 0; p < NUM_PORTS; ++p)
                snapshot[p] = credits[p].get_available_credits();
        }

        std::array<
            RoundRobinArbiter::RequestVector,
            NUM_PORTS
        > requests{};

        for (auto& request : requests) {
            request.fill(false);
        }

        // ------------------------------------------
        // PHASE 1: REQUEST GENERATION
        // ------------------------------------------

        // Each input can request at most one output.

        for (std::size_t input = 0;
             input < NUM_PORTS;
             ++input)
        {
            if (input_fifos[input].empty()) {
                continue;
            }

            const Flit& head =
                input_fifos[input].front();

            if (!is_valid_flit(head)) {
                ++protocol_error_count;
                continue;
            }

            const FlitType type =
                get_flit_type(head);

            const uint16_t packet_id =
                get_packet_id(head);

            const uint8_t destination =
                get_destination(head);

            // --------------------------------------
            // Check existing wormhole reservation.
            // --------------------------------------

            const int reserved_output =
                find_reserved_output(input, packet_id);

            if (reserved_output == -2) {
                ++protocol_error_count;
                continue;
            }

            if (reserved_output >= 0) {

                // A new HEAD cannot replace an active
                // packet reservation.
                if (type == FlitType::HEAD) {
                    ++protocol_error_count;
                    continue;
                }

                const auto output =
                    static_cast<std::size_t>(
                        reserved_output);

                if (credits[output].can_send()) {
                    requests[output][input] = true;
                }

                continue;
            }

            // --------------------------------------
            // An unreserved input must begin with HEAD.
            // --------------------------------------

            if (type != FlitType::HEAD) {
                ++protocol_error_count;
                continue;
            }

            // --------------------------------------
            // Local destination.
            // --------------------------------------

            if (destination == router_id) {

                const std::size_t local_output =
                    static_cast<std::size_t>(
                        Port::LOCAL);

                if (reservations.can_start_head(local_output) &&
                    credits[local_output].can_send())
                {
                    requests[local_output][input] = true;
                    requested_output[input] = static_cast<int>(local_output);
                    requested_xy_output[input] = static_cast<int>(local_output);
                    requested_candidates[input][local_output] = true;
                }

                continue;
            }

            // --------------------------------------
            // Compute routing candidates.
            // --------------------------------------

            const RoutingResult route =
                compute_route(
                    router_id,
                    destination,
                    static_cast<Port>(input),
                    routing_mode
                );

            if (route.status != RouteStatus::SUCCESS) {
                ++protocol_error_count;
                continue;
            }

            // Preserve the legal routing candidates and the credit
            // snapshot used by this cycle's selection decision.
            requested_candidates[input] = route.candidates;

            // --------------------------------------
            // Select adaptive output.
            // --------------------------------------

            const int output =
                select_candidate(route);

            if (output < 0) {
                continue;
            }

            requests[static_cast<std::size_t>(output)][input] = true;
            requested_output[input] = output;
            requested_xy_output[input] =
                select_xy_output(destination, static_cast<Port>(input));
            requested_credit_override[input] =
                credit_selection_overrode_priority(route, output);
        }

        // ------------------------------------------
        // PHASE 2: OUTPUT ARBITRATION
        // ------------------------------------------

        std::array<int, NUM_PORTS> granted_input{};
        granted_input.fill(-1);

        for (std::size_t output = 0;
             output < NUM_PORTS;
             ++output)
        {
            std::size_t request_count = 0;
            for (bool request : requests[output]) {
                if (request) ++request_count;
            }
            if (request_count > 1) {
                ++routing_statistics.contention_events;
            }

            const auto grant =
                arbiters[output].select(
                    requests[output]);

            if (grant.valid) {
                granted_input[output] =
                    static_cast<int>(
                        grant.input_index);
            }
        }

        // ------------------------------------------
        // PHASE 3: CROSSBAR CONNECTIONS
        // ------------------------------------------

        crossbar.reset();

        for (std::size_t output = 0;
             output < NUM_PORTS;
             ++output)
        {
            const int input =
                granted_input[output];

            if (input < 0) {
                continue;
            }

            if (!crossbar.connect(
                    static_cast<std::size_t>(input),
                    output))
            {
                throw std::logic_error(
                    "Crossbar connection conflict");
            }
        }

        FlitArray input_flits{};
        FlitArray output_flits{};

        for (std::size_t input = 0;
             input < NUM_PORTS;
             ++input)
        {
            if (!input_fifos[input].empty()) {
                input_flits[input] =
                    input_fifos[input].front();
            }
        }

        const auto transfer_result =
            crossbar.transfer(
                input_flits,
                output_flits);

        // ------------------------------------------
        // PHASE 4: COMMIT SUCCESSFUL TRANSFERS
        // ------------------------------------------

        for (std::size_t output = 0;
             output < NUM_PORTS;
             ++output)
        {
            const int input =
                granted_input[output];

            if (input < 0) {
                continue;
            }

            const std::size_t input_index =
                static_cast<std::size_t>(input);

            if (!transfer_result.transferred[input_index]) {
                throw std::logic_error(
                    "Granted transfer did not cross crossbar");
            }

            const Flit& flit =
                output_flits[output];

            const FlitType type =
                get_flit_type(flit);

            const uint16_t packet_id =
                get_packet_id(flit);

            // Record the route only for a successfully transferred HEAD.
            if (type == FlitType::HEAD) {
                const int selected = static_cast<int>(output);
                const int xy_output = requested_xy_output[input_index];
                const bool alternative =
                    xy_output >= 0 && selected != xy_output;

                ++routing_statistics.successful_head_decisions;
                ++routing_statistics.output_selections[output];
                if (alternative) {
                    ++routing_statistics.adaptive_alternative_decisions;
                } else {
                    ++routing_statistics.xy_equivalent_decisions;
                }
                if (requested_credit_override[input_index]) {
                    ++routing_statistics.credit_override_decisions;
                }

                RoutingDecisionTrace trace{};
                trace.cycle = cycle_count;
                trace.packet_id = packet_id;
                trace.source = get_source(flit);
                trace.destination = get_destination(flit);
                trace.router_id = router_id;
                trace.input_port = static_cast<Port>(input_index);
                trace.output_port = static_cast<Port>(output);
                trace.adaptive_alternative = alternative;
                trace.credit_override = requested_credit_override[input_index];
                trace.legal_candidates = requested_candidates[input_index];
                trace.available_credits = requested_credit_snapshot[input_index];
                routing_trace.push_back(trace);
            }

            // Schedule credit consumption.
            send_events[output] = true;

            // Remove the transferred flit from its input FIFO.
            const auto fifo_result =
                input_fifos[input_index].cycle(
                    false,
                    Flit{},
                    true
                );

            if (!fifo_result.pop_accepted) {
                throw std::logic_error(
                    "Input FIFO dequeue failed");
            }

            // Return one credit to the upstream sender.
            ++input_credit_returns[input_index];

            // --------------------------------------
            // Acquire reservation after HEAD transfer.
            // --------------------------------------

            if (type == FlitType::HEAD) {

                if (!reservations.acquire(
                        output,
                        input_index,
                        packet_id))
                {
                    throw std::logic_error(
                        "Could not acquire output reservation");
                }

                // Advance round-robin pointer only after
                // a successful HEAD transfer.
                if (!arbiters[output].commit(input_index)) {
                    throw std::logic_error(
                        "Arbiter commit failed");
                }
            }

            // --------------------------------------
            // Release reservation after TAIL transfer.
            // --------------------------------------

            else if (type == FlitType::TAIL) {

                if (!reservations.release(
                        output,
                        input_index,
                        packet_id))
                {
                    throw std::logic_error(
                        "Could not release output reservation");
                }
            }

            result.output_flits[output] = flit;
            result.output_valid[output] = true;

            ++result.transfer_count;
        }

        // ------------------------------------------
        // PHASE 5: APPLY INGRESS FIFO WRITES
        // ------------------------------------------

        // The dequeue phase occurs before this enqueue phase.
        // Therefore, a full FIFO can accept a replacement flit
        // in the same tick after a successful dequeue.

        for (std::size_t input = 0;
             input < NUM_PORTS;
             ++input)
        {
            const auto fifo_result =
                input_fifos[input].cycle(
                    ingress_valid[input],
                    ingress_flits[input],
                    false
                );

            result.input_accepted[input] =
                fifo_result.push_accepted;

            if (fifo_result.push_accepted) {
                ingress_valid[input] = false;
            }
        }

        // ------------------------------------------
        // PHASE 6: COMMIT CREDIT PIPELINE EVENTS
        // ------------------------------------------

        advance_credit_pipelines(send_events);

        result.input_credit_returns =
            take_input_credit_returns();

        result.protocol_errors =
            protocol_error_count;

        ++cycle_count;
        return result;
    }
};

} // namespace noc

#endif // ROUTER_H
