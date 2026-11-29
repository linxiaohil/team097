#pragma once
#include "sim.hpp"
#include "planner.hpp"

class Strategy {
public:
    explicit Strategy(const bot_sdk::InitState& init)
        : seat_(init.seat), limit_(init.max_turns), sim_(init), own_(new RoutePlanner(init)),
          rival_(new RoutePlanner(reverse(init), false)) {}

    std::string act(const bot_sdk::TurnState& state) {
        const auto started = Clock::now();
        const char main = own_->act(state).front();
        const auto& us = state.beams[seat_];
        if (!us.alive || !state.beams[1-seat_].alive) return {main};
        // Plan at launch and occasionally in flight, so that moving a single
        // turn does not continuously invalidate a promising simulated choice.
        if (state.turn % 6 != 1 && state.owner[us.y][us.x] != char('0' + seat_)) return {main};
        const std::string first = own_->selectedRoute(main);
        if (first.size() < 2) return {main};
        int other = -1;
        for (int d = 0; d < 4; ++d) {
            const auto& c = own_->choices[d];
            if (strat_detail::DC[d] != main && c.moves.size() >= 2 &&
                (other < 0 || c.rate > own_->choices[other].rate)) other = d;
        }
        if (other < 0) return {main};
        const char reply = rival_->act(state).front();
        const auto enemy = rival_->selectedRoute(reply);
        if (enemy.size() < 2) return {main};
        const int horizon = std::min(limit_ - state.turn + 1, 62);
        auto evaluate = [&](std::string route, double& value) {
            sim_.reset(state);
            std::array<std::string,2> plans;
            plans[seat_] = std::move(route);
            plans[1-seat_] = enemy;
            std::array<unsigned,2> index{};
            auto usCopy = std::make_unique<RoutePlanner>(*own_);
            auto themCopy = std::make_unique<RoutePlanner>(*rival_);
            int integral = 0;
            const int initial = state.score[seat_] - state.score[1-seat_];
            for (int t = 0; t < horizon; ++t) {
                char actions[2];
                for (int s = 0; s < 2; ++s) {
                    const auto& b = sim_.state.beams[s];
                    if (!b.alive) { actions[s] = b.dir; plans[s].clear(); continue; }
                    if (index[s] >= plans[s].size()) {
                        if (std::chrono::duration<double,std::milli>(Clock::now()-started).count() > 95) return false;
                        auto& p = s == seat_ ? usCopy : themCopy;
                        const char next = p->act(sim_.state).front();
                        plans[s] = p->selectedRoute(next);
                        index[s] = 0;
                    }
                    actions[s] = plans[s][index[s]++];
                }
                sim_.step(actions[0], actions[1]);
                integral += sim_.state.score[seat_] - sim_.state.score[1-seat_] - initial;
            }
            value = sim_.state.score[seat_] - sim_.state.score[1-seat_] - initial + 0.30 * integral / horizon;
            return true;
        };
        double standard, alternative;
        if (evaluate(first, standard) && evaluate(own_->choices[other].moves, alternative) &&
            alternative > standard + 18) return {strat_detail::DC[other]};
        return {main};
    }
private:
    using Clock = std::chrono::steady_clock;
    static bot_sdk::InitState reverse(bot_sdk::InitState init) { init.seat = 1-init.seat; return init; }
    int seat_, limit_;
    c25::Simulator sim_;
    std::unique_ptr<RoutePlanner> own_, rival_;
};
