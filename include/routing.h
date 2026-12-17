
#ifndef ROUTING_H
#define ROUTING_H

#include <array>
#include <cstdint>
#include <string>

namespace noc {

constexpr int MESH_SIZE = 3;
constexpr int NUM_ROUTERS = MESH_SIZE * MESH_SIZE;

// --------------------------------------------------
// ENUMERATIONS
// --------------------------------------------------

enum class Port : uint8_t {
    LOCAL = 0,
    NORTH = 1,
    EAST  = 2,
    SOUTH = 3,
    WEST  = 4
};

enum class RoutingMode : uint8_t {
    XY = 0,
    WEST_FIRST = 1
};

enum class RouteStatus : uint8_t {
    SUCCESS = 0,
    LOCAL_DESTINATION,
    INVALID_ROUTER_ID,
    INVALID_TURN
};

// --------------------------------------------------
// DATA STRUCTURES
// --------------------------------------------------

struct Coordinates {
    int x;
    int y;
};

struct RoutingResult {
    RouteStatus status = RouteStatus::SUCCESS;

    // Candidate output ports.
    // Array index corresponds to the Port enum.
    std::array<bool, 5> candidates{};

    int candidate_count = 0;

    bool contains(Port port) const {
        return candidates[static_cast<int>(port)];
    }
};

// --------------------------------------------------
// COORDINATE CONVERSION
// --------------------------------------------------

inline bool get_coordinates(int router_id, Coordinates& result) {

    if (router_id < 0 || router_id >= NUM_ROUTERS) {
        return false;
    }

    result.x = router_id % MESH_SIZE;
    result.y = router_id / MESH_SIZE;

    return true;
}

inline int get_router_id(int x, int y) {

    if (x < 0 || x >= MESH_SIZE ||
        y < 0 || y >= MESH_SIZE) {
        return -1;
    }

    return y * MESH_SIZE + x;
}

// --------------------------------------------------
// NEIGHBOUR CALCULATION
// --------------------------------------------------

inline int get_neighbor(int router_id, Port direction) {

    Coordinates c{};

    if (!get_coordinates(router_id, c)) {
        return -1;
    }

    switch (direction) {

        case Port::NORTH:
            return get_router_id(c.x, c.y + 1);

        case Port::EAST:
            return get_router_id(c.x + 1, c.y);

        case Port::SOUTH:
            return get_router_id(c.x, c.y - 1);

        case Port::WEST:
            return get_router_id(c.x - 1, c.y);

        case Port::LOCAL:
        default:
            return -1;
    }
}

// --------------------------------------------------
// ADD ROUTING CANDIDATE
// --------------------------------------------------

inline bool add_candidate(RoutingResult& result,
                          int router_id,
                          Port direction) {

    if (direction == Port::LOCAL) {
        return false;
    }

    if (get_neighbor(router_id, direction) == -1) {
        return false;
    }

    const int index = static_cast<int>(direction);

    if (!result.candidates[index]) {
        result.candidates[index] = true;
        result.candidate_count++;
    }

    return true;
}

// --------------------------------------------------
// ROUTING COMPUTATION
// --------------------------------------------------

inline RoutingResult compute_route(
    int current_router,
    int destination_router,
    Port input_port,
    RoutingMode mode) {

    RoutingResult result{};

    Coordinates current{};
    Coordinates destination{};

    // Validate router IDs.
    if (!get_coordinates(current_router, current) ||
        !get_coordinates(destination_router, destination)) {

        result.status = RouteStatus::INVALID_ROUTER_ID;
        return result;
    }

    // Validate input port.
    if (static_cast<int>(input_port) > 4) {

        result.status = RouteStatus::INVALID_TURN;
        return result;
    }

    // Destination reached.
    if (current_router == destination_router) {

        result.status = RouteStatus::LOCAL_DESTINATION;
        return result;
    }

    const int dx = destination.x - current.x;
    const int dy = destination.y - current.y;

    // ==============================================
    // MODE 1: XY ROUTING
    // ==============================================

    if (mode == RoutingMode::XY) {

        // Horizontal movement has priority.
        if (dx > 0) {
            add_candidate(result, current_router, Port::EAST);
        }
        else if (dx < 0) {
            add_candidate(result, current_router, Port::WEST);
        }

        // Vertical movement occurs only after
        // horizontal coordinates match.
        else if (dy > 0) {
            add_candidate(result, current_router, Port::NORTH);
        }
        else if (dy < 0) {
            add_candidate(result, current_router, Port::SOUTH);
        }

        return result;
    }

    // ==============================================
    // MODE 2: WEST-FIRST ROUTING
    // ==============================================

    if (mode == RoutingMode::WEST_FIRST) {

        // If destination is west, WEST must be
        // selected before north/south movement.
        if (dx < 0) {

            // Prohibited turns:
            // NORTH input -> WEST output
            // SOUTH input -> WEST output

            if (input_port == Port::NORTH ||
                input_port == Port::SOUTH) {

                result.status = RouteStatus::INVALID_TURN;
                return result;
            }

            add_candidate(result, current_router, Port::WEST);

            return result;
        }

        // EAST is a minimal candidate.
        if (dx > 0) {
            add_candidate(result, current_router, Port::EAST);
        }

        // NORTH or SOUTH may also be a minimal
        // candidate when vertical movement is needed.
        if (dy > 0) {
            add_candidate(result, current_router, Port::NORTH);
        }
        else if (dy < 0) {
            add_candidate(result, current_router, Port::SOUTH);
        }

        return result;
    }

    // ==============================================
    // INVALID ROUTING MODE
    // ==============================================

    result.status = RouteStatus::INVALID_TURN;
    return result;
}

// --------------------------------------------------
// STRING CONVERSION FUNCTIONS
// --------------------------------------------------

inline std::string port_to_string(Port port) {

    switch (port) {

        case Port::LOCAL: return "LOCAL";
        case Port::NORTH: return "NORTH";
        case Port::EAST:  return "EAST";
        case Port::SOUTH: return "SOUTH";
        case Port::WEST:  return "WEST";

        default:
            return "UNKNOWN";
    }
}

inline std::string route_status_to_string(RouteStatus status) {

    switch (status) {

        case RouteStatus::SUCCESS:
            return "SUCCESS";

        case RouteStatus::LOCAL_DESTINATION:
            return "LOCAL_DESTINATION";

        case RouteStatus::INVALID_ROUTER_ID:
            return "INVALID_ROUTER_ID";

        case RouteStatus::INVALID_TURN:
            return "INVALID_TURN";

        default:
            return "UNKNOWN";
    }
}

} // namespace noc

#endif // ROUTING_H
