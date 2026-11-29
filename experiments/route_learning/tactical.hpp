#pragma once
#include "bot_sdk.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>

namespace route_tactics {

class Search {
    static constexpr int side = 41;
    static constexpr int cells = side * side;
    static constexpr std::array<char, 4> commands{'U', 'D', 'L', 'R'};
    static constexpr std::array<int, 4> dx{0, 0, -1, 1};
    static constexpr std::array<int, 4> dy{-1, 1, 0, 0};
    using Grid = std::array<signed char, cells>;
    using Mask = std::array<bool, cells>;
    using Pair = std::array<int, 2>;

    struct Position {
        Grid owner, ink;
        Pair cell, dir, rest, score, leads, trails;
        int turn;
    };

public:
    explicit Search(const bot_sdk::InitState& init) : seat_(init.seat), end_(init.max_turns) {
        base_.fill(-1);
        for (int s = 0; s < 2; ++s) {
            const auto point = init.map.calib()[s];
            start_[s] = point.y * side + point.x;
            for (int y = std::max(0, point.y - 1); y <= std::min(side - 1, point.y + 1); ++y)
                for (int x = std::max(0, point.x - 1); x <= std::min(side - 1, point.x + 1); ++x)
                    base_[y * side + x] = s;
        }
        for (int c = 0; c < cells; ++c) {
            const int x = c % side, y = c / side;
            const char terrain = init.map.terrain()[y][x];
            value_[c] = terrain == '#' ? 0 : (terrain == '*' ? 3 : 1);
            speed_[c] = init.map.move_steps(x, y);
            for (int d = 0; d < 4; ++d) {
                const int nx = x + dx[d], ny = y + dy[d];
                next_[c][d] = nx < 0 || nx >= side || ny < 0 || ny >= side ? -1 : ny * side + nx;
            }
        }
    }

    char choose(const bot_sdk::TurnState& snapshot, char preferred) const {
        const auto& ours = snapshot.beams[seat_];
        const auto& theirs = snapshot.beams[1 - seat_];
        if (!ours.alive || !theirs.alive || snapshot.turn > end_) return preferred;

        const int head_distance = std::abs(ours.x - theirs.x) + std::abs(ours.y - theirs.y);
        if (head_distance > 8 && !trail_within_two_turns(snapshot, ours, 1 - seat_)
                              && !trail_within_two_turns(snapshot, theirs, seat_)) return preferred;

        Position current{};
        current.turn = snapshot.turn - 1;
        current.score = snapshot.score;
        current.leads = snapshot.lead_turns;
        for (int s = 0; s < 2; ++s) {
            const auto& beam = snapshot.beams[s];
            current.cell[s] = beam.y * side + beam.x;
            current.dir[s] = direction(beam.dir);
        }
        for (int c = 0; c < cells; ++c) {
            current.owner[c] = player(snapshot.owner[c / side][c % side]);
            const int ink = player(snapshot.contour[c / side][c % side]);
            current.ink[c] = ink;
            if (ink >= 0) ++current.trails[ink];
        }
        return commands[search(current, direction(preferred), std::min(2, end_ - current.turn)).second];
    }

private:
    int seat_, end_;
    Pair start_{};
    Grid base_{}, value_{}, speed_{};
    std::array<std::array<int, 4>, cells> next_{};

    static int direction(char action) {
        const auto found = std::find(commands.begin(), commands.end(), action);
        return found == commands.end() ? 0 : static_cast<int>(found - commands.begin());
    }

    static int player(char ink) {
        return ink == '0' || ink == '1' ? ink - '0' : -1;
    }

    static bool trail_within_two_turns(const bot_sdk::TurnState& state, const bot_sdk::Beam& beam, int owner) {
        for (int y = std::max(0, beam.y - 4); y <= std::min(side - 1, beam.y + 4); ++y) {
            const int dx = 4 - std::abs(y - beam.y);
            for (int x = std::max(0, beam.x - dx); x <= std::min(side - 1, beam.x + dx); ++x)
                if (state.contour[y][x] == '0' + owner) return true;
        }
        return false;
    }

    static bool legal(const Position& p, int seat, int d) {
        return p.rest[seat] ? d == p.dir[seat] : d != (p.dir[seat] ^ 1);
    }

    static void set_ink(Position& p, int c, int seat) {
        const int old = p.ink[c];
        if (old == seat) return;
        if (old >= 0) --p.trails[old];
        if (seat >= 0) ++p.trails[seat];
        p.ink[c] = seat;
    }

    static void clear_ink(Position& p, int seat) {
        if (!p.trails[seat]) return;
        for (auto& ink : p.ink) if (ink == seat) ink = -1;
        p.trails[seat] = 0;
    }

    Mask candidates(const Position& p, int seat) const {
        Mask reached{};
        std::array<int, cells> queue{};
        int count = 0;
        auto push = [&](int c) {
            if (c < 0 || reached[c] || p.owner[c] == seat || p.ink[c] == seat) return;
            reached[c] = true;
            queue[count++] = c;
        };
        for (int i = 0; i < side; ++i) {
            push(i);
            push((side - 1) * side + i);
            push(i * side);
            push(i * side + side - 1);
        }
        for (int i = 0; i < count; ++i) for (int neighbor : next_[queue[i]]) push(neighbor);
        Mask gained{};
        for (int c = 0; c < cells; ++c)
            gained[c] = !reached[c] && p.owner[c] != seat && value_[c] && base_[c] != 1 - seat;
        return gained;
    }

    bool move(Position& p, const Pair& steps, int substep, std::array<bool, 2>& dead) const {
        Pair target{-1, -1};
        for (int s = 0; s < 2; ++s) {
            if (dead[s] || steps[s] <= substep) continue;
            const int c = next_[p.cell[s]][p.dir[s]];
            if (c < 0 || !value_[c]) dead[s] = true;
            else target[s] = c;
        }
        if (target[0] >= 0 && target[1] >= 0 &&
            (target[0] == target[1] || (target[0] == p.cell[1] && target[1] == p.cell[0]))) {
            for (int s = 0; s < 2; ++s) if (p.owner[target[s]] != s) dead[s] = true;
        }
        const std::array<bool, 2> moved{target[0] >= 0 && !dead[0], target[1] >= 0 && !dead[1]};
        // Every completed move reads the same pre-extension ink, including mutual cuts.
        for (int s = 0; s < 2; ++s) {
            if (!moved[s]) continue;
            p.cell[s] = target[s];
            const int swept = p.ink[target[s]];
            if (swept >= 0) dead[swept] = true;
        }
        std::array<bool, 2> close{};
        for (int s = 0; s < 2; ++s) {
            if (!moved[s] || dead[s]) continue;
            if (p.owner[p.cell[s]] != s) set_ink(p, p.cell[s], s);
            else close[s] = p.trails[s] > 0;
        }
        if (!close[0] && !close[1]) return false;
        const Mask a = close[0] ? candidates(p, 0) : Mask{};
        const Mask b = close[1] ? candidates(p, 1) : Mask{};
        for (int c = 0; c < cells; ++c) if (a[c] != b[c]) p.owner[c] = b[c];
        for (int s = 0; s < 2; ++s) if (close[s]) clear_ink(p, s);
        return true;
    }

    void advance(Position& p, Pair actions) const {
        Pair steps{};
        const Pair resting = p.rest;
        for (int s = 0; s < 2; ++s) {
            if (resting[s]) continue;
            steps[s] = speed_[p.cell[s]];
            p.dir[s] = actions[s];
        }
        std::array<bool, 2> dead{};
        bool capture = false;
        for (int n = 0; n < std::max(steps[0], steps[1]); ++n)
            capture |= move(p, steps, n, dead);
        auto scrap = [&](int s) {
            clear_ink(p, s);
            p.rest[s] = 5;
            p.cell[s] = -1;
        };
        for (int s = 0; s < 2; ++s) if (dead[s]) scrap(s);
        std::array<bool, 2> restart_hit{};
        for (int s = 0; s < 2; ++s) {
            if (resting[s] && --p.rest[s] == 0) {
                p.cell[s] = start_[s];
                p.dir[s] = s;
                restart_hit[1 - s] = p.ink[start_[s]] == 1 - s;
            }
        }
        for (int s = 0; s < 2; ++s) if (restart_hit[s]) scrap(s);
        for (int s = 0; s < 2; ++s)
            if (!p.rest[s] && p.owner[p.cell[s]] != s) set_ink(p, p.cell[s], s);
        if (capture) {
            p.score = {};
            Pair edges{};
            for (int c = 0; c < cells; ++c) {
                const int s = p.owner[c];
                if (s < 0) continue;
                p.score[s] += value_[c];
                if (base_[c] == s) continue;
                for (int neighbor : next_[c])
                    if (neighbor < 0 || p.owner[neighbor] != s) ++edges[s];
            }
            for (int s = 0; s < 2; ++s) p.score[s] -= edges[s] / 3;
        }
        if (p.score[0] != p.score[1]) ++p.leads[p.score[1] > p.score[0]];
        ++p.turn;
    }

    int evaluate(const Position& p) const {
        const int foe = 1 - seat_;
        const int gap = p.score[seat_] - p.score[foe];
        if (p.turn == end_) return 1024 * gap + (p.leads[seat_] - p.leads[foe]);
        return 4 * gap + 8 * (p.rest[foe] - p.rest[seat_]);
    }

    std::pair<int, int> search(const Position& p, int preferred, int depth) const {
        const int foe = 1 - seat_;
        int best = std::numeric_limits<int>::min(), action = preferred;
        for (int i = 0; i < 4; ++i) {
            const int d = (preferred + i) % 4;
            if (!legal(p, seat_, d)) continue;
            int worst = std::numeric_limits<int>::max();
            for (int o = 0; o < 4; ++o) {
                if (!legal(p, foe, o)) continue;
                Pair dirs{};
                dirs[seat_] = d;
                dirs[foe] = o;
                auto after = p;
                advance(after, dirs);
                const int score = depth == 1 ? evaluate(after) : search(after, after.dir[seat_], depth - 1).first;
                worst = std::min(worst, score);
                if (worst <= best) break;
            }
            if (worst > best) {
                best = worst;
                action = d;
            }
        }
        return {best, action};
    }
};

}  // namespace route_tactics
