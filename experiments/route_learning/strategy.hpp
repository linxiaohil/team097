#pragma once
#include "planner.hpp"

#ifndef ROUTE_MODEL
#define ROUTE_MODEL 0
#endif

#if ROUTE_MODEL == 1 || ROUTE_MODEL == 2
#include "weights.hpp"
#endif
#if ROUTE_MODEL == 3
#include "tactical.hpp"
#endif

class Strategy {
public:
    explicit Strategy(const bot_sdk::InitState& init) : planner_(init), seat_(init.seat)
#if ROUTE_MODEL == 3
        , tactics_(init)
#endif
    {}

    std::string act(const bot_sdk::TurnState& state) {
        std::string proposed = plan(state);
#if ROUTE_MODEL == 3
        const char action = tactics_.choose(state, proposed.front());
        if (action != proposed.front()) route_.clear();
        return std::string(1, action);
#else
        return proposed;
#endif
    }

private:
    std::string plan(const bot_sdk::TurnState& state) {
        const auto& beam = state.beams[seat_];
        if (!beam.alive) {
            route_.clear();
            return std::string(1, beam.dir);
        }
        if (!route_.empty() && next_ < route_.size()) {
            planner_.prepare(state);
            if (planner_.valid_suffix(route_, next_)) return std::string(1, route_[next_++]);
        }
        auto routes = planner_.candidates(state);
        if (routes.empty()) {
            route_.clear();
            return std::string(1, planner_.fallback());
        }
        const auto best = std::max_element(routes.begin(), routes.end(), [](const auto& a, const auto& b) {
            return score(a) < score(b);
        });
        route_ = best->actions;
        next_ = 1;
        return std::string(1, route_.front());
    }

private:
    static float score(const route_learning::Candidate& route) {
#if ROUTE_MODEL == 1
        return route_weights::score(route.features, false);
#elif ROUTE_MODEL == 2
        return route_weights::score(route.features, true);
#else
        return route.heuristic;
#endif
    }

    route_learning::Planner planner_;
    int seat_;
#if ROUTE_MODEL == 3
    route_tactics::Search tactics_;
#endif
    std::string route_;
    std::size_t next_ = 0;
};
