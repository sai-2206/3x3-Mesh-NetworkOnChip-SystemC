
#ifndef ARBITER_H
#define ARBITER_H

#include <array>
#include <cstddef>
#include <stdexcept>

namespace noc {

constexpr std::size_t NUM_PORTS = 5;

class RoundRobinArbiter {

public:

    using RequestVector = std::array<bool, NUM_PORTS>;

    struct Grant {
        bool valid = false;
        std::size_t input_index = 0;
    };

private:

    // Input that receives the highest priority
    // during the next arbitration.
    std::size_t priority_pointer = 0;

public:

    RoundRobinArbiter() = default;

    // Return the current priority pointer.
    std::size_t get_priority_pointer() const {
        return priority_pointer;
    }

    // Restore initial arbitration priority.
    void reset() {
        priority_pointer = 0;
    }

    // Select one requesting input.
    // This function does NOT change the priority pointer.
    Grant select(const RequestVector& requests) const {

        for (std::size_t offset = 0;
             offset < NUM_PORTS;
             offset++) {

            const std::size_t candidate =
                (priority_pointer + offset) % NUM_PORTS;

            if (requests[candidate]) {
                return {true, candidate};
            }
        }

        // No input is requesting.
        return {false, 0};
    }

    // Advance priority after a successful transfer.
    // The granted input is checked against the current
    // priority pointer to reject invalid grants.
    bool commit(std::size_t granted_input) {

        if (granted_input >= NUM_PORTS) {
            return false;
        }

        priority_pointer =
            (granted_input + 1) % NUM_PORTS;

        return true;
    }

};

} // namespace noc

#endif // ARBITER_H
