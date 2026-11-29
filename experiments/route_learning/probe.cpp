#include "planner.hpp"
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

namespace {

bot_sdk::InitState read_init() {
    int seat, max_turns, n, count;
    std::string stage, id;
    std::cin >> seat >> max_turns >> n >> stage >> id;
    std::vector<std::string> terrain(n);
    for (auto& row : terrain) std::cin >> row;
    std::array<bot_sdk::Point, 2> calib{};
    for (auto& p : calib) std::cin >> p.x >> p.y;
    std::cin >> count;
    std::vector<bot_sdk::BoostZone> zones(count);
    for (auto& zone : zones) {
        std::cin >> zone.marker.x >> zone.marker.y >> count;
        zone.cells.resize(count);
        for (auto& p : zone.cells) std::cin >> p.x >> p.y;
    }
    return {seat, max_turns, {n, stage, id, std::move(terrain), calib, std::move(zones)}};
}

bot_sdk::TurnState read_turn(int turn) {
    bot_sdk::TurnState state{};
    state.turn = turn;
    state.owner.resize(route_learning::width);
    state.contour.resize(route_learning::width);
    for (auto& row : state.owner) std::cin >> row;
    for (auto& row : state.contour) std::cin >> row;
    for (auto& beam : state.beams) {
        std::cin >> beam.seat >> beam.x >> beam.y >> beam.dir >> beam.speed
                 >> beam.alive >> beam.restart_in;
    }
    for (auto& score : state.score) std::cin >> score;
    for (auto& lead_turns : state.lead_turns) std::cin >> lead_turns;
    for (auto& time_us : state.time_us) std::cin >> time_us;
    return state;
}

void write_routes(const std::vector<route_learning::Candidate>& routes) {
    std::cout << '[';
    for (std::size_t i = 0; i < routes.size(); ++i) {
        const auto& route = routes[i];
        if (i) std::cout << ',';
        std::cout << "{\"actions\":\"" << route.actions << "\",\"features\":[";
        for (std::size_t f = 0; f < route.features.size(); ++f) {
            if (f) std::cout << ',';
            std::cout << route.features[f];
        }
        std::cout << "]}";
    }
    std::cout << ']' << std::endl;
}
}

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::cout << std::setprecision(9);
    std::unique_ptr<route_learning::Planner> planner;
    char phase;
    int sequence;
    while (std::cin >> phase >> sequence) {
        if (phase == 'I') {
            planner = std::make_unique<route_learning::Planner>(read_init());
            write_routes({});
        } else if (phase == 'T' && planner) {
            const auto state = read_turn(sequence);
            if (!std::cin) return 2;
            write_routes(planner->candidates(state));
        } else if (phase == 'E') {
            return 0;
        } else {
            return 2;
        }
        if (!std::cin) return 2;
    }
}
