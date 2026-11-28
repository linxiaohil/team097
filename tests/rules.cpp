// Compile from the kit root with C++17 and -I engine.
#include "bot_sdk.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <random>
#define private public
#include "../strategy.hpp"
#undef private

constexpr int side = 41;
int cell(int x, int y) { return y * side + x; }

int scoreDifference(const Strategy& bot, const std::array<int, side * side>& owners) {
    std::array<int, 2> values{}, edges{};
    for (int i = 0; i < side * side; ++i) {
        const int player = owners[i];
        if (player < 0) continue;
        values[player] += bot.terr_[i] == bot.T_KEY ? 3 : 1;
        if (bot.base_[i] == player) continue;
        for (int d = 0; d < 4; ++d) {
            const int x = i % side + strat_detail::DX[d], y = i / side + strat_detail::DY[d];
            if (x < 0 || y < 0 || x >= side || y >= side || owners[cell(x, y)] != player)
                ++edges[player];
        }
    }
    return values[0] - edges[0] / 3 - values[1] + edges[1] / 3;
}

int main() {
    using namespace bot_sdk;
    std::vector<std::string> terrain(side, std::string(side, '.'));
    terrain[22][22] = '*';
    terrain[19][19] = '#';
    std::array<Point, 2> bases{{{4, 4}, {36, 36}}};
    const InitState init{0, 600, GameMap(side, "test", "rules", terrain, bases, {{{7, 10}, {{7, 10}}}})};
    Strategy bot(init);
    auto clear = [&] {
        bot.own_ = bot.base_;
        bot.trl_.fill(-1);
        bot.collisionRisk_.fill(false);
        bot.meTl_ = 0;
        bot.myTrail_.clear();
    };
    auto position = [&](int mx, int my, int md, int ox, int oy, int od) {
        bot.meX_ = mx; bot.meY_ = my; bot.meDir_ = md;
        bot.opX_ = ox; bot.opY_ = oy; bot.opDir_ = od;
        bot.meAlive_ = bot.opAlive_ = true;
    };
    clear();
    position(10, 10, 3, 12, 10, 2);
    assert(bot.canCollide(3));
    bot.own_[cell(11, 10)] = 0;
    assert(!bot.canCollide(3));
    clear();
    position(10, 10, 3, 11, 10, 2);
    assert(bot.canCollide(3));
    position(7, 10, 3, 10, 10, 2);
    assert(!bot.canCollide(3));

    clear();
    position(9, 10, 0, 7, 10, 3);
    bot.own_[cell(9, 9)] = 0;
    bot.trl_[cell(9, 10)] = 0;
    bot.myTrail_ = {cell(9, 10)};
    bot.meTl_ = 1;
    bot.buildEnemyReach();
    bot.minSweep_ = bot.sweepTick_[cell(9, 10)];
    assert(bot.minSweep_ == 2 && bot.de_[cell(9, 10)] == 1);
    Strategy::Leg close{0, -1};
    Strategy::Sim loop{};
    assert(bot.simulate(&close, 1, loop) && loop.closureTick == 1 && bot.pathSafe(loop));
    bot.minSweep_ = 1;
    assert(!bot.pathSafe(loop));

    std::mt19937 rng(801406);
    int protectedCells = 0;
    for (int sample = 0; sample < 100; ++sample) {
        clear();
        loop = {};
        const int x0 = sample % 2 ? 31 : 17, x1 = sample % 2 ? 38 : 25;
        const int y0 = sample % 2 ? 34 : 17, y1 = sample % 2 ? 36 : 25;
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const int i = cell(x, y);
                if (bot.terr_[i] == bot.T_WALL) continue;
                if (bot.base_[i] < 0) bot.own_[i] = int(rng() % 3) - 1;
                if (bot.own_[i] == 0 || (x != x0 && x != x1 && y != y0 && y != y1)) continue;
                if (bot.base_[i] == 1) ++protectedCells;
                if (rng() % 2) {
                    bot.trl_[i] = 0;
                    bot.myTrail_.push_back(i);
                } else loop.tcells[loop.nt++] = i;
            }
        }
        auto captured = bot.own_;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const int i = cell(x, y);
                if (bot.base_[i] != 1 && bot.terr_[i] != bot.T_WALL) captured[i] = 0;
            }
        // Disable the strategic premium for an independent raw-score comparison.
        for (int i = 0; i < side * side; ++i) {
            const double value = bot.terr_[i] == bot.T_KEY ? 3.0 : 1.0;
            bot.tileValue_[i] = value * (bot.own_[i] == 1 ? 2.0 / P_EW : 1.0);
        }
        bot.buildRows();
        const int expected = scoreDifference(bot, captured) - scoreDifference(bot, bot.own_);
        assert(std::abs(bot.exactGain(loop) - expected) < 1e-7);
    }
    assert(protectedCells > 0);
    std::cout << "Collision and boost checks passed; 100 enclosure score cases passed.\n";
}
