#pragma once
#include "c9.hpp"
#include "c12.hpp"
#include "c13.hpp"

class Strategy {
public:
    explicit Strategy(const bot_sdk::InitState& init)
        : seat_(init.seat), forecast_(new C9Planner(init)), rectangle_(new C12Planner(init)),
          staircase_(new C13Planner(init)) {}

    std::string act(const bot_sdk::TurnState& state) {
        const int margin = state.score[seat_] - state.score[1 - seat_];
        const auto& beam = state.beams[seat_];
        const bool atHome = beam.alive && state.owner[beam.y][beam.x] == char('0' + seat_);
        const bool restart = wasAlive_ && !beam.alive;
        wasAlive_ = beam.alive;
        const int duration = state.turn - start_;
        if ((atHome || restart) && duration >= 42) {
            const double rate = double(margin - initialMargin_) / duration;
            const bool losing = rate < -0.32 || (margin < -85 && rate < 0.3);
            reward_[mode_] = 0.55 * reward_[mode_] + 0.45 * std::clamp(rate, -4.0, 4.0);
            if (losing || (duration > 105 && margin < 20)) {
                int next = (mode_ + 1) % 3;
                const int other = (mode_ + 2) % 3;
                if (reward_[other] > reward_[next] + 0.2) next = other;
                mode_ = next;
            }
            start_ = state.turn;
            initialMargin_ = margin;
        }
        if (mode_ == 0) return rectangle_->act(state);
        if (mode_ == 1) return staircase_->act(state);
        return forecast_->act(state);
    }
private:
    int seat_, mode_ = 0, start_ = 1, initialMargin_ = 0;
    bool wasAlive_ = true;
    std::array<double, 3> reward_{};
    std::unique_ptr<C9Planner> forecast_;
    std::unique_ptr<C12Planner> rectangle_;
    std::unique_ptr<C13Planner> staircase_;
};
