
#ifndef FLIT_H
#define FLIT_H

#include <cstdint>
#include <stdexcept>
#include <string>
#include <ostream>

namespace noc {

// --------------------------------------------------
// Flit type definitions
// --------------------------------------------------

enum class FlitType : uint8_t {
    HEAD    = 0b00,
    BODY    = 0b01,
    TAIL    = 0b10,
    INVALID = 0b11
};

enum class QoS : uint8_t {
    LOW      = 0b00,
    NORMAL   = 0b01,
    HIGH     = 0b10,
    CRITICAL = 0b11
};

// --------------------------------------------------
// 72-bit flit representation
// --------------------------------------------------

struct Flit {
    uint64_t lower = 0;
    uint8_t upper = 0;
};

// Allows SystemC sc_fifo to print Flit objects.
inline std::ostream& operator<<(std::ostream& os, const Flit& flit)
{
    os << "Flit{upper="
       << static_cast<unsigned>(flit.upper)
       << ", lower="
       << flit.lower
       << "}";

    return os;
}

// --------------------------------------------------
// Bit-level access functions
// --------------------------------------------------

inline void set_bit(Flit& flit, unsigned position, bool value)
{
    if (position >= 72)
        throw std::out_of_range("Flit bit position out of range");

    if (position < 64) {
        uint64_t mask = uint64_t{1} << position;

        if (value)
            flit.lower |= mask;
        else
            flit.lower &= ~mask;
    }
    else {
        unsigned upper_position = position - 64;
        uint8_t mask = static_cast<uint8_t>(1u << upper_position);

        if (value)
            flit.upper |= mask;
        else
            flit.upper &= static_cast<uint8_t>(~mask);
    }
}

inline bool get_bit(const Flit& flit, unsigned position)
{
    if (position >= 72)
        throw std::out_of_range("Flit bit position out of range");

    if (position < 64)
        return ((flit.lower >> position) & 1ULL) != 0;

    return ((flit.upper >> (position - 64)) & 1U) != 0;
}

// --------------------------------------------------
// Field insertion and extraction
// --------------------------------------------------

inline void set_field(
    Flit& flit,
    unsigned lsb,
    unsigned width,
    uint64_t value)
{
    if (width == 0 || width > 64 || lsb + width > 72)
        throw std::out_of_range("Invalid flit field");

    if (width < 64 && (value >> width) != 0)
        throw std::invalid_argument("Field value exceeds field width");

    for (unsigned i = 0; i < width; ++i)
        set_bit(flit, lsb + i, ((value >> i) & 1ULL) != 0);
}

inline uint64_t get_field(
    const Flit& flit,
    unsigned lsb,
    unsigned width)
{
    if (width == 0 || width > 64 || lsb + width > 72)
        throw std::out_of_range("Invalid flit field");

    uint64_t value = 0;

    for (unsigned i = 0; i < width; ++i) {
        if (get_bit(flit, lsb + i))
            value |= (uint64_t{1} << i);
    }

    return value;
}

// --------------------------------------------------
// Flit field extraction
// --------------------------------------------------

inline FlitType get_flit_type(const Flit& flit)
{
    return static_cast<FlitType>(get_field(flit, 70, 2));
}

inline uint16_t get_packet_id(const Flit& flit)
{
    return static_cast<uint16_t>(get_field(flit, 54, 16));
}

inline uint8_t get_source(const Flit& flit)
{
    return static_cast<uint8_t>(get_field(flit, 50, 4));
}

inline uint8_t get_destination(const Flit& flit)
{
    return static_cast<uint8_t>(get_field(flit, 46, 4));
}

inline uint8_t get_sequence(const Flit& flit)
{
    return static_cast<uint8_t>(get_field(flit, 38, 8));
}

inline QoS get_qos(const Flit& flit)
{
    return static_cast<QoS>(get_field(flit, 36, 2));
}

inline uint32_t get_payload(const Flit& flit)
{
    return static_cast<uint32_t>(get_field(flit, 4, 32));
}

inline uint8_t get_reserved(const Flit& flit)
{
    return static_cast<uint8_t>(get_field(flit, 0, 4));
}

// --------------------------------------------------
// Flit creation
// --------------------------------------------------

inline Flit make_flit(
    FlitType type,
    uint16_t packet_id,
    uint8_t source,
    uint8_t destination,
    uint8_t sequence,
    QoS qos,
    uint32_t payload)
{
    if (static_cast<uint8_t>(type) > 2)
        throw std::invalid_argument("Invalid flit type");

    if (source >= 9 || destination >= 9)
        throw std::invalid_argument("Invalid router ID");

    if (type == FlitType::HEAD && sequence != 0)
        throw std::invalid_argument("HEAD sequence must be zero");

    if ((type == FlitType::BODY || type == FlitType::TAIL)
        && sequence == 0)
        throw std::invalid_argument("BODY/TAIL sequence must be nonzero");

    if (static_cast<uint8_t>(qos) > 3)
        throw std::invalid_argument("Invalid QoS value");

    Flit flit{};

    set_field(flit, 70, 2, static_cast<uint8_t>(type));
    set_field(flit, 54, 16, packet_id);
    set_field(flit, 50, 4, source);
    set_field(flit, 46, 4, destination);
    set_field(flit, 38, 8, sequence);
    set_field(flit, 36, 2, static_cast<uint8_t>(qos));
    set_field(flit, 4, 32, payload);

    return flit;
}

// --------------------------------------------------
// Flit validation
// --------------------------------------------------

inline bool is_valid_flit(const Flit& flit)
{
    uint8_t type = static_cast<uint8_t>(get_flit_type(flit));

    if (type > 2)
        return false;

    if (get_source(flit) >= 9 || get_destination(flit) >= 9)
        return false;

    uint8_t sequence = get_sequence(flit);

    if (type == 0 && sequence != 0)
        return false;

    if ((type == 1 || type == 2) && sequence == 0)
        return false;

    if (get_reserved(flit) != 0)
        return false;

    return true;
}

// --------------------------------------------------
// Flit type to string
// --------------------------------------------------

inline std::string flit_type_to_string(FlitType type)
{
    switch (type) {
        case FlitType::HEAD: return "HEAD";
        case FlitType::BODY: return "BODY";
        case FlitType::TAIL: return "TAIL";
        default:             return "INVALID";
    }
}

} // namespace noc

#endif // FLIT_H
