
#ifndef SYSTEMC_NOC_H
#define SYSTEMC_NOC_H

#include <systemc>
#include <cstddef>
#include <stdexcept>

#include "systemc_mesh.h"
#include "processing_element.h"
#include "routing.h"
#include "flit.h"
#include "packet_latency.h"

class SystemCNoC : public sc_core::sc_module
{
public:
    static constexpr int NUM_PES = 9;
    static constexpr int CHANNEL_DEPTH = 4;

    // Clock and reset
    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    // External traffic generator interfaces
    sc_core::sc_vector<sc_core::sc_fifo_in<noc::Flit>> traffic_in;
    sc_core::sc_vector<sc_core::sc_fifo_out<noc::Flit>> received_out;

private:
    // Integrated 3x3 mesh
    SystemCMesh mesh;

    // Shared packet latency monitor and nine Processing Elements
    noc::PacketLatencyMonitor latency_monitor;
    sc_core::sc_vector<noc::ProcessingElement> pes;

    // Internal PE-to-router communication channels
    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>>
        pe_to_router_flits;

    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>>
        router_to_pe_flits;

    // Internal credit communication channels
    sc_core::sc_vector<sc_core::sc_fifo<unsigned>>
        router_to_pe_credits;

    sc_core::sc_vector<sc_core::sc_fifo<unsigned>>
        pe_to_router_credits;

    // Connect all PEs to the corresponding mesh routers
    void connect_pes()
    {
        // Connect mesh clock and reset
        mesh.clk(clk);
        mesh.reset(reset);

        for (int i = 0; i < NUM_PES; i++)
        {
            // Connect PE clock and reset
            pes[i].clk(clk);
            pes[i].reset(reset);

            // External traffic generator -> PE
            pes[i].traffic_in(traffic_in[i]);

            // PE -> External packet consumer
            pes[i].received_out(received_out[i]);

            // PE TX -> Internal FIFO -> Router LOCAL input
            pes[i].router_tx(pe_to_router_flits[i]);
            mesh.pe_tx[i](pe_to_router_flits[i]);

            // Router LOCAL output -> Internal FIFO -> PE RX
            mesh.pe_rx[i](router_to_pe_flits[i]);
            pes[i].router_rx(router_to_pe_flits[i]);

            // Router returns injection credits to PE
            mesh.pe_credit_out[i](router_to_pe_credits[i]);
            pes[i].router_tx_credit(router_to_pe_credits[i]);

            // PE returns receive credits to router
            pes[i].router_rx_credit(pe_to_router_credits[i]);
            mesh.pe_credit_return[i](pe_to_router_credits[i]);
        }
    }

public:
    SystemCNoC(
        sc_core::sc_module_name name,
        noc::RoutingMode mode = noc::RoutingMode::WEST_FIRST)
        : sc_core::sc_module(name),

          traffic_in("traffic_in", NUM_PES),
          received_out("received_out", NUM_PES),

          mesh("mesh", mode),
          pes("pes"),

          pe_to_router_flits("pe_to_router_flits"),
          router_to_pe_flits("router_to_pe_flits"),

          router_to_pe_credits("router_to_pe_credits"),
          pe_to_router_credits("pe_to_router_credits")
    {
        // Create nine Processing Elements
        pes.init(
            NUM_PES,
            [this](const char* name, std::size_t index)
            {
                return new noc::ProcessingElement(
                    name,
                    static_cast<unsigned>(index),
                    &latency_monitor);
            });

        // Create PE-to-router flit channels
        pe_to_router_flits.init(
            NUM_PES,
            [](const char* name, std::size_t)
            {
                return new sc_core::sc_fifo<noc::Flit>(
                    name,
                    CHANNEL_DEPTH);
            });

        // Create router-to-PE flit channels
        router_to_pe_flits.init(
            NUM_PES,
            [](const char* name, std::size_t)
            {
                return new sc_core::sc_fifo<noc::Flit>(
                    name,
                    CHANNEL_DEPTH);
            });

        // Create router-to-PE credit channels
        router_to_pe_credits.init(
            NUM_PES,
            [](const char* name, std::size_t)
            {
                return new sc_core::sc_fifo<unsigned>(
                    name,
                    CHANNEL_DEPTH);
            });

        // Create PE-to-router credit channels
        pe_to_router_credits.init(
            NUM_PES,
            [](const char* name, std::size_t)
            {
                return new sc_core::sc_fifo<unsigned>(
                    name,
                    CHANNEL_DEPTH);
            });

        // Establish all connections
        connect_pes();
    }

    // Packet latency instrumentation
    const noc::PacketLatencyMonitor& get_packet_latency_monitor() const
    {
        return latency_monitor;
    }

    // Diagnostic getters

    unsigned get_pe_tx_credits(int pe_id) const
    {
        if (pe_id < 0 || pe_id >= NUM_PES)
        {
            throw std::out_of_range("Invalid PE ID");
        }

        return pes[pe_id].get_available_tx_credits();
    }

    unsigned get_pe_transmitted_flits(int pe_id) const
    {
        if (pe_id < 0 || pe_id >= NUM_PES)
        {
            throw std::out_of_range("Invalid PE ID");
        }

        return pes[pe_id].get_transmitted_flits();
    }

    unsigned get_pe_received_flits(int pe_id) const
    {
        if (pe_id < 0 || pe_id >= NUM_PES)
        {
            throw std::out_of_range("Invalid PE ID");
        }

        return pes[pe_id].get_received_flits();
    }

    unsigned get_pe_protocol_errors(int pe_id) const
    {
        if (pe_id < 0 || pe_id >= NUM_PES)
        {
            throw std::out_of_range("Invalid PE ID");
        }

        return pes[pe_id].get_protocol_error_count();
    }

    const noc::RoutingStatistics& get_router_routing_statistics(int router_id) const
    {
        return mesh.get_routing_statistics(router_id);
    }

    const std::vector<noc::RoutingDecisionTrace>& get_router_routing_trace(int router_id) const
    {
        return mesh.get_routing_trace(router_id);
    }

    unsigned get_router_protocol_errors(int router_id) const
    {
        return mesh.get_protocol_error_count(router_id);
    }

    unsigned get_router_credits(
        int router_id,
        noc::Port port) const
    {
        return mesh.get_available_credits(router_id, port);
    }

    std::size_t get_router_fifo_occupancy(
        int router_id,
        noc::Port input) const
    {
        return mesh.get_fifo_occupancy(router_id, input);
    }
};

#endif // SYSTEMC_NOC_H
