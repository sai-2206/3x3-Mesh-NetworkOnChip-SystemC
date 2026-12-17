
#ifndef TRAFFIC_GENERATOR_H
#define TRAFFIC_GENERATOR_H

#include <cstdint>
#include <random>
#include <vector>
#include <stdexcept>

#include "flit.h"

namespace noc
{

enum class TrafficPattern : std::uint8_t
{
    UNIFORM_RANDOM,
    TRANSPOSE,
    HOTSPOT
};

class TrafficGenerator
{
public:
    static constexpr unsigned NUM_ROUTERS = 9;
    static constexpr unsigned MIN_PACKET_LENGTH = 2;
    static constexpr unsigned MAX_PACKET_LENGTH = 256;

private:
    std::mt19937 rng;
    TrafficPattern pattern;
    unsigned hotspot_router;

    // Select a uniformly random destination excluding the source
    unsigned select_uniform_destination(unsigned source)
    {
        std::uniform_int_distribution<unsigned> distribution(0, 7);

        unsigned selected = distribution(rng);

        // Map 0..7 onto all router IDs except source
        if (selected >= source)
        {
            ++selected;
        }

        return selected;
    }

public:
    explicit TrafficGenerator(
        TrafficPattern selected_pattern,
        unsigned seed = 101,
        unsigned hotspot = 4)
        : rng(seed),
          pattern(selected_pattern),
          hotspot_router(hotspot)
    {
        if (hotspot_router >= NUM_ROUTERS)
        {
            throw std::invalid_argument("Invalid hotspot router ID");
        }
    }

    // Select destination according to the configured traffic pattern
    unsigned select_destination(unsigned source)
    {
        if (source >= NUM_ROUTERS)
        {
            throw std::invalid_argument("Invalid source router ID");
        }

        switch (pattern)
        {
            case TrafficPattern::UNIFORM_RANDOM:
                return select_uniform_destination(source);

            case TrafficPattern::TRANSPOSE:
            {
                const unsigned x = source % 3;
                const unsigned y = source / 3;

                // Swap source coordinates: (x,y) -> (y,x)
                return (x * 3) + y;
            }

            case TrafficPattern::HOTSPOT:
                return hotspot_router;

            default:
                throw std::invalid_argument("Invalid traffic pattern");
        }
    }

    // Generate one complete packet
    std::vector<Flit> generate_packet(
        unsigned source,
        unsigned packet_id,
        unsigned packet_length)
    {
        if (source >= NUM_ROUTERS)
        {
            throw std::invalid_argument("Invalid source router ID");
        }

        if (packet_id > 65535)
        {
            throw std::invalid_argument("Packet ID exceeds 16-bit range");
        }

        if (packet_length < MIN_PACKET_LENGTH ||
            packet_length > MAX_PACKET_LENGTH)
        {
            throw std::invalid_argument("Invalid packet length");
        }

        const unsigned destination = select_destination(source);

        std::vector<Flit> packet;
        packet.reserve(packet_length);

        for (unsigned seq = 0; seq < packet_length; ++seq)
        {
            FlitType type;

            if (seq == 0)
            {
                type = FlitType::HEAD;
            }
            else if (seq == packet_length - 1)
            {
                type = FlitType::TAIL;
            }
            else
            {
                type = FlitType::BODY;
            }

            // Deterministic payload for packet checking
            const std::uint32_t payload =
                (static_cast<std::uint32_t>(packet_id) << 8) |
                static_cast<std::uint32_t>(seq);

            packet.push_back(
                make_flit(
                    type,
                    packet_id,
                    source,
                    destination,
                    seq,
                    QoS::NORMAL,
                    payload));
        }

        return packet;
    }

    // Decide whether a packet should be injected in the current opportunity
    bool should_inject(double injection_probability)
    {
        if (injection_probability < 0.0 ||
            injection_probability > 1.0)
        {
            throw std::invalid_argument(
                "Injection probability must be between 0 and 1");
        }

        std::bernoulli_distribution distribution(
            injection_probability);

        return distribution(rng);
    }

    // Change traffic pattern
    void set_pattern(TrafficPattern new_pattern)
    {
        pattern = new_pattern;
    }

    // Change hotspot destination
    void set_hotspot(unsigned new_hotspot)
    {
        if (new_hotspot >= NUM_ROUTERS)
        {
            throw std::invalid_argument("Invalid hotspot router ID");
        }

        hotspot_router = new_hotspot;
    }

    unsigned get_hotspot() const
    {
        return hotspot_router;
    }

    TrafficPattern get_pattern() const
    {
        return pattern;
    }
};

} // namespace noc

#endif // TRAFFIC_GENERATOR_H
