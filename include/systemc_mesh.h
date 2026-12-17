
#ifndef SYSTEMC_MESH_H
#define SYSTEMC_MESH_H

#include <systemc>
#include <cstddef>
#include <stdexcept>

#include "systemc_router.h"
#include "routing.h"
#include "flit.h"

using namespace sc_core;

class SystemCMesh : public sc_module
{
public:
    static constexpr int ROWS = 3;
    static constexpr int COLS = 3;
    static constexpr int NUM_ROUTERS = ROWS * COLS;
    static constexpr int NUM_PORTS = 5;
    static constexpr int NUM_CHANNELS = NUM_ROUTERS * NUM_PORTS;
    static constexpr int LINK_FIFO_DEPTH = 4;

    // Clock and reset
    sc_in<bool> clk{"clk"};
    sc_in<bool> reset{"reset"};

    // Processing Element interfaces
    sc_vector<sc_fifo_in<noc::Flit>> pe_tx;
    sc_vector<sc_fifo_out<noc::Flit>> pe_rx;

    sc_vector<sc_fifo_in<unsigned>> pe_credit_return;
    sc_vector<sc_fifo_out<unsigned>> pe_credit_out;

private:
    // Nine SystemC routers
    sc_vector<noc::SystemCRouter> routers;

    // Internal router-to-router channels
    sc_vector<sc_fifo<noc::Flit>> link_flits;
    sc_vector<sc_fifo<unsigned>> link_credits;

    // Boundary channels
    sc_vector<sc_fifo<noc::Flit>> boundary_inputs;
    sc_vector<sc_fifo<noc::Flit>> boundary_outputs;

    sc_vector<sc_fifo<unsigned>> boundary_credit_inputs;
    sc_vector<sc_fifo<unsigned>> boundary_credit_outputs;

    // Convert router ID and port into a channel index
    static int channel_index(int router_id, noc::Port port)
    {
        return router_id * NUM_PORTS +
               static_cast<int>(port);
    }

    // Convert Port enum into a sc_vector index
    static std::size_t port_index(noc::Port port)
    {
        return static_cast<std::size_t>(port);
    }

    // Get neighbouring router ID
    static int get_neighbor_id(int router_id, noc::Port port)
    {
        const int x = router_id % COLS;
        const int y = router_id / COLS;

        switch (port)
        {
            case noc::Port::NORTH:
                return (y < ROWS - 1) ? router_id + COLS : -1;

            case noc::Port::EAST:
                return (x < COLS - 1) ? router_id + 1 : -1;

            case noc::Port::SOUTH:
                return (y > 0) ? router_id - COLS : -1;

            case noc::Port::WEST:
                return (x > 0) ? router_id - 1 : -1;

            default:
                return -1;
        }
    }

    // Get opposite directional port
    static noc::Port opposite_port(noc::Port port)
    {
        switch (port)
        {
            case noc::Port::NORTH:
                return noc::Port::SOUTH;

            case noc::Port::SOUTH:
                return noc::Port::NORTH;

            case noc::Port::EAST:
                return noc::Port::WEST;

            case noc::Port::WEST:
                return noc::Port::EAST;

            default:
                return noc::Port::LOCAL;
        }
    }

    // Connect all routers and channels
    void connect_routers()
    {
        for (int router_id = 0;
             router_id < NUM_ROUTERS;
             router_id++)
        {
            // Connect clock and reset
            routers[router_id].clk(clk);
            routers[router_id].reset(reset);

            // LOCAL port connections
            const std::size_t local =
                port_index(noc::Port::LOCAL);

            routers[router_id].in_flit[local](
                pe_tx[router_id]);

            routers[router_id].out_flit[local](
                pe_rx[router_id]);

            routers[router_id].credit_in[local](
                pe_credit_return[router_id]);

            routers[router_id].credit_out[local](
                pe_credit_out[router_id]);

            // Directional port connections
            for (int p = 1; p < NUM_PORTS; p++)
            {
                const noc::Port port =
                    static_cast<noc::Port>(p);

                const int neighbor_id =
                    get_neighbor_id(router_id, port);

                const int index =
                    channel_index(router_id, port);

                if (neighbor_id >= 0)
                {
                    const noc::Port neighbor_port =
                        opposite_port(port);

                    const std::size_t neighbor_index =
                        port_index(neighbor_port);

                    // Flit channel:
                    // Source router -> neighbouring router
                    routers[router_id].out_flit[
                        static_cast<std::size_t>(p)](
                            link_flits[index]);

                    routers[neighbor_id].in_flit[
                        neighbor_index](
                            link_flits[index]);

                    // Credit channel:
                    // Neighbour router -> source router
                    routers[router_id].credit_in[
                        static_cast<std::size_t>(p)](
                            link_credits[index]);

                    routers[neighbor_id].credit_out[
                        neighbor_index](
                            link_credits[index]);
                }
                else
                {
                    // Boundary input
                    routers[router_id].in_flit[
                        static_cast<std::size_t>(p)](
                            boundary_inputs[index]);

                    // Boundary output
                    routers[router_id].out_flit[
                        static_cast<std::size_t>(p)](
                            boundary_outputs[index]);

                    // Boundary credit input
                    routers[router_id].credit_in[
                        static_cast<std::size_t>(p)](
                            boundary_credit_inputs[index]);

                    // Boundary credit output
                    routers[router_id].credit_out[
                        static_cast<std::size_t>(p)](
                            boundary_credit_outputs[index]);
                }
            }
        }
    }

public:
    SystemCMesh(
        sc_module_name name,
        noc::RoutingMode mode = noc::RoutingMode::WEST_FIRST)
        : sc_module(name),

          pe_tx("pe_tx", NUM_ROUTERS),
          pe_rx("pe_rx", NUM_ROUTERS),

          pe_credit_return("pe_credit_return", NUM_ROUTERS),
          pe_credit_out("pe_credit_out", NUM_ROUTERS),

          routers("routers"),

          link_flits("link_flits"),
          link_credits("link_credits"),

          boundary_inputs("boundary_inputs"),
          boundary_outputs("boundary_outputs"),

          boundary_credit_inputs("boundary_credit_inputs"),
          boundary_credit_outputs("boundary_credit_outputs")
    {
        // Create nine routers
        routers.init(
            NUM_ROUTERS,
            [mode](const char* name, std::size_t index)
            {
                return new noc::SystemCRouter(
                    name,
                    static_cast<int>(index),
                    mode);
            });

        // Create internal flit channels
        link_flits.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<noc::Flit>(
                    name,
                    LINK_FIFO_DEPTH);
            });

        // Create internal credit channels
        link_credits.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<unsigned>(
                    name,
                    LINK_FIFO_DEPTH);
            });

        // Create boundary channels
        boundary_inputs.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<noc::Flit>(name);
            });

        boundary_outputs.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<noc::Flit>(name);
            });

        boundary_credit_inputs.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<unsigned>(name);
            });

        boundary_credit_outputs.init(
            NUM_CHANNELS,
            [](const char* name, std::size_t)
            {
                return new sc_fifo<unsigned>(name);
            });

        // Establish all connections
        connect_routers();
    }

    // Get available credits for a router port
    unsigned get_available_credits(
        int router_id,
        noc::Port port) const
    {
        if (router_id < 0 || router_id >= NUM_ROUTERS)
        {
            throw std::out_of_range("Invalid router ID");
        }

        return routers[router_id].get_available_credits(port);
    }

    // Get FIFO occupancy for a router port
    std::size_t get_fifo_occupancy(
        int router_id,
        noc::Port port) const
    {
        if (router_id < 0 || router_id >= NUM_ROUTERS)
        {
            throw std::out_of_range("Invalid router ID");
        }

        return routers[router_id].get_fifo_occupancy(port);
    }

    const noc::RoutingStatistics& get_routing_statistics(int router_id) const
    {
        if (router_id < 0 || router_id >= NUM_ROUTERS)
        {
            throw std::out_of_range("Invalid router ID");
        }
        return routers[router_id].get_routing_statistics();
    }

    const std::vector<noc::RoutingDecisionTrace>& get_routing_trace(int router_id) const
    {
        if (router_id < 0 || router_id >= NUM_ROUTERS)
        {
            throw std::out_of_range("Invalid router ID");
        }
        return routers[router_id].get_routing_trace();
    }

    // Get protocol error count
    unsigned get_protocol_error_count(int router_id) const
    {
        if (router_id < 0 || router_id >= NUM_ROUTERS)
        {
            throw std::out_of_range("Invalid router ID");
        }

        return routers[router_id].get_protocol_error_count();
    }
};

#endif // SYSTEMC_MESH_H
