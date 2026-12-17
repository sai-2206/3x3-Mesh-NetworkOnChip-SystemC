
#ifndef CROSSBAR_H
#define CROSSBAR_H

#include <array>
#include <cstddef>

#include "flit.h"

namespace noc {

constexpr std::size_t CROSSBAR_PORTS = 5;

class Crossbar {

public:

    using FlitArray = std::array<Flit, CROSSBAR_PORTS>;
    using ConnectionArray = std::array<int, CROSSBAR_PORTS>;

    struct TransferResult {
        std::array<bool, CROSSBAR_PORTS> transferred{};
        std::size_t transfer_count = 0;
    };

private:

    // output_for_input[i] stores the output connected
    // to input i. -1 means no connection.
    ConnectionArray output_for_input{};

    // Tracks whether an output is already allocated.
    std::array<bool, CROSSBAR_PORTS> output_used{};

    bool valid_port(std::size_t port) const {
        return port < CROSSBAR_PORTS;
    }

public:

    Crossbar() {
        reset();
    }

    // ----------------------------------------------
    // RESET
    // ----------------------------------------------

    void reset() {

        output_for_input.fill(-1);
        output_used.fill(false);
    }

    // ----------------------------------------------
    // CONNECTION MANAGEMENT
    // ----------------------------------------------

    // Establish an input-to-output connection.
    // Returns false if either port is invalid,
    // the input is already connected, or the output
    // is already occupied.
    bool connect(std::size_t input, std::size_t output) {

        if (!valid_port(input) || !valid_port(output)) {
            return false;
        }

        if (output_for_input[input] != -1) {
            return false;
        }

        if (output_used[output]) {
            return false;
        }

        output_for_input[input] = static_cast<int>(output);
        output_used[output] = true;

        return true;
    }

    // Remove one input connection.
    bool disconnect(std::size_t input) {

        if (!valid_port(input)) {
            return false;
        }

        const int output = output_for_input[input];

        if (output == -1) {
            return false;
        }

        output_used[static_cast<std::size_t>(output)] = false;
        output_for_input[input] = -1;

        return true;
    }

    // ----------------------------------------------
    // CONNECTION STATUS
    // ----------------------------------------------

    bool is_input_connected(std::size_t input) const {

        if (!valid_port(input)) {
            return false;
        }

        return output_for_input[input] != -1;
    }

    bool is_output_used(std::size_t output) const {

        if (!valid_port(output)) {
            return false;
        }

        return output_used[output];
    }

    int get_connected_output(std::size_t input) const {

        if (!valid_port(input)) {
            return -1;
        }

        return output_for_input[input];
    }

    std::size_t get_connection_count() const {

        std::size_t count = 0;

        for (int output : output_for_input) {
            if (output != -1) {
                count++;
            }
        }

        return count;
    }

    // ----------------------------------------------
    // FLIT TRANSFER
    // ----------------------------------------------

    // Copy flits from connected inputs to their
    // respective outputs.
    //
    // A transfer is performed for every active
    // input-output connection.
    TransferResult transfer(
        const FlitArray& input_flits,
        FlitArray& output_flits) const {

        TransferResult result{};

        for (std::size_t input = 0;
             input < CROSSBAR_PORTS;
             input++) {

            const int output = output_for_input[input];

            if (output == -1) {
                continue;
            }

            const std::size_t output_index =
                static_cast<std::size_t>(output);

            output_flits[output_index] = input_flits[input];

            result.transferred[input] = true;
            result.transfer_count++;
        }

        return result;
    }

};

} // namespace noc

#endif // CROSSBAR_H
