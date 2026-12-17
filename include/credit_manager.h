
#ifndef CREDIT_MANAGER_H
#define CREDIT_MANAGER_H

#include <cstddef>
#include <stdexcept>

namespace noc {

// Tracks one downstream buffer and its credit-return pipeline.
// Invariant:
// available + occupancy + forward_pending + return_pending = depth.

class CreditManager {
public:
    static constexpr std::size_t DEFAULT_DEPTH = 4;

    struct State {
        std::size_t available_credits = 0;
        std::size_t fifo_occupancy = 0;
        std::size_t forward_pending = 0;
        std::size_t return_pending = 0;
    };

    struct CycleEvents {
        bool send = false;
        bool arrive = false;
        bool dequeue = false;
        bool return_credit = false;
    };

    struct CycleResult {
        bool send_accepted = false;
        bool arrive_accepted = false;
        bool dequeue_accepted = false;
        bool return_accepted = false;
    };

private:
    const std::size_t depth;
    State state{};

    bool invariant_holds() const {
        return state.available_credits +
               state.fifo_occupancy +
               state.forward_pending +
               state.return_pending == depth;
    }

    void verify_invariant() const {
        if (!invariant_holds()) {
            throw std::logic_error(
                "Credit accounting invariant violated");
        }
    }

public:
    explicit CreditManager(
        std::size_t buffer_depth = DEFAULT_DEPTH)
        : depth(buffer_depth) {

        if (depth == 0) {
            throw std::invalid_argument(
                "Credit buffer depth must be greater than zero");
        }

        reset();
    }

    void reset() {
        state.available_credits = depth;
        state.fifo_occupancy = 0;
        state.forward_pending = 0;
        state.return_pending = 0;

        verify_invariant();
    }

    // ----------------------------------------------
    // STATE ACCESS
    // ----------------------------------------------

    std::size_t get_available_credits() const {
        return state.available_credits;
    }

    std::size_t get_fifo_occupancy() const {
        return state.fifo_occupancy;
    }

    std::size_t get_forward_pending() const {
        return state.forward_pending;
    }

    std::size_t get_return_pending() const {
        return state.return_pending;
    }

    std::size_t get_pending_total() const {
        return state.forward_pending +
               state.return_pending;
    }

    std::size_t get_depth() const {
        return depth;
    }

    State get_state() const {
        return state;
    }

    bool invariant_valid() const {
        return invariant_holds();
    }

    // ----------------------------------------------
    // AVAILABILITY CHECKS
    // ----------------------------------------------

    bool can_send() const {
        return state.available_credits > 0;
    }

    bool can_arrive() const {
        return state.forward_pending > 0 &&
               state.fifo_occupancy < depth;
    }

    bool can_dequeue() const {
        return state.fifo_occupancy > 0;
    }

    bool can_return_credit() const {
        return state.return_pending > 0 &&
               state.available_credits < depth;
    }

    // ----------------------------------------------
    // ATOMIC CLOCK-CYCLE UPDATE
    // ----------------------------------------------

    CycleResult cycle(const CycleEvents& events) {

        // Snapshot the complete pre-edge state.
        const State before = state;

        CycleResult result{};

        // Each event is accepted using pre-edge resources.
        result.send_accepted =
            events.send &&
            before.available_credits > 0;

        result.dequeue_accepted =
            events.dequeue &&
            before.fifo_occupancy > 0;

        result.arrive_accepted =
            events.arrive &&
            before.forward_pending > 0 &&
            (before.fifo_occupancy < depth ||
             result.dequeue_accepted);

        result.return_accepted =
            events.return_credit &&
            before.return_pending > 0 &&
            (before.available_credits < depth ||
             result.send_accepted);

        // Calculate the next state without modifying
        // the original state during event evaluation.
        State next = before;

        if (result.send_accepted) {
            --next.available_credits;
            ++next.forward_pending;
        }

        if (result.arrive_accepted) {
            --next.forward_pending;
            ++next.fifo_occupancy;
        }

        if (result.dequeue_accepted) {
            --next.fifo_occupancy;
            ++next.return_pending;
        }

        if (result.return_accepted) {
            --next.return_pending;
            ++next.available_credits;
        }

        state = next;

        verify_invariant();

        return result;
    }

    // ----------------------------------------------
    // SEQUENTIAL COMPATIBILITY METHODS
    // ----------------------------------------------
    // Retained for existing standalone tests.
    // Integrated router timing uses cycle().

    bool send_flit() {
        if (!can_send()) {
            return false;
        }

        --state.available_credits;
        ++state.forward_pending;

        verify_invariant();

        return true;
    }

    bool arrive_flit() {
        if (!can_arrive()) {
            return false;
        }

        --state.forward_pending;
        ++state.fifo_occupancy;

        verify_invariant();

        return true;
    }

    bool dequeue_flit() {
        if (!can_dequeue()) {
            return false;
        }

        --state.fifo_occupancy;
        ++state.return_pending;

        verify_invariant();

        return true;
    }

    bool return_credit() {
        if (!can_return_credit()) {
            return false;
        }

        --state.return_pending;
        ++state.available_credits;

        verify_invariant();

        return true;
    }
};

} // namespace noc

#endif // CREDIT_MANAGER_H
