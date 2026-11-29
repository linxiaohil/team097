#pragma once
#include "bot_sdk.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <string>
#include <vector>

class Strategy {
    static constexpr int width = 41;
    static constexpr int cells = width * width;
    static constexpr int infinity = 10000;
    static constexpr char commands[] = "UDLR";
    static constexpr int dx[] = {0, 0, -1, 1};
    static constexpr int dy[] = {-1, 1, 0, 0};

    struct Move {
        int first = -1;
        int last = -1;
    };
    struct Node {
        int cell;
        int facing;
        int turns;
        int first;
    };
    struct Launch {
        Node node;
        int direction;
        int priority;
    };
    struct Candidate {
        int action;
        int duration;
        double estimate;
        std::vector<int> added;
    };

    int seat_;
    int limit_;
    int opponent_;
    std::array<int, 2> spawn_{};
    std::array<int, cells> fixed_{};
    std::array<int, cells> value_{};
    std::array<std::array<int, 4>, cells> next_{};
    std::array<std::array<Move, 4>, cells> moves_{};
    std::array<int, cells> owner_{};
    std::array<int, cells> trail_{};
    std::array<int, cells> enemyTick_{};
    std::array<int, cells> trace_{};
    int traceId_ = 0;
    int oldestTick_ = infinity;
    int remaining_ = 0;
    int position_ = 0;
    int facing_ = 0;

    static int index(int x, int y) { return y * width + x; }

    static int direction(char value) {
        for (int d = 0; d < 4; ++d)
            if (commands[d] == value) return d;
        return 0;
    }

    static int mark(char value) { return value == '0' || value == '1' ? value - '0' : -1; }

    bool inside(Move m) const {
        return m.last >= 0 && owner_[m.first] == seat_ && owner_[m.last] == seat_;
    }

    void opponentReach(const bot_sdk::Beam& opponent) {
        enemyTick_.fill(infinity);
        const int delay = opponent.alive ? 0 : opponent.restart_in;
        const int start = opponent.alive ? index(opponent.x, opponent.y) : spawn_[opponent_];
        const int heading = opponent.alive ? direction(opponent.dir) : opponent_;
        enemyTick_[start] = 2 * delay;
        std::array<std::array<bool, 4>, cells> seen{};
        std::array<Node, cells * 4> queue{};
        int head = 0;
        int tail = 1;
        queue[0] = {start, heading, delay, -1};
        seen[start][heading] = true;
        while (head < tail) {
            const Node state = queue[head++];
            const int tick = 2 * state.turns + 1;
            for (int d = 0; d < 4; ++d) {
                if (d == (state.facing ^ 1)) continue;
                const auto [first, last] = moves_[state.cell][d];
                if (first < 0) continue;
                enemyTick_[first] = std::min(enemyTick_[first], tick);
                if (last < 0) continue;
                if (last != first) enemyTick_[last] = std::min(enemyTick_[last], tick + 1);
                if (seen[last][d]) continue;
                seen[last][d] = true;
                queue[tail++] = {last, d, state.turns + 1, -1};
            }
        }
    }

    std::vector<Launch> launches(bool outside) const {
        std::array<std::array<bool, 4>, cells> seen{};
        std::array<Node, cells * 4> queue{};
        std::vector<Launch> exits;
        int head = 0;
        int tail = 1;
        queue[0] = {position_, facing_, 0, -1};
        seen[position_][facing_] = true;
        while (head < tail) {
            const Node state = queue[head++];
            for (int d = 0; d < 4; ++d) {
                if (d == (state.facing ^ 1)) continue;
                const Move move = moves_[state.cell][d];
                if (move.last < 0) continue;
                if (outside || !inside(move)) {
                    int open = 0;
                    for (int tile = move.first; tile >= 0 && owner_[tile] != seat_ && open < 12;
                         tile = next_[tile][d]) ++open;
                    const int priority = 2 * open - 3 * state.turns + std::min(20, enemyTick_[move.first] / 2);
                    exits.push_back({state, d, priority});
                } else if (state.turns < 9 && state.turns + 1 < remaining_ && !seen[move.last][d]) {
                    seen[move.last][d] = true;
                    queue[tail++] = {move.last, d, state.turns + 1, state.turns == 0 ? d : state.first};
                }
            }
        }
        std::stable_sort(exits.begin(), exits.end(), [](const Launch& a, const Launch& b) {
            return a.priority > b.priority;
        });
        std::vector<Launch> picked;
        for (const Launch& exit : exits) {
            const bool crowded = std::any_of(picked.begin(), picked.end(), [&](const Launch& earlier) {
                const int x = exit.node.cell % width - earlier.node.cell % width;
                const int y = exit.node.cell / width - earlier.node.cell / width;
                return exit.direction == earlier.direction && x * x + y * y < 16;
            });
            if (crowded && exit.node.turns != 0) continue;
            picked.push_back(exit);
            if (picked.size() == 14) break;
        }
        return picked;
    }

    Candidate simulate(const Launch& start, const std::array<int, 3>& dirs,
                       int depth, int across, bool outside) {
        Candidate result{start.node.turns ? start.node.first : dirs[0], 0, 0.0, {}};
        result.added.reserve(64);
        int cell = start.node.cell;
        int turns = start.node.turns;
        int cutoff = oldestTick_;
        const int stops[] = {depth, across, width};
        ++traceId_;
        bool drawing = outside;
        for (int leg = 0; leg < 3; ++leg) {
            for (int i = 0; i < stops[leg] && turns < remaining_; ++i) {
                const auto [first, last] = moves_[cell][dirs[leg]];
                if (last < 0) return result;
                ++turns;
                int step = 0;
                for (int tile : {first, last}) {
                    if (step == 1 && first == last) break;
                    ++step;
                    const int tick = 2 * (turns - 1) + step;
                    if (trail_[tile] == seat_ || trace_[tile] == traceId_ || cutoff <= tick)
                        return result;
                    if (owner_[tile] == seat_) {
                        if (!drawing) continue;
                        if (step == 1 && first != last && owner_[last] != seat_
                            && enemyTick_[last] <= tick + 1 && trail_[last] != opponent_) return result;
                        result.duration = turns;
                        result.estimate = (depth * across + 2.0 * result.added.size()) / (turns + 16.0);
                        return result;
                    }
                    drawing = true;
                    trace_[tile] = traceId_;
                    result.added.push_back(tile);
                    cutoff = std::min(cutoff, enemyTick_[tile]);
                }
                cell = last;
            }
        }
        return result;
    }

    int captureDelta(const Candidate& choice) const {
        std::array<bool, cells> wall{};
        std::array<bool, cells> reached{};
        std::array<int, cells> queue{};
        int head = 0;
        int tail = 0;
        for (int i = 0; i < cells; ++i)
            wall[i] = owner_[i] == seat_ || trail_[i] == seat_;
        for (int cell : choice.added) wall[cell] = true;
        for (int i = 0; i < cells; ++i) {
            if (!wall[i] && (i % width == 0 || i % width == width - 1 || i / width == 0 || i / width == width - 1)) {
                reached[i] = true;
                queue[tail++] = i;
            }
        }
        while (head < tail) {
            const int cell = queue[head++];
            for (int adjacent : next_[cell]) {
                if (adjacent < 0 || wall[adjacent] || reached[adjacent]) continue;
                reached[adjacent] = true;
                queue[tail++] = adjacent;
            }
        }
        auto after = owner_;
        for (int i = 0; i < cells; ++i)
            if (!reached[i] && value_[i] && fixed_[i] != opponent_) after[i] = seat_;
        return score(after) - score(owner_);
    }

    int score(const std::array<int, cells>& owner) const {
        std::array<int, 2> points{};
        std::array<int, 2> edges{};
        for (int cell = 0; cell < cells; ++cell) {
            const int player = owner[cell];
            if (player < 0) continue;
            points[player] += value_[cell];
            if (fixed_[cell] == player) continue;
            for (int adjacent : next_[cell])
                edges[player] += adjacent < 0 || owner[adjacent] != player;
        }
        return points[seat_] - points[opponent_] - edges[seat_] / 3 + edges[opponent_] / 3;
    }

    int escape(bool outside) const {
        std::array<int, cells> home{};
        home.fill(infinity);
        std::array<int, cells> queue{};
        int head = 0;
        int tail = 0;
        for (int cell = 0; cell < cells; ++cell) {
            if (owner_[cell] != seat_) continue;
            home[cell] = 0;
            queue[tail++] = cell;
        }
        while (head < tail) {
            const int cell = queue[head++];
            for (int adjacent : next_[cell]) {
                if (adjacent < 0 || value_[adjacent] == 0 || trail_[adjacent] == seat_ || home[adjacent] != infinity) continue;
                home[adjacent] = home[cell] + 1;
                queue[tail++] = adjacent;
            }
        }
        int best = std::numeric_limits<int>::min();
        int chosen = facing_;
        for (int d = 0; d < 4; ++d) {
            if (d == (facing_ ^ 1)) continue;
            const auto [first, last] = moves_[position_][d];
            if (last < 0 || trail_[first] == seat_ || (owner_[first] != seat_ && trail_[last] == seat_)) continue;
            int rate = -3 * home[last] + std::min(20, enemyTick_[last]);
            if (trail_[first] == opponent_ || trail_[last] == opponent_) rate += 120;
            if (outside && owner_[first] == seat_) rate += 90;
            if (!outside && inside({first, last})) rate += 60;
            if (rate > best) {
                best = rate;
                chosen = d;
            }
        }
        return chosen;
    }

public:
    explicit Strategy(const bot_sdk::InitState& init)
        : seat_(init.seat), limit_(init.max_turns), opponent_(1 - init.seat) {
        fixed_.fill(-1);
        for (int p = 0; p < 2; ++p) {
            const auto [x, y] = init.map.calib()[p];
            spawn_[p] = index(x, y);
            for (int sy = y - 1; sy <= y + 1; ++sy)
                for (int sx = x - 1; sx <= x + 1; ++sx) fixed_[index(sx, sy)] = p;
        }
        for (int cell = 0; cell < cells; ++cell) {
            const int x = cell % width;
            const int y = cell / width;
            const char tile = init.map.terrain()[y][x];
            value_[cell] = tile == '#' ? 0 : tile == '*' ? 3 : 1;
            for (int d = 0; d < 4; ++d) {
                const int nx = x + dx[d];
                const int ny = y + dy[d];
                next_[cell][d] = nx >= 0 && ny >= 0 && nx < width && ny < width ? index(nx, ny) : -1;
            }
        }
        for (int cell = 0; cell < cells; ++cell) {
            const bool boosted = init.map.move_steps(cell % width, cell / width) == 2;
            for (int d = 0; d < 4; ++d) {
                Move& move = moves_[cell][d];
                const int first = next_[cell][d];
                if (first < 0 || value_[first] == 0) continue;
                move.first = first;
                const int last = boosted ? next_[first][d] : first;
                if (last >= 0 && value_[last]) move.last = last;
            }
        }
    }

    std::string act(const bot_sdk::TurnState& state) {
        const auto& beam = state.beams[seat_];
        if (!beam.alive) return "U";
        position_ = index(beam.x, beam.y);
        facing_ = direction(beam.dir);
        remaining_ = limit_ - state.turn + 1;
        opponentReach(state.beams[opponent_]);
        bool outside = false;
        oldestTick_ = infinity;
        for (int cell = 0; cell < cells; ++cell) {
            owner_[cell] = mark(state.owner[cell / width][cell % width]);
            trail_[cell] = mark(state.contour[cell / width][cell % width]);
            if (trail_[cell] == seat_) {
                outside = true;
                oldestTick_ = std::min(oldestTick_, enemyTick_[cell]);
            }
        }

        std::vector<Candidate> shortlist;
        for (const Launch& launch : launches(outside)) {
            const int d = launch.direction;
            const int sideways = d < 2 ? 2 : 0;
            for (int side : {sideways, sideways + 1}) {
                for (int depth : {1, 3, 5, 8, 12, 18}) {
                    for (int length : {1, 2, 4, 6, 9, 14, 20}) {
                        Candidate plan = simulate(launch, {d, side, d ^ 1}, depth, length, outside);
                        if (plan.duration > 0) shortlist.push_back(std::move(plan));
                    }
                }
            }
        }
        const int checked = std::min<int>(12, shortlist.size());
        std::partial_sort(shortlist.begin(), shortlist.begin() + checked, shortlist.end(),
                          [](const Candidate& a, const Candidate& b) { return a.estimate > b.estimate; });
        double best = 0.0;
        int action = -1;
        for (int i = 0; i < checked; ++i) {
            const Candidate& candidate = shortlist[i];
            const double rate = captureDelta(candidate) / (candidate.duration + 16.0);
            if (rate > best) {
                best = rate;
                action = candidate.action;
            }
        }
        return std::string(1, commands[action >= 0 ? action : escape(outside)]);
    }
};
