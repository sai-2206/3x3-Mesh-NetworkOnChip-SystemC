
#ifndef PROCESSING_ELEMENT_H
#define PROCESSING_ELEMENT_H

#include <systemc>
#include <cstddef>

#include "flit.h"
#include "packet_latency.h"

namespace noc
{

class ProcessingElement : public sc_core::sc_module
{
public:
    static constexpr unsigned FIFO_DEPTH = 4;

    // Clock and reset
    sc_core::sc_in<bool> clk{"clk"};
    sc_core::sc_in<bool> reset{"reset"};

    // Traffic generator interface
    sc_core::sc_fifo_in<Flit> traffic_in{"traffic_in"};
    sc_core::sc_fifo_out<Flit> received_out{"received_out"};

    // Router LOCAL port interface
    sc_core::sc_fifo_out<Flit> router_tx{"router_tx"};
    sc_core::sc_fifo_in<Flit> router_rx{"router_rx"};

    // Credit interfaces
    sc_core::sc_fifo_in<unsigned> router_tx_credit{
        "router_tx_credit"};

    sc_core::sc_fifo_out<unsigned> router_rx_credit{
        "router_rx_credit"};

private:
    // Packet latency instrumentation shared by the complete NoC.
    unsigned pe_id;
    PacketLatencyMonitor* latency_monitor;

    // Available credits for injecting flits into the router
    unsigned available_tx_credits = FIFO_DEPTH;

    // Pending transmission
    Flit pending_tx_flit{};
    bool pending_tx_valid = false;

    // Pending reception
    Flit pending_rx_flit{};
    bool pending_rx_valid = false;

    // Credits waiting to be returned to the router
    unsigned pending_rx_credit_returns = 0;

    // Diagnostic counters
    unsigned transmitted_flits = 0;
    unsigned received_flits = 0;
    unsigned protocol_errors = 0;

    // Reset internal state
    void reset_state()
    {
        if (latency_monitor != nullptr)
        {
            latency_monitor->clear();
        }

        available_tx_credits = FIFO_DEPTH;

        pending_tx_flit = Flit{};
        pending_tx_valid = false;

        pending_rx_flit = Flit{};
        pending_rx_valid = false;

        pending_rx_credit_returns = 0;

        transmitted_flits = 0;
        received_flits = 0;
        protocol_errors = 0;
    }

    // Receive credits returned by the router
    void process_tx_credit_returns()
    {
        unsigned returned_credits = 0;

        while (router_tx_credit.nb_read(returned_credits))
        {
            if (returned_credits == 0)
            {
                continue;
            }

            if (available_tx_credits + returned_credits > FIFO_DEPTH)
            {
                ++protocol_errors;
                available_tx_credits = FIFO_DEPTH;
            }
            else
            {
                available_tx_credits += returned_credits;
            }
        }
    }

    // Send pending receive credits to the router
    void return_rx_credits()
    {
        if (pending_rx_credit_returns == 0)
        {
            return;
        }

        if (router_rx_credit.nb_write(pending_rx_credit_returns))
        {
            pending_rx_credit_returns = 0;
        }
    }

    // Inject one flit into the router
    void transmit_flit()
    {
        // Obtain a new flit if none is pending
        if (!pending_tx_valid)
        {
            if (traffic_in.nb_read(pending_tx_flit))
            {
                pending_tx_valid = true;
            }
        }

        // Transmit only when a credit is available
        if (pending_tx_valid && available_tx_credits > 0)
        {
            if (router_tx.nb_write(pending_tx_flit))
            {
                if (latency_monitor != nullptr &&
                    get_flit_type(pending_tx_flit) == FlitType::HEAD)
                {
                    latency_monitor->record_head_injection(pending_tx_flit);
                }

                pending_tx_valid = false;
                --available_tx_credits;
                ++transmitted_flits;
            }
        }
    }

    // Receive one flit from the router
    void receive_flit()
    {
        // Obtain a flit if no previous flit is pending
        if (!pending_rx_valid)
        {
            if (router_rx.nb_read(pending_rx_flit))
            {
                pending_rx_valid = true;
            }
        }

        // Deliver the flit to the consumer
        if (pending_rx_valid)
        {
            if (received_out.nb_write(pending_rx_flit))
            {
                if (latency_monitor != nullptr &&
                    get_flit_type(pending_rx_flit) == FlitType::TAIL)
                {
                    latency_monitor->record_tail_reception(
                        pending_rx_flit, pe_id);
                }

                pending_rx_valid = false;
                ++received_flits;

                // Return a credit only after successful delivery
                ++pending_rx_credit_returns;
            }
        }
    }

    // Clocked operation
    void clock_edge()
    {
        if (reset.read())
        {
            reset_state();
            return;
        }

        // Process credits before attempting transmission
        process_tx_credit_returns();

        // Return credits for successfully delivered receive flits
        return_rx_credits();

        // Handle transmission and reception
        transmit_flit();
        receive_flit();
    }

public:
    // Constructor
    explicit ProcessingElement(
        sc_core::sc_module_name name,
        unsigned processing_element_id,
        PacketLatencyMonitor* monitor)
        : sc_core::sc_module(name),
          pe_id(processing_element_id),
          latency_monitor(monitor)
    {
        SC_METHOD(clock_edge);
        sensitive << clk.pos();
        dont_initialize();
    }

    // Diagnostic getters
    unsigned get_available_tx_credits() const
    {
        return available_tx_credits;
    }

    unsigned get_transmitted_flits() const
    {
        return transmitted_flits;
    }

    unsigned get_received_flits() const
    {
        return received_flits;
    }

    unsigned get_protocol_error_count() const
    {
        return protocol_errors;
    }

    bool has_pending_tx() const
    {
        return pending_tx_valid;
    }

    bool has_pending_rx() const
    {
        return pending_rx_valid;
    }
};

} // namespace noc

#endif // PROCESSING_ELEMENT_H
