
#ifndef SYSTEMC_NOC_TRAFFIC_H
#define SYSTEMC_NOC_TRAFFIC_H

#include <systemc>
#include <cstddef>

#include "systemc_noc.h"
#include "systemc_traffic_generator_manifest.h"

class SystemCNoCTraffic : public sc_core::sc_module
{
public:
    static constexpr unsigned NUM_PES = 9;
    static constexpr int TRAFFIC_FIFO_DEPTH = 64;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    // Received flits from each PE are exposed to the testbench.
    sc_core::sc_vector<sc_core::sc_fifo_out<noc::Flit>>
        received_out;

private:
    // Existing integrated NoC
    SystemCNoC noc_system;

    // Clock-driven traffic generator
    noc::SystemCTrafficGenerator traffic_generator;

    // Traffic generator -> NoC input channels
    sc_core::sc_vector<sc_core::sc_fifo<noc::Flit>>
        traffic_channels;

    void connect_modules()
    {
        noc_system.clk(clk);
        noc_system.reset(reset);

        traffic_generator.clk(clk);
        traffic_generator.reset(reset);

        for (unsigned i = 0; i < NUM_PES; ++i)
        {
            // Traffic generator -> NoC -> PE
            traffic_generator.pe_traffic_out[i](
                traffic_channels[i]);

            noc_system.traffic_in[i](
                traffic_channels[i]);

            // PE reception -> external testbench
            noc_system.received_out[i](
                received_out[i]);
        }
    }

public:
    SystemCNoCTraffic(
        sc_core::sc_module_name name,
        noc::TrafficPattern pattern =
            noc::TrafficPattern::UNIFORM_RANDOM,
        double injection_probability = 0.05,
        unsigned seed = 101,
        unsigned hotspot = 4,
        noc::RoutingMode routing_mode =
            noc::RoutingMode::XY)
        : sc_core::sc_module(name),

          received_out("received_out", NUM_PES),

          noc_system("noc_system", routing_mode),

          traffic_generator(
              "traffic_generator",
              pattern,
              injection_probability,
              seed,
              hotspot),

          traffic_channels("traffic_channels")
    {
        traffic_channels.init(
            NUM_PES,
            [](const char* channel_name, std::size_t)
            {
                return new sc_core::sc_fifo<noc::Flit>(
                    channel_name,
                    TRAFFIC_FIFO_DEPTH);
            });

        connect_modules();
    }

    // Load the same precomputed packet/flit schedule for each routing run.
    void load_manifest(const noc::TrafficManifest& manifest)
    {
        traffic_generator.load_manifest(manifest);
    }

    std::uint64_t get_manifest_scheduled_flits() const
    {
        return traffic_generator.get_manifest_scheduled_flits();
    }

    std::uint64_t get_manifest_forward_backpressure() const
    {
        return traffic_generator.get_manifest_forward_backpressure();
    }

    std::uint64_t get_manifest_flit_count() const
    {
        return traffic_generator.get_manifest_flit_count();
    }

    // Configure traffic before simulation starts.
    void set_injection_probability(double probability)
    {
        traffic_generator.set_injection_probability(probability);
    }

    void set_packet_length_range(
        unsigned minimum,
        unsigned maximum)
    {
        traffic_generator.set_packet_length_range(
            minimum,
            maximum);
    }

    void set_traffic_pattern(noc::TrafficPattern pattern)
    {
        traffic_generator.set_pattern(pattern);
    }

    // Traffic generator statistics
    std::uint64_t get_generated_packets() const
    {
        return traffic_generator.get_generated_packets();
    }

    std::uint64_t get_completed_injection_packets() const
    {
        return traffic_generator.get_completed_packets();
    }

    std::uint64_t get_generated_flits() const
    {
        return traffic_generator.get_injected_flits();
    }

    // Packet latency instrumentation
    noc::PacketLatencyReport get_packet_latency_report(
        double clock_period_ns) const
    {
        return noc_system.get_packet_latency_monitor().get_report(
            clock_period_ns);
    }

    const std::vector<noc::PacketLatencyRecord>&
    get_packet_latency_records() const
    {
        return noc_system.get_packet_latency_monitor().get_records();
    }

    // PE statistics
    unsigned get_pe_transmitted_flits(int pe_id) const
    {
        return noc_system.get_pe_transmitted_flits(pe_id);
    }

    unsigned get_pe_received_flits(int pe_id) const
    {
        return noc_system.get_pe_received_flits(pe_id);
    }

    unsigned get_pe_protocol_errors(int pe_id) const
    {
        return noc_system.get_pe_protocol_errors(pe_id);
    }

    // Routing instrumentation
    const noc::RoutingStatistics& get_router_routing_statistics(int router_id) const
    {
        return noc_system.get_router_routing_statistics(router_id);
    }

    const std::vector<noc::RoutingDecisionTrace>& get_router_routing_trace(int router_id) const
    {
        return noc_system.get_router_routing_trace(router_id);
    }

    // Router statistics
    unsigned get_router_protocol_errors(int router_id) const
    {
        return noc_system.get_router_protocol_errors(router_id);
    }

    unsigned get_router_credits(
        int router_id,
        noc::Port port) const
    {
        return noc_system.get_router_credits(router_id, port);
    }
};

#endif // SYSTEMC_NOC_TRAFFIC_H
