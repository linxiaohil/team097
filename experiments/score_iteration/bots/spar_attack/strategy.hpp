#pragma once

#include "bot_sdk.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>

// A chase bot. Search the command graph for cuts and for approaches that
// threaten the next excursion, giving favorable contact priority.
class Strategy {
public:
    explicit Strategy(const bot_sdk::InitState& init)
        : seat_(init.seat), foe_(1 - seat_), turns_(init.max_turns), calib_(init.map.calib()) {
        for (int cell = 0; cell < cells; ++cell) {
            wall_[cell] = init.map.terrain()[cell / width][cell % width] == '#';
            for (int d = 0; d < 4; ++d) {
                const int first = adjacent(cell, d);
                if (first < 0 || init.map.terrain()[first / width][first % width] == '#') continue;
                moves_[cell][d].first = first;
                if (init.map.move_steps(cell % width, cell / width) == 1) {
                    moves_[cell][d].last = first;
                    continue;
                }
                const int last = adjacent(first, d);
                if (last >= 0 && init.map.terrain()[last / width][last % width] != '#') {
                    moves_[cell][d].last = last;
                }
            }
        }
    }

    std::string act(const bot_sdk::TurnState& state) {
        const auto& me = state.beams[seat_];
        const auto& foe = state.beams[foe_];
        if (!me.alive) return std::string(1, me.dir);
        const int start = position(me.x, me.y);
        const int heading = direction(me.dir);
        const int foeCell = foe.alive ? position(foe.x, foe.y) : spawn(foe_);
        const int foeHeading = foe.alive ? direction(foe.dir) : (foe_ == 0 ? 0 : 1);
        int exposed = 0;
        int foeExposed = 0;
        for (int cell = 0; cell < cells; ++cell) {
            const char owner = state.owner[cell / width][cell % width];
            const char trail = state.contour[cell / width][cell % width];
            owner_[cell] = owner == '.' ? -1 : owner - '0';
            trail_[cell] = trail == '.' ? -1 : trail - '0';
            exposed += trail_[cell] == seat_;
            foeExposed += trail_[cell] == foe_;
        }
        const int foeClose = forecast(foeCell, foeHeading, foe.alive ? 0 : foe.restart_in);
        int vulnerability = unreachable;
        for (int cell = 0; cell < cells; ++cell) {
            if (trail_[cell] == seat_) vulnerability = std::min(vulnerability, danger_[cell]);
        }
        const bool retreat = exposed && vulnerability <= 2 + exposed / 8;
        const int horizon = std::min(18, turns_ - state.turn + 1);
        int best = heading;
        double bestScore = -1e9;
        for (int d = 0; d < 4; ++d) {
            if (d == (heading ^ 1)) continue;
            const Move move = moves_[start][d];
            const bool firstCuts = move.first >= 0 && trail_[move.first] == foe_;
            if (!valid(move, seat_) && !firstCuts) continue;
            const double contact = contactScore(start, d, foeCell, foeHeading, foe.alive,
                                                exposed, foeExposed);
            double score = contact + (firstCuts ? 95.0 : 0.0);
            if (valid(move, seat_)) {
                score += chase(move, d, foeCell, horizon, foeClose, foeExposed, retreat);
            } else {
                score -= 35.0;
            }
            if (d == heading) score += 0.1;
            if (score > bestScore) {
                bestScore = score;
                best = d;
            }
        }
        return std::string(1, commands[best]);
    }

private:
    static constexpr int width = 41;
    static constexpr int cells = width * width;
    static constexpr int unreachable = 1000;
    static constexpr char commands[] = "UDLR";
    static constexpr int dx[] = {0, 0, -1, 1};
    static constexpr int dy[] = {-1, 1, 0, 0};
    struct Move { int first = -1; int last = -1; };
    struct Node { int cell; int heading; int time; };

    int seat_;
    int foe_;
    int turns_;
    std::array<bot_sdk::Point, 2> calib_;
    std::array<bool, cells> wall_{};
    std::array<int, cells> owner_{}, trail_{}, danger_{};
    std::array<std::array<Move, 4>, cells> moves_{};
    std::array<Node, cells * 4> queue_{};

    static int position(int x, int y) { return y * width + x; }
    static int direction(char d) {
        for (int i = 0; i < 4; ++i) if (d == commands[i]) return i;
        return 0;
    }
    static int adjacent(int cell, int d) {
        const int x = cell % width + dx[d], y = cell / width + dy[d];
        return x >= 0 && x < width && y >= 0 && y < width ? position(x, y) : -1;
    }
    static int distance(int a, int b) {
        return std::abs(a % width - b % width) + std::abs(a / width - b / width);
    }
    int spawn(int side) const { return position(calib_[side].x, calib_[side].y); }
    bool valid(Move move, int side) const {
        return move.last >= 0 && trail_[move.first] != side &&
               (trail_[move.last] != side || owner_[move.first] == side);
    }

    int forecast(int start, int heading, int delay) {
        danger_.fill(unreachable);
        danger_[start] = delay;
        int home = owner_[start] == foe_ ? 2 * delay : unreachable;
        std::array<bool, cells * 4> seen{};
        seen[start * 4 + heading] = true;
        queue_[0] = {start, heading, delay};
        int head = 0, tail = 1;
        while (head < tail) {
            const auto [cell, prev, time] = queue_[head++];
            // The next 18 commands cover every destination considered in chase().
            if (time >= 18) continue;
            const int tick = 2 * time + 1;
            for (int d = 0; d < 4; ++d) {
                if (d == (prev ^ 1)) continue;
                const Move move = moves_[cell][d];
                if (move.first < 0 || (trail_[move.first] == foe_ && tick <= home)) continue;
                danger_[move.first] = std::min(danger_[move.first], time + 1);
                if (owner_[move.first] == foe_) home = std::min(home, tick);
                if (move.last < 0) continue;
                if (move.last != move.first) {
                    if (trail_[move.last] == foe_ && tick + 1 <= home) continue;
                    danger_[move.last] = std::min(danger_[move.last], time + 1);
                    if (owner_[move.last] == foe_) home = std::min(home, tick + 1);
                }
                const int key = move.last * 4 + d;
                if (seen[key]) continue;
                seen[key] = true;
                queue_[tail++] = {move.last, d, time + 1};
            }
        }
        return home;
    }

    double chase(Move first, int heading, int foeCell, int horizon, int foeClose,
                 int foeExposed, bool retreat) {
        std::array<bool, cells * 4> seen{};
        queue_[0] = {first.last, heading, 1};
        seen[first.last * 4 + heading] = true;
        int head = 0, tail = 1;
        double best = -1e9;
        const double reward = 170.0 + std::min(foeExposed, 60) * 1.8;
        auto cutValue = [&](int cell, int tick) {
            if (foeExposed && trail_[cell] == foe_ && tick <= foeClose) {
                best = std::max(best, reward - 5.0 * tick);
            }
        };
        cutValue(first.first, 1);
        if (first.first != first.last) cutValue(first.last, 2);
        if (retreat && owner_[first.first] == seat_) best = std::max(best, 88.0);
        while (head < tail) {
            const auto [cell, prev, time] = queue_[head++];
            const int gap = distance(cell, foeCell);
            int frontier = 0;
            for (int d = 0; d < 4; ++d) {
                const int next = adjacent(cell, d);
                if (next >= 0 && !wall_[next] && owner_[next] == foe_) ++frontier;
            }
            double pressure = 55.0 - 2.7 * gap - 1.6 * time;
            if (owner_[cell] == seat_) pressure += 18;
            if (owner_[cell] == foe_) pressure -= 16;
            if (frontier > 0 && owner_[cell] != foe_) pressure += 8;
            if (danger_[cell] <= time && owner_[cell] != seat_) pressure -= 10;
            if (retreat && owner_[cell] == seat_) pressure = std::max(pressure, 92.0 - 4 * time);
            best = std::max(best, pressure);
            if (time >= horizon) continue;
            for (int d = 0; d < 4; ++d) {
                if (d == (prev ^ 1)) continue;
                const Move move = moves_[cell][d];
                if (!valid(move, seat_)) continue;
                cutValue(move.first, 2 * time + 1);
                if (move.first != move.last) cutValue(move.last, 2 * time + 2);
                const int key = move.last * 4 + d;
                if (seen[key]) continue;
                seen[key] = true;
                queue_[tail++] = {move.last, d, time + 1};
            }
        }
        return best;
    }

    double contactScore(int start, int dir, int foeStart, int foeDir, bool foeAlive,
                        int exposed, int foeExposed) const {
        if (!foeAlive || distance(start, foeStart) > 4) return 0.0;
        double worst = 100.0;
        double total = 0.0;
        for (int d = 0; d < 4; ++d) {
            if (d == (foeDir ^ 1)) continue;
            const Move a = moves_[start][dir], b = moves_[foeStart][d];
            int u = start, v = foeStart;
            bool dead = false, foeDead = false;
            bool closed = false, foeClosed = false;
            int touched = -1, foeTouched = -1;
            for (int step = 0; step < 2; ++step) {
                bool moving = !dead && (step == 0 || a.first != a.last);
                bool foeMoving = !foeDead && (step == 0 || b.first != b.last);
                const int next = step == 0 ? a.first : a.last;
                const int foeNext = step == 0 ? b.first : b.last;
                if (moving && next < 0) { dead = true; moving = false; }
                if (foeMoving && foeNext < 0) { foeDead = true; foeMoving = false; }
                if (moving && foeMoving && (next == foeNext || (next == v && foeNext == u))) {
                    if (owner_[next] != seat_) { dead = true; moving = false; }
                    if (owner_[foeNext] != foe_) { foeDead = true; foeMoving = false; }
                }
                if (moving) {
                    u = next;
                    dead |= !closed && trail_[u] == seat_;
                    foeDead |= (!foeClosed && trail_[u] == foe_) || u == foeTouched;
                }
                if (foeMoving) {
                    v = foeNext;
                    foeDead |= !foeClosed && trail_[v] == foe_;
                    dead |= (!closed && trail_[v] == seat_) || v == touched;
                }
                if (step == 0 && moving && !dead) {
                    if (owner_[u] != seat_) touched = u;
                    else closed = exposed > 0;
                }
                if (step == 0 && foeMoving && !foeDead) {
                    if (owner_[v] != foe_) foeTouched = v;
                    else foeClosed = foeExposed > 0;
                }
            }
            const double outcome = 65.0 * foeDead - 78.0 * dead;
            worst = std::min(worst, outcome);
            total += outcome;
        }
        return 0.55 * worst + 0.15 * total;
    }
};
