
#ifndef SYSTEMC_ROUTER_H
#define SYSTEMC_ROUTER_H

#include <systemc>
#include <array>
#include <cstddef>
#include <limits>

#include "router.h"

namespace noc {

class SystemCRouter : public sc_core::sc_module {
public:
    static constexpr std::size_t NUM_PORTS = 5;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    // Flit channels.
    sc_core::sc_vector<sc_core::sc_fifo_in<Flit>> in_flit;
    sc_core::sc_vector<sc_core::sc_fifo_out<Flit>> out_flit;

    // Credit-return channels.
    // credit_in[i]: credits received for output port i.
    // credit_out[i]: credits returned for input port i.
    sc_core::sc_vector<sc_core::sc_fifo_in<unsigned>> credit_in;
    sc_core::sc_vector<sc_core::sc_fifo_out<unsigned>> credit_out;

private:
    RouterCore core;

    // Input staging.
    std::array<Flit, NUM_PORTS> staged_flits{};
    std::array<bool, NUM_PORTS> staged_valid{};
    std::array<bool, NUM_PORTS> staged_offered{};

    // Output staging prevents flit loss if a channel is full.
    std::array<Flit, NUM_PORTS> pending_output_flits{};
    std::array<bool, NUM_PORTS> pending_output_valid{};

    // Credit returns are retained until successfully transmitted.
    std::array<unsigned, NUM_PORTS> pending_credit_returns{};

    void clock_edge()
    {
        if (reset.read()) {
            core.reset();

            staged_valid.fill(false);
            staged_offered.fill(false);

            pending_output_valid.fill(false);
            pending_credit_returns.fill(0);

            return;
        }

        // ------------------------------------------------
        // 1. Receive downstream credit-return notifications.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            unsigned returned_credits = 0;

            if (credit_in[i].nb_read(returned_credits)) {
                for (unsigned count = 0;
                     count < returned_credits;
                     ++count) {

                    if (!core.notify_downstream_dequeue(
                            static_cast<Port>(i))) {
                        SC_REPORT_ERROR(
                            "SystemCRouter",
                            "Invalid downstream credit notification"
                        );
                    }
                }
            }
        }

        // ------------------------------------------------
        // 2. Transmit pending credit returns.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (pending_credit_returns[i] > 0) {

                if (credit_out[i].nb_write(
                        pending_credit_returns[i])) {

                    pending_credit_returns[i] = 0;
                }
            }
        }

        // ------------------------------------------------
        // 3. Flush pending output flits.
        // ------------------------------------------------

        bool output_blocked = false;

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (pending_output_valid[i]) {

                if (out_flit[i].nb_write(
                        pending_output_flits[i])) {

                    pending_output_valid[i] = false;
                }
                else {
                    output_blocked = true;
                }
            }
        }

        // Do not advance the core while an earlier output
        // is waiting for channel capacity.
        if (output_blocked) {
            return;
        }

        // ------------------------------------------------
        // 4. Receive new input flits.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {

            if (!staged_valid[i]) {
                Flit received{};

                if (in_flit[i].nb_read(received)) {
                    staged_flits[i] = received;
                    staged_valid[i] = true;
                    staged_offered[i] = false;
                }
            }

            if (staged_valid[i] && !staged_offered[i]) {

                staged_offered[i] = core.offer_flit(
                    static_cast<Port>(i),
                    staged_flits[i]
                );
            }
        }

        // ------------------------------------------------
        // 5. Advance RouterCore by one cycle.
        // ------------------------------------------------

        const RouterCore::CycleResult result = core.tick();

        // ------------------------------------------------
        // 6. Clear accepted input staging entries.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {

            if (result.input_accepted[i]) {
                staged_valid[i] = false;
                staged_offered[i] = false;
            }
        }

        // ------------------------------------------------
        // 7. Queue credit returns for upstream routers.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {

            if (result.input_credit_returns[i] >
                std::numeric_limits<unsigned>::max()
                    - pending_credit_returns[i]) {

                SC_REPORT_ERROR(
                    "SystemCRouter",
                    "Pending credit-return counter overflow"
                );

                continue;
            }

            pending_credit_returns[i] +=
                static_cast<unsigned>(
                    result.input_credit_returns[i]
                );
        }

        // ------------------------------------------------
        // 8. Store newly generated output flits.
        // ------------------------------------------------

        for (std::size_t i = 0; i < NUM_PORTS; ++i) {

            if (result.output_valid[i]) {

                if (pending_output_valid[i]) {
                    SC_REPORT_ERROR(
                        "SystemCRouter",
                        "Output staging overflow"
                    );

                    continue;
                }

                pending_output_flits[i] =
                    result.output_flits[i];

                pending_output_valid[i] = true;
            }
        }
    }

public:
    SystemCRouter(
        sc_core::sc_module_name name,
        int router_id,
        RoutingMode mode = RoutingMode::WEST_FIRST
    )
        : sc_core::sc_module(name),
          in_flit("in_flit", NUM_PORTS),
          out_flit("out_flit", NUM_PORTS),
          credit_in("credit_in", NUM_PORTS),
          credit_out("credit_out", NUM_PORTS),
          core(router_id, mode)
    {
        staged_valid.fill(false);
        staged_offered.fill(false);

        pending_output_valid.fill(false);
        pending_credit_returns.fill(0);

        SC_METHOD(clock_edge);
        sensitive << clk.pos();
        dont_initialize();
    }

    int get_router_id() const
    {
        return core.get_router_id();
    }

    std::size_t get_protocol_error_count() const
    {
        return core.get_protocol_error_count();
    }

    std::size_t get_available_credits(Port output) const
    {
        return core.get_available_credits(output);
    }

    std::size_t get_fifo_occupancy(Port input) const
    {
        return core.get_fifo_occupancy(input);
    }

    const RoutingStatistics& get_routing_statistics() const
    {
        return core.get_routing_statistics();
    }

    const std::vector<RoutingDecisionTrace>& get_routing_trace() const
    {
        return core.get_routing_trace();
    }
};

} // namespace noc

#endif // SYSTEMC_ROUTER_H
