#ifndef NOC_QOS_ARBITER_H
#define NOC_QOS_ARBITER_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "flit.h"

namespace noc::novelty {

/**
 * Starvation-free QoS-aware aging arbiter for 5-port NoC outputs.
 *
 * Activates the dormant 2-bit QoS field from flit.h (LOW..CRITICAL) while
 * preventing indefinite starvation of lower-priority flows via bounded aging.
 * Equal effective-priority ties are broken with a round-robin pointer.
 */
class QoSAgingArbiter {
public:
    static constexpr std::size_t NUM_PORTS = 5;
    static constexpr std::size_t DEFAULT_AGING_THRESHOLD = 16;

    using RequestVector = std::array<bool, NUM_PORTS>;
    using QoSVector = std::array<noc::QoS, NUM_PORTS>;
    using AgeVector = std::array<std::size_t, NUM_PORTS>;

    struct Grant {
        bool valid = false;
        std::size_t input_index = 0;
        std::size_t effective_priority = 0;
        bool aged_promotion = false;
    };

private:
    std::size_t aging_threshold;
    std::size_t priority_pointer = 0;
    AgeVector wait_cycles{};

public:
    explicit QoSAgingArbiter(std::size_t age_step = DEFAULT_AGING_THRESHOLD)
        : aging_threshold(age_step == 0 ? DEFAULT_AGING_THRESHOLD : age_step) {}

    void reset() {
        priority_pointer = 0;
        wait_cycles.fill(0);
    }

    std::size_t get_priority_pointer() const {
        return priority_pointer;
    }

    std::size_t get_wait_cycles(std::size_t input_index) const {
        return input_index < NUM_PORTS ? wait_cycles[input_index] : 0;
    }

    std::size_t compute_effective_priority(
        noc::QoS qos,
        std::size_t external_wait_cycles) const {
        const std::size_t base = static_cast<std::size_t>(qos);
        const std::size_t boost = external_wait_cycles / aging_threshold;
        return base + boost;
    }

    /**
     * Select one requesting input without mutating state.
     * Higher effective priority wins; ties break in round-robin order
     * starting from priority_pointer.
     */
    Grant select(
        const RequestVector& requests,
        const QoSVector& qos_levels,
        const AgeVector& external_wait_cycles) const {
        Grant best{};
        for (std::size_t offset = 0; offset < NUM_PORTS; ++offset) {
            const std::size_t candidate = (priority_pointer + offset) % NUM_PORTS;
            if (!requests[candidate]) {
                continue;
            }
            const std::size_t eff_prio =
                compute_effective_priority(qos_levels[candidate], external_wait_cycles[candidate]);
            const bool promoted = eff_prio > static_cast<std::size_t>(qos_levels[candidate]);

            if (!best.valid || eff_prio > best.effective_priority) {
                best.valid = true;
                best.input_index = candidate;
                best.effective_priority = eff_prio;
                best.aged_promotion = promoted;
            }
        }
        return best;
    }

    // Convenience overload using internal wait_cycles for standalone tests.
    Grant select(const RequestVector& requests, const QoSVector& qos_levels) const {
        return select(requests, qos_levels, wait_cycles);
    }

    /**
     * Advance aging counters for ungranted requesters and update round-robin
     * pointer after a successful transfer.
     */
    bool commit(const RequestVector& requests, std::size_t granted_input) {
        if (granted_input >= NUM_PORTS) {
            return false;
        }
        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (i == granted_input || !requests[i]) {
                wait_cycles[i] = 0;
            } else {
                ++wait_cycles[i];
            }
        }
        priority_pointer = (granted_input + 1) % NUM_PORTS;
        return true;
    }

    /**
     * Advance aging counters when no transfer occurred for pending requests
     * (e.g., output blocked on zero downstream credits).
     */
    void tick_waiting(const RequestVector& requests) {
        for (std::size_t i = 0; i < NUM_PORTS; ++i) {
            if (requests[i]) {
                ++wait_cycles[i];
            } else {
                wait_cycles[i] = 0;
            }
        }
    }
};

} // namespace noc::novelty

#endif // NOC_QOS_ARBITER_H
