#ifndef TRAFFIC_MANIFEST_H
#define TRAFFIC_MANIFEST_H

#include <array>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

#include "traffic_generator.h"

namespace noc
{
struct ManifestPacket
{
    unsigned packet_id = 0;
    unsigned source = 0;
    unsigned destination = 0;
    unsigned length = 0;
    std::uint64_t start_cycle = 0;
};

struct ManifestFlitEvent
{
    std::uint64_t cycle = 0;
    Flit flit{};
};

struct TrafficManifest
{
    std::vector<ManifestPacket> packets;
    std::array<std::vector<ManifestFlitEvent>, 9> events_by_pe;
    std::uint64_t total_flits = 0;
    std::uint64_t generation_cycles = 0;
    std::uint64_t replay_cycles = 0;
    std::uint64_t hash = 14695981039346656037ULL;
};

inline void manifest_hash_byte(std::uint64_t& hash, std::uint8_t byte)
{
    hash ^= byte;
    hash *= 1099511628211ULL;
}

inline void manifest_hash_u64(std::uint64_t& hash, std::uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i)
        manifest_hash_byte(hash, static_cast<std::uint8_t>(value >> (i * 8)));
}

inline TrafficManifest build_traffic_manifest(
    TrafficPattern pattern,
    double injection_probability,
    unsigned seed,
    unsigned hotspot,
    unsigned packet_length,
    unsigned generation_cycles)
{
    if (injection_probability < 0.0 || injection_probability > 1.0)
        throw std::invalid_argument("Manifest probability must be in [0,1]");
    if (packet_length < TrafficGenerator::MIN_PACKET_LENGTH ||
        packet_length > TrafficGenerator::MAX_PACKET_LENGTH)
        throw std::invalid_argument("Invalid manifest packet length");
    if (hotspot >= 9)
        throw std::invalid_argument("Invalid hotspot PE");

    TrafficManifest manifest;
    manifest.generation_cycles = generation_cycles;

    std::array<TrafficGenerator, 9> generators{
        TrafficGenerator(pattern, seed + 0, hotspot),
        TrafficGenerator(pattern, seed + 1, hotspot),
        TrafficGenerator(pattern, seed + 2, hotspot),
        TrafficGenerator(pattern, seed + 3, hotspot),
        TrafficGenerator(pattern, seed + 4, hotspot),
        TrafficGenerator(pattern, seed + 5, hotspot),
        TrafficGenerator(pattern, seed + 6, hotspot),
        TrafficGenerator(pattern, seed + 7, hotspot),
        TrafficGenerator(pattern, seed + 8, hotspot)
    };
    std::mt19937 length_rng(seed + 1000);
    struct Active
    {
        bool active = false;
        unsigned packet_index = 0;
        unsigned next_flit = 0;
        std::vector<Flit> flits;
    };
    std::array<Active, 9> active{};

    unsigned next_packet_id = 0;
    std::uint64_t cycle = 0;
    bool any_active = false;

    do
    {
        any_active = false;

        // Snapshot which PEs were active at the beginning of this edge.
        std::array<bool, 9> active_at_edge{};
        for (unsigned pe = 0; pe < 9; ++pe)
            active_at_edge[pe] = active[pe].active;

        // Existing active packets emit one flit per cycle.
        for (unsigned pe = 0; pe < 9; ++pe)
        {
            Active& state = active[pe];
            if (!active_at_edge[pe])
                continue;

            const Flit& flit = state.flits[state.next_flit];
            manifest.events_by_pe[pe].push_back({cycle, flit});
            ++manifest.total_flits;
            ++state.next_flit;

            if (state.next_flit == state.flits.size())
            {
                state.active = false;
                state.flits.clear();
            }
            else
            {
                any_active = true;
            }
        }

        // Idle PEs get one injection opportunity per cycle, but only during
        // the generation window. A packet started here sends HEAD next cycle.
        if (cycle < generation_cycles)
        {
            for (unsigned pe = 0; pe < 9; ++pe)
            {
                Active& state = active[pe];
                if (active_at_edge[pe])
                    continue;

                if (generators[pe].should_inject(injection_probability))
                {
                    const unsigned length = packet_length;
                    const unsigned packet_id = next_packet_id++ & 0xFFFFU;
                    std::vector<Flit> packet =
                        generators[pe].generate_packet(pe, packet_id, length);
                    const unsigned destination = get_destination(packet.front());

                    manifest.packets.push_back(
                        {packet_id, pe, destination, length, cycle});

                    state.active = true;
                    state.packet_index =
                        static_cast<unsigned>(manifest.packets.size() - 1);
                    state.next_flit = 0;
                    state.flits = std::move(packet);
                    any_active = true;
                }
            }
        }

        ++cycle;
        any_active = false;
        for (const auto& state : active)
            any_active = any_active || state.active;
    } while (cycle < generation_cycles || any_active);

    manifest.replay_cycles = cycle;
    std::uint64_t hash = manifest.hash;
    manifest_hash_u64(hash, generation_cycles);
    manifest_hash_u64(hash, seed);
    manifest_hash_u64(hash, static_cast<unsigned>(pattern));
    for (const auto& packet : manifest.packets)
    {
        manifest_hash_u64(hash, packet.packet_id);
        manifest_hash_u64(hash, packet.source);
        manifest_hash_u64(hash, packet.destination);
        manifest_hash_u64(hash, packet.length);
        manifest_hash_u64(hash, packet.start_cycle);
    }
    for (unsigned pe = 0; pe < 9; ++pe)
        for (const auto& event : manifest.events_by_pe[pe])
        {
            manifest_hash_u64(hash, event.cycle);
            manifest_hash_u64(hash, get_packet_id(event.flit));
            manifest_hash_u64(hash, get_sequence(event.flit));
        }
    manifest.hash = hash;
    return manifest;
}

inline bool write_traffic_manifest_csv(
    const TrafficManifest& manifest,
    const std::string& path)
{
    std::ofstream out(path);
    if (!out)
        return false;
    out << "packet_id,source,destination,length,start_cycle,head_offer_cycle\n";
    for (const auto& packet : manifest.packets)
        out << packet.packet_id << ','
            << packet.source << ','
            << packet.destination << ','
            << packet.length << ','
            << packet.start_cycle << ','
            << (packet.start_cycle + 1) << '\n';
    return static_cast<bool>(out);
}
} // namespace noc

#endif
