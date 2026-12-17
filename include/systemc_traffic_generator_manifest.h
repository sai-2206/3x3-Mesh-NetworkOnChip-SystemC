
#ifndef SYSTEMC_TRAFFIC_GENERATOR_H
#define SYSTEMC_TRAFFIC_GENERATOR_H

#include <systemc>
#include <array>
#include <cstdint>
#include <random>
#include <vector>
#include <deque>
#include <stdexcept>

#include "traffic_generator.h"
#include "flit.h"
#include "traffic_manifest.h"

namespace noc
{

class SystemCTrafficGenerator : public sc_core::sc_module
{
public:
    static constexpr unsigned NUM_PES = 9;

    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    sc_core::sc_vector<sc_core::sc_fifo_out<Flit>>
        pe_traffic_out;

private:
    std::array<TrafficGenerator, NUM_PES> generators;

    std::array<std::vector<Flit>, NUM_PES> active_packets;
    std::array<unsigned, NUM_PES> next_flit_index{};
    std::array<bool, NUM_PES> packet_active{};

    std::mt19937 length_rng;

    double injection_probability = 0.10;
    unsigned next_packet_id = 0;
    unsigned packet_length_min = 4;
    unsigned packet_length_max = 8;

    // Statistics
    std::uint64_t generated_packets = 0;
    std::uint64_t completed_packets = 0;
    std::uint64_t injected_flits = 0;
    std::uint64_t injection_opportunities = 0;

    // Fixed-manifest replay state. Each PE has at most one offered flit per
    // cycle; events are replayed at their recorded cycle, independent of mode.
    bool manifest_mode = false;
    TrafficManifest manifest;
    std::array<std::size_t, NUM_PES> manifest_cursor{};
    std::array<std::deque<Flit>, NUM_PES> manifest_pending{};
    std::uint64_t manifest_cycle = 0;
    std::uint64_t manifest_scheduled_flits = 0;
    std::uint64_t manifest_forward_backpressure = 0;

    // Select packet length
    unsigned select_packet_length()
    {
        std::uniform_int_distribution<unsigned> distribution(
            packet_length_min,
            packet_length_max);

        return distribution(length_rng);
    }

    // Generate a new packet for one PE
    void start_packet(unsigned pe_id)
    {
        const unsigned packet_length = select_packet_length();

        const unsigned packet_id = next_packet_id;
        next_packet_id = (next_packet_id + 1) & 0xFFFF;

        active_packets[pe_id] =
            generators[pe_id].generate_packet(
                pe_id,
                packet_id,
                packet_length);

        next_flit_index[pe_id] = 0;
        packet_active[pe_id] = true;

        ++generated_packets;
    }

    // Transmit one flit from an active packet
    void transmit_packet_flit(unsigned pe_id)
    {
        if (!packet_active[pe_id])
        {
            return;
        }

        const unsigned index = next_flit_index[pe_id];

        if (index >= active_packets[pe_id].size())
        {
            packet_active[pe_id] = false;
            return;
        }

        if (pe_traffic_out[pe_id].nb_write(
                active_packets[pe_id][index]))
        {
            ++injected_flits;
            ++next_flit_index[pe_id];

            if (next_flit_index[pe_id] ==
                active_packets[pe_id].size())
            {
                packet_active[pe_id] = false;
                active_packets[pe_id].clear();

                ++completed_packets;
            }
        }
    }

    // Clocked traffic-generation process
    void clock_edge()
    {
        if (reset.read())
        {
            reset_statistics();
            if (manifest_mode)
                generated_packets = manifest.packets.size();

            for (unsigned i = 0; i < NUM_PES; ++i)
            {
                active_packets[i].clear();
                next_flit_index[i] = 0;
                packet_active[i] = false;
            }

            manifest_cursor.fill(0);
            for (auto& pending : manifest_pending)
                pending.clear();
            manifest_cycle = 0;
            manifest_scheduled_flits = 0;
            manifest_forward_backpressure = 0;
            return;
        }

        if (manifest_mode)
        {
            for (unsigned pe_id = 0; pe_id < NUM_PES; ++pe_id)
            {
                const auto& events = manifest.events_by_pe[pe_id];
                std::size_t& cursor = manifest_cursor[pe_id];

                // Phase 1: schedule every manifest event due on this cycle.
                // Scheduling is independent of downstream FIFO availability.
                while (cursor < events.size() &&
                       events[cursor].cycle <= manifest_cycle)
                {
                    manifest_pending[pe_id].push_back(events[cursor].flit);
                    ++manifest_scheduled_flits;
                    ++cursor;
                }

                // Phase 2: hand off at most one queued flit per PE per cycle.
                // A full FIFO delays the handoff, not the manifest event.
                if (!manifest_pending[pe_id].empty())
                {
                    const Flit& next = manifest_pending[pe_id].front();

                    if (pe_traffic_out[pe_id].nb_write(next))
                    {
                        if (get_flit_type(next) == FlitType::TAIL)
                            ++completed_packets;

                        ++injected_flits;
                        manifest_pending[pe_id].pop_front();
                    }
                    else
                    {
                        ++manifest_forward_backpressure;
                    }
                }
            }

            ++manifest_cycle;
            return;
        }

        for (unsigned pe_id = 0; pe_id < NUM_PES; ++pe_id)
        {
            if (packet_active[pe_id])
            {
                transmit_packet_flit(pe_id);
            }
            else
            {
                ++injection_opportunities;

                if (generators[pe_id].should_inject(
                        injection_probability))
                {
                    start_packet(pe_id);
                }
            }
        }
    }

    void reset_statistics()
    {
        generated_packets = 0;
        completed_packets = 0;
        injected_flits = 0;
        injection_opportunities = 0;
        next_packet_id = 0;
    }

public:
    SystemCTrafficGenerator(
        sc_core::sc_module_name name,
        TrafficPattern pattern = TrafficPattern::UNIFORM_RANDOM,
        double probability = 0.10,
        unsigned seed = 101,
        unsigned hotspot = 4)
        : sc_core::sc_module(name),
          pe_traffic_out("pe_traffic_out", NUM_PES),
          generators{
              TrafficGenerator(pattern, seed + 0, hotspot),
              TrafficGenerator(pattern, seed + 1, hotspot),
              TrafficGenerator(pattern, seed + 2, hotspot),
              TrafficGenerator(pattern, seed + 3, hotspot),
              TrafficGenerator(pattern, seed + 4, hotspot),
              TrafficGenerator(pattern, seed + 5, hotspot),
              TrafficGenerator(pattern, seed + 6, hotspot),
              TrafficGenerator(pattern, seed + 7, hotspot),
              TrafficGenerator(pattern, seed + 8, hotspot)
          },
          length_rng(seed + 1000)
    {
        if (probability < 0.0 || probability > 1.0)
        {
            throw std::invalid_argument(
                "Injection probability must be between 0 and 1");
        }

        injection_probability = probability;

        SC_METHOD(clock_edge);
        sensitive << clk.pos();
        dont_initialize();
    }

    // Load a deterministic manifest before simulation starts.
    void load_manifest(const TrafficManifest& selected_manifest)
    {
        manifest = selected_manifest;
        manifest_mode = true;
        manifest_cursor.fill(0);
        for (auto& pending : manifest_pending)
            pending.clear();
        manifest_cycle = 0;
        manifest_scheduled_flits = 0;
        manifest_forward_backpressure = 0;
        generated_packets = manifest.packets.size();
        completed_packets = 0;
        injected_flits = 0;
        injection_opportunities = 0;
    }

    std::uint64_t get_manifest_scheduled_flits() const
    {
        return manifest_scheduled_flits;
    }

    std::uint64_t get_manifest_forward_backpressure() const
    {
        return manifest_forward_backpressure;
    }

    std::uint64_t get_manifest_flit_count() const
    {
        return manifest.total_flits;
    }

    // Configure injection probability before simulation
    void set_injection_probability(double probability)
    {
        if (probability < 0.0 || probability > 1.0)
        {
            throw std::invalid_argument(
                "Injection probability must be between 0 and 1");
        }

        injection_probability = probability;
    }

    // Configure supported packet lengths
    void set_packet_length_range(
        unsigned minimum,
        unsigned maximum)
    {
        if (minimum < TrafficGenerator::MIN_PACKET_LENGTH ||
            maximum > TrafficGenerator::MAX_PACKET_LENGTH ||
            minimum > maximum)
        {
            throw std::invalid_argument(
                "Invalid packet length range");
        }

        packet_length_min = minimum;
        packet_length_max = maximum;
    }

    // Change traffic pattern
    void set_pattern(TrafficPattern pattern)
    {
        for (auto& generator : generators)
        {
            generator.set_pattern(pattern);
        }
    }

    // Statistics getters
    std::uint64_t get_generated_packets() const
    {
        return generated_packets;
    }

    std::uint64_t get_completed_packets() const
    {
        return completed_packets;
    }

    std::uint64_t get_injected_flits() const
    {
        return injected_flits;
    }

    std::uint64_t get_injection_opportunities() const
    {
        return injection_opportunities;
    }

    bool is_packet_active(unsigned pe_id) const
    {
        if (pe_id >= NUM_PES)
        {
            throw std::out_of_range("Invalid PE ID");
        }

        return packet_active[pe_id];
    }
};

} // namespace noc

#endif // SYSTEMC_TRAFFIC_GENERATOR_H
