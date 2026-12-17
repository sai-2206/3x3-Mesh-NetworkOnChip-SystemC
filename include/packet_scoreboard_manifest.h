
#ifndef PACKET_SCOREBOARD_H
#define PACKET_SCOREBOARD_H

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <sstream>
#include <stdexcept>

#include "flit.h"

namespace noc
{

class PacketScoreboard
{
public:

    struct PacketRecord
    {
        unsigned source = 0;
        unsigned destination = 0;
        std::map<unsigned, Flit> flits;
        bool metadata_initialized = false;
    };

    struct ExpectedPacket
    {
        unsigned source = 0;
        unsigned destination = 0;
        unsigned length = 0;
    };

    struct Report
    {
        std::uint64_t received_flits = 0;
        std::uint64_t unique_packets = 0;
        std::uint64_t complete_packets = 0;
        std::uint64_t incomplete_packets = 0;
        std::uint64_t duplicate_flits = 0;
        std::uint64_t invalid_flits = 0;
        std::uint64_t wrong_destination_flits = 0;
        std::uint64_t metadata_errors = 0;
        std::uint64_t packet_format_errors = 0;
        std::uint64_t missing_packets = 0;
        std::uint64_t manifest_errors = 0;

        bool passed = false;
    };

private:

    std::map<unsigned, PacketRecord> packets;
    std::map<unsigned, ExpectedPacket> expected_manifest;

    std::uint64_t received_flits = 0;
    std::uint64_t duplicate_flits = 0;
    std::uint64_t invalid_flits = 0;
    std::uint64_t wrong_destination_flits = 0;
    std::uint64_t metadata_errors = 0;

    bool finalized = false;

public:

    PacketScoreboard() = default;

    void reset()
    {
        packets.clear();
        expected_manifest.clear();

        received_flits = 0;
        duplicate_flits = 0;
        invalid_flits = 0;
        wrong_destination_flits = 0;
        metadata_errors = 0;

        finalized = false;
    }

    // Register the independently generated expected packet manifest.
    void expect_packet(
        unsigned packet_id,
        unsigned source,
        unsigned destination,
        unsigned length)
    {
        if (finalized)
            throw std::logic_error("Cannot modify a finalized scoreboard");
        if (packet_id > 65535 || source >= 9 || destination >= 9 ||
            length < 2 || length > 256)
            throw std::invalid_argument("Invalid expected packet metadata");

        const auto inserted = expected_manifest.emplace(
            packet_id, ExpectedPacket{source, destination, length});
        if (!inserted.second)
            throw std::invalid_argument("Duplicate packet ID in expected manifest");
    }

    // Record one flit received at a destination PE.
    bool observe(unsigned receiving_pe, const Flit& flit)
    {
        if (finalized)
        {
            return false;
        }

        ++received_flits;

        if (receiving_pe >= 9 || !is_valid_flit(flit))
        {
            ++invalid_flits;
            return false;
        }

        const unsigned packet_id = get_packet_id(flit);
        const unsigned source = get_source(flit);
        const unsigned destination = get_destination(flit);
        const unsigned sequence = get_sequence(flit);

        if (destination != receiving_pe)
        {
            ++wrong_destination_flits;
        }

        PacketRecord& packet = packets[packet_id];

        if (!packet.metadata_initialized)
        {
            packet.source = source;
            packet.destination = destination;
            packet.metadata_initialized = true;
        }
        else if (packet.source != source ||
                 packet.destination != destination)
        {
            ++metadata_errors;
            return false;
        }

        // Sequence number must be unique within a packet.
        if (packet.flits.find(sequence) != packet.flits.end())
        {
            ++duplicate_flits;
            return false;
        }

        packet.flits.emplace(sequence, flit);

        return true;
    }

    // Check all received packets against the expected packet length
    // and expected total packet count.
    Report finalize(
        std::uint64_t expected_packets,
        unsigned expected_packet_length)
    {
        finalized = true;

        Report report{};

        report.received_flits = received_flits;
        report.unique_packets = packets.size();
        report.duplicate_flits = duplicate_flits;
        report.invalid_flits = invalid_flits;
        report.wrong_destination_flits = wrong_destination_flits;
        report.metadata_errors = metadata_errors;

        if (expected_packet_length < 2 ||
            expected_packet_length > 256)
        {
            report.packet_format_errors = 1;
            return report;
        }

        for (const auto& entry : packets)
        {
            const PacketRecord& packet = entry.second;

            if (packet.flits.size() != expected_packet_length)
            {
                ++report.incomplete_packets;
                continue;
            }

            bool valid_packet = true;

            for (unsigned sequence = 0;
                 sequence < expected_packet_length;
                 ++sequence)
            {
                auto it = packet.flits.find(sequence);

                if (it == packet.flits.end())
                {
                    valid_packet = false;
                    break;
                }

                const FlitType expected_type =
                    (sequence == 0)
                        ? FlitType::HEAD
                        : (sequence == expected_packet_length - 1)
                            ? FlitType::TAIL
                            : FlitType::BODY;

                if (get_flit_type(it->second) != expected_type)
                {
                    valid_packet = false;
                    break;
                }
            }

            if (valid_packet)
            {
                ++report.complete_packets;
            }
            else
            {
                ++report.packet_format_errors;
            }
        }

        if (!expected_manifest.empty())
        {
            for (const auto& entry : packets)
            {
                const auto expected = expected_manifest.find(entry.first);
                if (expected == expected_manifest.end())
                {
                    ++report.manifest_errors;
                    continue;
                }

                const PacketRecord& actual = entry.second;
                if (!actual.metadata_initialized ||
                    actual.source != expected->second.source ||
                    actual.destination != expected->second.destination ||
                    actual.flits.size() != expected->second.length)
                {
                    ++report.manifest_errors;
                }
            }

            if (expected_manifest.size() != expected_packets)
                ++report.manifest_errors;
        }

        if (report.unique_packets < expected_packets)
        {
            report.missing_packets =
                expected_packets - report.unique_packets;
        }
        else if (report.unique_packets > expected_packets)
        {
            report.metadata_errors +=
                report.unique_packets - expected_packets;
        }

        report.passed =
            report.complete_packets == expected_packets &&
            report.incomplete_packets == 0 &&
            report.duplicate_flits == 0 &&
            report.invalid_flits == 0 &&
            report.wrong_destination_flits == 0 &&
            report.metadata_errors == 0 &&
            report.packet_format_errors == 0 &&
            report.missing_packets == 0 &&
            report.manifest_errors == 0;

        return report;
    }

    std::uint64_t get_observed_packet_count() const
    {
        return packets.size();
    }

    std::uint64_t get_received_flit_count() const
    {
        return received_flits;
    }

    bool is_finalized() const
    {
        return finalized;
    }
};

} // namespace noc

#endif // PACKET_SCOREBOARD_H
