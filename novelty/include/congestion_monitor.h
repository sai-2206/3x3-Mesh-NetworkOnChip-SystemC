#ifndef NOC_CONGESTION_MONITOR_H
#define NOC_CONGESTION_MONITOR_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace noc::novelty {

/**
 * Lightweight 4-bit Regional Congestion Index (RCI) monitor (0..15).
 *
 * Models a hardware-feasible 4-bit sideband telemetry signal propagated between
 * adjacent routers so adaptive HEAD selection can observe 2-hop backpressure
 * before routing into a congested neighbor whose 1-hop FIFO is not yet full.
 */
class CongestionMonitor {
public:
    static constexpr std::size_t NUM_PORTS = 5;
    static constexpr uint8_t MAX_RCI = 15;

    struct Snapshot {
        uint8_t local_pressure = 0;
        uint8_t regional_rci = 0;
        std::size_t total_fifo_occupancy = 0;
        std::size_t stalled_outputs = 0;
    };

private:
    std::array<uint8_t, NUM_PORTS> neighbor_rci{};
    Snapshot latest{};

public:
    void reset() {
        neighbor_rci.fill(0);
        latest = Snapshot{};
    }

    void update_neighbor_rci(std::size_t port_index, uint8_t rci) {
        if (port_index < NUM_PORTS) {
            neighbor_rci[port_index] = std::min(rci, MAX_RCI);
        }
    }

    uint8_t get_neighbor_rci(std::size_t port_index) const {
        return port_index < NUM_PORTS ? neighbor_rci[port_index] : MAX_RCI;
    }

    uint8_t get_regional_rci() const {
        return latest.regional_rci;
    }

    const Snapshot& get_snapshot() const {
        return latest;
    }

    /**
     * Recompute local pressure + damped 2-hop neighbor average into a 4-bit RCI.
     */
    uint8_t recompute(
        std::size_t total_fifo_occupancy,
        std::size_t stalled_outputs,
        std::size_t active_directional_neighbors) {
        const std::size_t raw_local = total_fifo_occupancy + 2U * stalled_outputs;
        const uint8_t local = static_cast<uint8_t>(std::min<std::size_t>(raw_local, MAX_RCI));

        std::size_t neighbor_sum = 0;
        for (std::size_t p = 1; p < NUM_PORTS; ++p) {
            neighbor_sum += neighbor_rci[p];
        }
        const std::size_t denom = active_directional_neighbors > 0 ? active_directional_neighbors : 1;
        const std::size_t mean_neighbor = neighbor_sum / denom;
        const std::size_t combined = local + (mean_neighbor / 2U);

        latest.local_pressure = local;
        latest.regional_rci = static_cast<uint8_t>(std::min<std::size_t>(combined, MAX_RCI));
        latest.total_fifo_occupancy = total_fifo_occupancy;
        latest.stalled_outputs = stalled_outputs;
        return latest.regional_rci;
    }
};

} // namespace noc::novelty

#endif // NOC_CONGESTION_MONITOR_H
