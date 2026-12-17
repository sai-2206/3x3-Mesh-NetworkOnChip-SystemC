
#ifndef INPUT_FIFO_H
#define INPUT_FIFO_H

#include <array>
#include <cstddef>
#include <stdexcept>
#include "flit.h"

namespace noc {

class InputFIFO {
public:

    static constexpr std::size_t DEPTH = 4;

    // Result of operations requested during one cycle.
    struct CycleResult {
        bool push_accepted = false;
        bool pop_accepted = false;
        Flit popped_flit{};
    };

private:

    // Four storage locations, each holding one 72-bit flit.
    std::array<Flit, DEPTH> buffer{};

    // Circular buffer pointers.
    std::size_t write_ptr = 0;
    std::size_t read_ptr = 0;

    // Number of currently stored flits.
    std::size_t count = 0;

    // Move a pointer to the next circular-buffer position.
    static std::size_t next_pointer(std::size_t pointer)
    {
        return (pointer + 1) % DEPTH;
    }

public:

    // --------------------------------------------------
    // Status functions
    // --------------------------------------------------

    bool empty() const
    {
        return count == 0;
    }

    bool full() const
    {
        return count == DEPTH;
    }

    std::size_t size() const
    {
        return count;
    }

    constexpr std::size_t capacity() const
    {
        return DEPTH;
    }

    bool can_push() const
    {
        return !full();
    }

    bool can_pop() const
    {
        return !empty();
    }

    // --------------------------------------------------
    // Read the oldest flit without removing it.
    // --------------------------------------------------

    const Flit& front() const
    {
        if (empty()) {
            throw std::underflow_error(
                "Cannot read from an empty FIFO"
            );
        }

        return buffer[read_ptr];
    }

    // --------------------------------------------------
    // Perform enqueue/dequeue operations for one cycle.
    //
    // Both requests are evaluated using the state at
    // the beginning of the cycle.
    // --------------------------------------------------

    CycleResult cycle(
        bool push_request,
        const Flit& input_flit,
        bool pop_request)
    {
        CycleResult result{};

        // A pop can succeed only if the FIFO was
        // non-empty at the beginning of this cycle.
        result.pop_accepted = pop_request && !empty();

        // Capture the old head before changing pointers.
        if (result.pop_accepted) {
            result.popped_flit = buffer[read_ptr];
        }

        // A push can succeed if:
        // 1. FIFO is not full, OR
        // 2. A simultaneous pop frees one location.
        result.push_accepted =
            push_request && (!full() || result.pop_accepted);

        // Perform the dequeue.
        if (result.pop_accepted) {
            read_ptr = next_pointer(read_ptr);
        }

        // Perform the enqueue.
        if (result.push_accepted) {
            buffer[write_ptr] = input_flit;
            write_ptr = next_pointer(write_ptr);
        }

        // Update occupancy atomically.
        if (result.push_accepted && !result.pop_accepted) {
            ++count;
        }
        else if (!result.push_accepted && result.pop_accepted) {
            --count;
        }

        // Check internal FIFO invariants.
        if (count > DEPTH ||
            read_ptr >= DEPTH ||
            write_ptr >= DEPTH) {
            throw std::logic_error(
                "InputFIFO internal state error"
            );
        }

        return result;
    }

    // --------------------------------------------------
    // Reset FIFO state.
    // --------------------------------------------------

    void reset()
    {
        buffer.fill(Flit{});

        write_ptr = 0;
        read_ptr = 0;
        count = 0;
    }
};

} // namespace noc

#endif // INPUT_FIFO_H
