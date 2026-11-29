#pragma once
#include "sim.hpp"
#include "planner.hpp"

class Strategy {
public:
    explicit Strategy(const bot_sdk::InitState& init)
        : me_(init.seat), limit_(init.max_turns), sim_(init),
          ours_(new RoutePlanner(init)), opponent_(new RoutePlanner(opposite(init), false)) {}

    std::string act(const bot_sdk::TurnState& state) {
        const char action = ours_->act(state).front();
        if (!state.beams[me_].alive || state.turn + 130 < limit_)
            return std::string(1, action);
        const auto reference = ours_->selectedRoute(action);
        if (reference.size() < 2) return std::string(1, action);

        const char reply = opponent_->act(state).front();
        const auto rival = opponent_->selectedRoute(reply);
        if (rival.size() < 2) return std::string(1, action);
        const auto projected = [&](const std::string& path) {
            sim_.reset(state);
            const int rounds = std::min<int>({int(path.size()), int(rival.size()), limit_ - state.turn + 1});
            for (int t = 0; t < rounds; ++t)
                sim_.step(me_ == 0 ? path[t] : rival[t], me_ == 1 ? path[t] : rival[t]);
            const auto& end = sim_.state;
            const int margin = end.score[me_] - end.score[1-me_];
            const int initial = state.score[me_] - state.score[1-me_];
            const int down = 25 * (int(end.beams[me_].alive) - int(end.beams[1-me_].alive));
            return double(margin - initial + down) / (15 + rounds);
        };
        const int original = strat_detail::dirIndex(action);
        const double baseline = projected(reference);
        const double rate = ours_->choices[original].rate;
        double best = baseline + 0.7;
        char chosen = action;
        for (int d = 0; d < 4; ++d) {
            const auto& alternative = ours_->choices[d];
            if (d == original || alternative.moves.size() < 2 || alternative.rate < rate * 0.55) continue;
            const double value = projected(alternative.moves) + 0.20 * (alternative.rate - rate);
            if (value > best) { best = value; chosen = alternative.moves.front(); }
        }
        return std::string(1, chosen);
    }
private:
    static bot_sdk::InitState opposite(bot_sdk::InitState init) {
        init.seat = 1 - init.seat;
        return init;
    }
    int me_, limit_;
    c25::Simulator sim_;
    std::unique_ptr<RoutePlanner> ours_, opponent_;
};
