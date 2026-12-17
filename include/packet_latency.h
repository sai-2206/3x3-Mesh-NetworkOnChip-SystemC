
#ifndef PACKET_LATENCY_H
#define PACKET_LATENCY_H

#include <systemc>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>
#include <algorithm>
#include <limits>
#include <cmath>

#include "flit.h"

namespace noc
{

struct PacketLatencyRecord
{
    std::uint16_t packet_id = 0;
    std::uint8_t source = 0;
    std::uint8_t destination = 0;

    sc_core::sc_time injection_time = sc_core::SC_ZERO_TIME;
    sc_core::sc_time reception_time = sc_core::SC_ZERO_TIME;
    sc_core::sc_time latency = sc_core::SC_ZERO_TIME;
};

struct PacketLatencyReport
{
    std::uint64_t completed_samples = 0;
    std::uint64_t unmatched_tail_events = 0;
    std::uint64_t duplicate_head_events = 0;
    std::uint64_t pending_packets = 0;

    double average_cycles = 0.0;
    double minimum_cycles = 0.0;
    double maximum_cycles = 0.0;
    double median_cycles = 0.0;
    double p95_cycles = 0.0;
    double p99_cycles = 0.0;
    double standard_deviation_cycles = 0.0;

    double average_ns = 0.0;
    double minimum_ns = 0.0;
    double maximum_ns = 0.0;
    double median_ns = 0.0;
    double p95_ns = 0.0;
    double p99_ns = 0.0;
    double standard_deviation_ns = 0.0;

    bool passed = false;
};

class PacketLatencyMonitor
{
private:
    using PacketKey = std::pair<unsigned, unsigned>;

    std::map<PacketKey, sc_core::sc_time> injection_times;
    std::vector<PacketLatencyRecord> completed_records;

    std::uint64_t unmatched_tail_events = 0;
    std::uint64_t duplicate_head_events = 0;

    static double calculate_percentile(
        const std::vector<double>& sorted_values,
        double percentile)
    {
        if (sorted_values.empty())
            return 0.0;

        // Nearest-rank percentile method.
        const std::size_t rank =
            static_cast<std::size_t>(
                std::ceil(percentile * sorted_values.size()));

        const std::size_t index =
            std::max<std::size_t>(
                1,
                std::min(rank, sorted_values.size())) - 1;

        return sorted_values[index];
    }

    static double calculate_median(
        const std::vector<double>& sorted_values)
    {
        if (sorted_values.empty())
            return 0.0;

        const std::size_t count = sorted_values.size();
        const std::size_t middle = count / 2;

        if (count % 2 == 1)
            return sorted_values[middle];

        return (sorted_values[middle - 1] +
                sorted_values[middle]) / 2.0;
    }

    static double calculate_population_stddev(
        const std::vector<double>& values,
        double mean)
    {
        if (values.empty())
            return 0.0;

        double squared_difference_sum = 0.0;

        for (double value : values)
        {
            const double difference = value - mean;
            squared_difference_sum += difference * difference;
        }

        const double variance =
            squared_difference_sum / values.size();

        return std::sqrt(variance);
    }

public:

    void clear()
    {
        injection_times.clear();
        completed_records.clear();

        unmatched_tail_events = 0;
        duplicate_head_events = 0;
    }

    void record_head_injection(const Flit& flit)
    {
        const unsigned source = get_source(flit);
        const unsigned packet_id = get_packet_id(flit);

        const PacketKey key{source, packet_id};

        const auto inserted =
            injection_times.emplace(
                key,
                sc_core::sc_time_stamp());

        if (!inserted.second)
        {
            ++duplicate_head_events;
        }
    }

    void record_tail_reception(
        const Flit& flit,
        unsigned receiving_pe)
    {
        const unsigned source = get_source(flit);
        const unsigned destination = get_destination(flit);
        const unsigned packet_id = get_packet_id(flit);

        const PacketKey key{source, packet_id};

        const auto it = injection_times.find(key);

        if (it == injection_times.end())
        {
            ++unmatched_tail_events;
            return;
        }

        PacketLatencyRecord record;

        record.packet_id =
            static_cast<std::uint16_t>(packet_id);

        record.source =
            static_cast<std::uint8_t>(source);

        record.destination =
            static_cast<std::uint8_t>(destination);

        record.injection_time = it->second;
        record.reception_time = sc_core::sc_time_stamp();

        record.latency =
            record.reception_time - record.injection_time;

        if (destination != receiving_pe ||
            record.latency < sc_core::SC_ZERO_TIME)
        {
            ++unmatched_tail_events;
            injection_times.erase(it);
            return;
        }

        completed_records.push_back(record);
        injection_times.erase(it);
    }

    PacketLatencyReport get_report(double clock_period_ns) const
    {
        PacketLatencyReport report;

        report.completed_samples = completed_records.size();

        report.unmatched_tail_events = unmatched_tail_events;
        report.duplicate_head_events = duplicate_head_events;
        report.pending_packets = injection_times.size();

        if (completed_records.empty() || clock_period_ns <= 0.0)
        {
            report.passed =
                completed_records.empty() &&
                unmatched_tail_events == 0 &&
                duplicate_head_events == 0 &&
                injection_times.empty();

            return report;
        }

        std::vector<double> latency_values_ns;
        latency_values_ns.reserve(completed_records.size());

        double total_ns = 0.0;

        double minimum_ns =
            std::numeric_limits<double>::max();

        double maximum_ns = 0.0;

        for (const auto& record : completed_records)
        {
            const double latency_ns =
                record.latency.to_seconds() * 1.0e9;

            latency_values_ns.push_back(latency_ns);

            total_ns += latency_ns;

            if (latency_ns < minimum_ns)
                minimum_ns = latency_ns;

            if (latency_ns > maximum_ns)
                maximum_ns = latency_ns;
        }

        report.average_ns =
            total_ns / latency_values_ns.size();

        report.minimum_ns = minimum_ns;
        report.maximum_ns = maximum_ns;

        std::sort(
            latency_values_ns.begin(),
            latency_values_ns.end());

        report.median_ns =
            calculate_median(latency_values_ns);

        report.p95_ns =
            calculate_percentile(latency_values_ns, 0.95);

        report.p99_ns =
            calculate_percentile(latency_values_ns, 0.99);

        report.standard_deviation_ns =
            calculate_population_stddev(
                latency_values_ns,
                report.average_ns);

        // Convert nanoseconds into clock cycles.
        report.average_cycles =
            report.average_ns / clock_period_ns;

        report.minimum_cycles =
            report.minimum_ns / clock_period_ns;

        report.maximum_cycles =
            report.maximum_ns / clock_period_ns;

        report.median_cycles =
            report.median_ns / clock_period_ns;

        report.p95_cycles =
            report.p95_ns / clock_period_ns;

        report.p99_cycles =
            report.p99_ns / clock_period_ns;

        report.standard_deviation_cycles =
            report.standard_deviation_ns / clock_period_ns;

        report.passed =
            unmatched_tail_events == 0 &&
            duplicate_head_events == 0 &&
            injection_times.empty();

        return report;
    }

    const std::vector<PacketLatencyRecord>& get_records() const
    {
        return completed_records;
    }
};

} // namespace noc

#endif // PACKET_LATENCY_H
