
#ifndef OUTPUT_RESERVATION_H
#define OUTPUT_RESERVATION_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace noc {

constexpr std::size_t NUM_RESERVATION_OUTPUTS = 5;

class OutputReservationTable {

public:

    struct Reservation {
        bool valid = false;
        std::size_t input_index = 0;
        uint16_t packet_id = 0;
    };

private:

    std::array<Reservation, NUM_RESERVATION_OUTPUTS> entries{};

    bool valid_output(std::size_t output) const {
        return output < NUM_RESERVATION_OUTPUTS;
    }

    bool valid_input(std::size_t input) const {
        return input < NUM_RESERVATION_OUTPUTS;
    }

public:

    OutputReservationTable() = default;

    // Reset all output reservations.
    void reset() {
        for (auto& entry : entries) {
            entry = Reservation{};
        }
    }

    // Check whether an output is currently free.
    bool is_free(std::size_t output) const {

        if (!valid_output(output)) {
            return false;
        }

        return !entries[output].valid;
    }

    // Check whether an output is reserved.
    bool is_reserved(std::size_t output) const {

        if (!valid_output(output)) {
            return false;
        }

        return entries[output].valid;
    }

    // Check whether a specific input and packet own
    // the requested output.
    bool is_owner(std::size_t output,
                  std::size_t input,
                  uint16_t packet_id) const {

        if (!valid_output(output) || !valid_input(input)) {
            return false;
        }

        const Reservation& entry = entries[output];

        return entry.valid &&
               entry.input_index == input &&
               entry.packet_id == packet_id;
    }

    // Check whether a HEAD flit is allowed to start.
    // A new packet can start only when the output is free.
    bool can_start_head(std::size_t output) const {
        return is_free(output);
    }

    // Check whether a BODY or TAIL flit can continue.
    bool can_continue_packet(std::size_t output,
                             std::size_t input,
                             uint16_t packet_id) const {

        return is_owner(output, input, packet_id);
    }

    // Acquire an output reservation after a HEAD
    // transfer has successfully completed.
    bool acquire(std::size_t output,
                 std::size_t input,
                 uint16_t packet_id) {

        if (!valid_output(output) || !valid_input(input)) {
            return false;
        }

        if (entries[output].valid) {
            return false;
        }

        entries[output].valid = true;
        entries[output].input_index = input;
        entries[output].packet_id = packet_id;

        return true;
    }

    // Release an output reservation after the matching
    // TAIL transfer has successfully completed.
    bool release(std::size_t output,
                 std::size_t input,
                 uint16_t packet_id) {

        if (!is_owner(output, input, packet_id)) {
            return false;
        }

        entries[output] = Reservation{};

        return true;
    }

    // Read reservation information for debugging
    // and verification.
    Reservation get_reservation(std::size_t output) const {

        if (!valid_output(output)) {
            return Reservation{};
        }

        return entries[output];
    }

};

} // namespace noc

#endif // OUTPUT_RESERVATION_H
