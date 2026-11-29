#pragma once
#include "bot_sdk.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace route_learning {

inline constexpr int width = 41;
inline constexpr int cells = width * width;
inline constexpr int max_route = 34;
inline constexpr int unreachable = 10000;
inline constexpr std::array<char, 4> commands{{'U', 'D', 'L', 'R'}};
inline constexpr std::array<int, 4> dx{{0, 0, -1, 1}};
inline constexpr std::array<int, 4> dy{{-1, 1, 0, 0}};

inline int heading(char d) {
    for (int i = 0; i < 4; ++i) if (commands[i] == d) return i;
    return 0;
}

inline int distance(int a, int b) {
    return std::abs(a % width - b % width) + std::abs(a / width - b / width);
}

using Features = std::array<float, 24>;
inline constexpr std::array<const char*, 24> feature_names{{
    "score_gap", "remaining_turns", "route_turns", "exposed_ticks", "existing_trail",
    "predicted_score_gain", "captured_cells", "captured_keys", "captured_enemy_cells",
    "opponent_distance", "min_sweep_slack", "new_trail_cells", "boost_turns",
    "crosses_enemy_trail", "closes_trail", "ends_owned", "first_move_collision_fraction",
    "enemy_trail_length", "my_restart", "enemy_restart", "start_in_territory",
    "enemy_home_distance", "minimum_route_enemy_distance", "heuristic_value"
}};

struct Candidate {
    std::string actions;
    Features features{};
    float heuristic = 0;
};

class Planner {
    struct Move {
        int first = -1;
        int last = -1;
        int speed = 1;
    };

    struct Path {
        int cell = -1;
        int dir = 0;
        int turns = 0;
        int boost_turns = 0;
        int closure_tick = 0;
        int start_exposure = 0;
        int attack_tick = 0;
        int length = 0;
        std::array<int, 2 * max_route> trail{};
        std::array<int, 2 * max_route> drawn_tick{};
        std::array<char, max_route> actions{};
    };

    struct ScoredPath {
        Path route;
        float score;
        int slack;
    };

    struct Gain {
        int score = 0;
        int count = 0;
        int keys = 0;
        int enemy = 0;
    };

public:
    explicit Planner(const bot_sdk::InitState& init)
        : seat_(init.seat), foe_(1 - seat_), limit_(init.max_turns) {
        zone_.fill(-1);
        for (int p = 0; p < 2; ++p) {
            auto base = init.map.calib()[p];
            birth_[p] = base.y * width + base.x;
            for (int y = base.y - 1; y <= base.y + 1; ++y)
                for (int x = base.x - 1; x <= base.x + 1; ++x)
                    if (x >= 0 && x < width && y >= 0 && y < width)
                        zone_[y * width + x] = p;
        }
        for (int c = 0; c < cells; ++c) {
            char t = init.map.terrain()[c / width][c % width];
            value_[c] = t == '#' ? 0 : (t == '*' ? 3 : 1);
            speed_[c] = init.map.move_steps(c % width, c / width);
            for (int d = 0; d < 4; ++d) {
                int x = c % width + dx[d], y = c / width + dy[d];
                adjacent_[c][d] = x >= 0 && x < width && y >= 0 && y < width ? y * width + x : -1;
            }
        }
        for (int c = 0; c < cells; ++c) {
            for (int d = 0; d < 4; ++d) {
                auto& move = moves_[c][d];
                move.speed = speed_[c];
                int first = adjacent_[c][d];
                if (first < 0 || !value_[first]) continue;
                move.first = first;
                int last = move.speed == 2 ? adjacent_[first][d] : first;
                if (last >= 0 && value_[last]) {
                    move.last = last;
                }
            }
        }
    }

    void prepare(const bot_sdk::TurnState& state) {
        remaining_ = std::clamp(limit_ - state.turn + 1, 0, max_route);
        total_remaining_ = limit_ - state.turn + 1;
        score_gap_ = state.score[seat_] - state.score[foe_];
        const auto& me = state.beams[seat_];
        const auto& them = state.beams[foe_];
        rest_ = me.restart_in;
        foe_rest_ = them.restart_in;
        me_ = me.alive ? me.y * width + me.x : birth_[seat_];
        them_ = them.alive ? them.y * width + them.x : birth_[foe_];
        dir_ = heading(me.dir);
        foe_dir_ = them.alive ? heading(them.dir) : (foe_ == 0 ? 0 : 1);
        alive_ = me.alive;
        foe_alive_ = them.alive;
        my_trail_.clear();
        foe_trail_ = 0;
        for (int i = 0; i < cells; ++i) {
            char o = state.owner[i / width][i % width];
            char t = state.contour[i / width][i % width];
            owner_[i] = o == '.' ? -1 : o - '0';
            contour_[i] = t == '.' ? -1 : t - '0';
            if (contour_[i] == seat_) my_trail_.push_back(i);
            foe_trail_ += contour_[i] == foe_;
        }
        if (!alive_ || !remaining_) return;
        exact_base_score_ = board_score(owner_);
        sweep_ = enemy_sweep();
        home_ = directed_home();
    }

    std::vector<Candidate> candidates(const bot_sdk::TurnState& state) {
        prepare(state);
        if (!alive_ || !remaining_) return {};
        std::array<std::vector<ScoredPath>, 4> shortlist;
        Path start = initial_path();
        for (int d = 0; d < 4; ++d) {
            Path stem = start;
            for (int initial = 1; initial <= 14 && advance(stem, d); ++initial) {
                if (stem.closure_tick || stem.attack_tick) {
                    remember(shortlist, stem);
                    break;
                }
                for (int side = 0; side < 2; ++side) {
                    const int lateral = (d < 2 ? 2 : 0) + side;
                    Path corner = stem;
                    for (int span = 1; span <= 14 && advance(corner, lateral); ++span) {
                        if (corner.closure_tick || corner.attack_tick) {
                            remember(shortlist, corner);
                            break;
                        }
                        Path returning = corner;
                        for (int leg = 1; leg <= 16 && advance(returning, d ^ 1); ++leg) {
                            if (returning.closure_tick || returning.attack_tick) {
                                remember(shortlist, returning);
                                break;
                            }
                            Path turned = returning;
                            for (int end = 1; end <= 5 && advance(turned, lateral ^ 1); ++end) {
                                if (turned.closure_tick || turned.attack_tick) {
                                    remember(shortlist, turned);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
        std::vector<Candidate> ranked;
        for (const auto& bucket : shortlist)
            for (const auto& item : bucket) ranked.push_back(make_candidate(item.route, item.slack));
        if (ranked.empty() || ranked.front().features[4] > 0) {
            for (int d = 0; d < 4; ++d) {
                Path t = start;
                if (advance(t, d)) ranked.push_back(make_candidate(t, route_slack(t)));
            }
        }
        if (ranked.empty()) return {};
        std::stable_sort(ranked.begin(), ranked.end(), [](const Candidate& a, const Candidate& b) {
            if (a.heuristic != b.heuristic) return a.heuristic > b.heuristic;
            return a.actions < b.actions;
        });

        // Keep distinct tactical decisions, not six near-identical loops.
        std::vector<Candidate> result;
        std::array<bool, 4> used_heading{};
        for (const auto& c : ranked) {
            const int d = heading(c.actions.front());
            if (used_heading[d]) continue;
            used_heading[d] = true;
            result.push_back(c);
        }
        for (const auto& c : ranked) {
            if (result.size() == 6) break;
            if (std::none_of(result.begin(), result.end(), [&](const Candidate& other) {
                if (c.actions == other.actions) return true;
                return c.actions.front() == other.actions.front()
                    && std::abs(static_cast<int>(c.actions.size()) - static_cast<int>(other.actions.size())) <= 2
                    && std::abs(c.features[5] - other.features[5]) < 0.08f;
            })) result.push_back(c);
        }
        return result;
    }

    bool valid_suffix(const std::string& route, std::size_t index) const {
        Path path = initial_path();
        for (; index < route.size(); ++index) {
            if (!advance(path, heading(route[index]))) return false;
        }
        return true;
    }

    char fallback() const {
        if (!alive_) return commands[dir_];
        Path start = initial_path();
        int best_dir = dir_;
        float best_value = -std::numeric_limits<float>::infinity();
        for (int d = 0; d < 4; ++d) {
            Path path = start;
            if (!advance(path, d)) continue;
            float score = fallback_value(path) - 40.0f * collision_fraction(d);
            if (score > best_value) {
                best_value = score;
                best_dir = d;
            }
        }
        return commands[best_dir];
    }

private:
    int seat_;
    int foe_;
    int limit_;
    int remaining_ = 0;
    int total_remaining_ = 0;
    int score_gap_ = 0;
    int rest_ = 0;
    int foe_rest_ = 0;
    int me_ = 0;
    int them_ = 0;
    int dir_ = 0;
    int foe_dir_ = 0;
    int foe_trail_ = 0;
    int exact_base_score_ = 0;
    bool alive_ = false;
    bool foe_alive_ = false;
    std::array<int, 2> birth_{};
    std::array<int, cells> value_{};
    std::array<int, cells> speed_{};
    std::array<int, cells> zone_{};
    std::array<int, cells> owner_{};
    std::array<int, cells> contour_{};
    std::array<int, cells> sweep_{};
    std::array<int, cells * 4> home_{};
    std::array<std::array<int, 4>, cells> adjacent_{};
    std::array<std::array<Move, 4>, cells> moves_{};
    std::vector<int> my_trail_;

    Path initial_path() const {
        Path path;
        path.cell = me_;
        path.dir = dir_;
        return path;
    }

    bool advance(Path& path, int d) const {
        if (d == (path.dir ^ 1) || path.turns >= remaining_ || path.closure_tick || path.attack_tick)
            return false;
        const auto move = moves_[path.cell][d];
        if (move.last < 0) return false;
        const int points[] = {move.first, move.last};
        int new_length = path.length;
        int closure = 0, attack = 0, exposure = path.start_exposure;
        for (int step = 0; step < move.speed; ++step) {
            const int target = points[step];
            const int tick = 2 * path.turns + step + 1;
            if (closure) continue;
            if (contour_[target] == seat_
                || std::find(path.trail.begin(), path.trail.begin() + new_length, target)
                       != path.trail.begin() + new_length) return false;
            if (contour_[target] == foe_) attack = attack ? attack : tick;
            if (owner_[target] != seat_) {
                if (!exposure) exposure = tick;
                path.trail[new_length] = target;
                path.drawn_tick[new_length++] = tick;
            } else if (!my_trail_.empty() || new_length) {
                closure = tick;
            }
        }
        path.length = new_length;
        path.closure_tick = closure;
        path.attack_tick = attack;
        path.start_exposure = exposure;
        path.actions[path.turns++] = commands[d];
        path.boost_turns += move.speed == 2;
        path.cell = move.last;
        path.dir = d;
        return true;
    }

    std::array<int, cells> enemy_sweep() const {
        std::array<int, cells> result{};
        result.fill(unreachable);
        std::array<int, cells * 4> queue{}, arrival{};
        arrival.fill(-1);
        int head = 0, tail = 1;
        const int start = 4 * them_ + foe_dir_;
        queue[0] = start;
        arrival[start] = foe_alive_ ? 0 : 2 * foe_rest_;
        result[them_] = arrival[start];
        while (head < tail) {
            const int state = queue[head++];
            const int tile = state / 4, prev = state % 4, tick = arrival[state];
            if (tick >= 2 * max_route) continue;
            for (int d = 0; d < 4; ++d) {
                if (d == (prev ^ 1)) continue;
                const auto move = moves_[tile][d];
                if (move.first < 0) continue;
                result[move.first] = std::min(result[move.first], tick + 1);
                if (move.last < 0) continue;
                result[move.last] = std::min(result[move.last], tick + move.speed);
                const int next = 4 * move.last + d;
                if (arrival[next] != -1) continue;
                arrival[next] = tick + 2;
                queue[tail++] = next;
            }
        }
        return result;
    }

    std::array<int, cells * 4> directed_home() const {
        std::array<int, cells * 4> costs{}, queue{};
        costs.fill(unreachable);
        int head = 0, tail = 0;
        for (int i = 0; i < cells; ++i) {
            if (owner_[i] != seat_) continue;
            for (int d = 0; d < 4; ++d) {
                const int state = 4 * i + d;
                costs[state] = 0;
                queue[tail++] = state;
            }
        }
        while (head < tail) {
            const int state = queue[head++], cell = state / 4, d = state % 4;
            const int near = adjacent_[cell][d ^ 1];
            if (near < 0) continue;
            const int far = adjacent_[near][d ^ 1];
            for (int pos : {near, far}) {
                if (pos < 0 || !value_[pos]) continue;
                const auto move = moves_[pos][d];
                if (move.last != cell || contour_[move.first] == seat_
                                      || contour_[move.last] == seat_) continue;
                for (int heading = 0; heading < 4; ++heading) {
                    const int prev = 4 * pos + heading;
                    if (heading == (d ^ 1) || costs[prev] < unreachable) continue;
                    costs[prev] = costs[state] + 1;
                    queue[tail++] = prev;
                }
            }
        }
        return costs;
    }

    int route_slack(const Path& p) const {
        const int final = p.closure_tick ? p.closure_tick : 2 * p.turns;
        int slack = 2 * max_route;
        for (int c : my_trail_) slack = std::min(slack, std::max(1, sweep_[c]) - final);
        for (int i = 0; i < p.length; ++i) {
            // An earlier visit is a reachability lower bound, not a predicted enemy move.
            slack = std::min(slack, std::max(p.drawn_tick[i] + 1, sweep_[p.trail[i]]) - final);
        }
        return slack;
    }

    float collision_fraction(int d) const {
        if (!foe_alive_) return 0;
        const auto mine = moves_[me_][d];
        int dangerous = 0;
        for (int other = 0; other < 4; ++other) {
            if (other == (foe_dir_ ^ 1)) continue;
            const auto enemy = moves_[them_][other];
            if (enemy.first < 0) continue;
            if ((mine.first == enemy.first || (mine.first == them_ && enemy.first == me_))
                    && owner_[mine.first] != seat_) {
                ++dangerous;
                continue;
            }
            if (mine.speed == 2 && enemy.speed == 2 && enemy.last >= 0 && mine.last >= 0
                    && (mine.last == enemy.last || (mine.last == enemy.first && enemy.last == mine.first))
                    && owner_[mine.last] != seat_) ++dangerous;
        }
        return dangerous / 3.0f;
    }

    int board_score(const std::array<int, cells>& ownership) const {
        std::array<int, 2> land{}, edges{};
        for (int c = 0; c < cells; ++c) {
            const int p = ownership[c];
            if (p < 0) continue;
            land[p] += value_[c];
            if (zone_[c] == p) continue;
            for (int n : adjacent_[c]) edges[p] += n < 0 || ownership[n] != p;
        }
        return land[seat_] - edges[seat_] / 3 - land[foe_] + edges[foe_] / 3;
    }

    Gain closed_gain(const Path& p) const {
        std::array<bool, cells> blocked{}, outside{};
        std::array<int, cells> queue{};
        for (int c = 0; c < cells; ++c) blocked[c] = owner_[c] == seat_ || contour_[c] == seat_;
        for (int i = 0; i < p.length; ++i) blocked[p.trail[i]] = true;
        int head = 0, tail = 0;
        auto enqueue = [&](int c) {
            if (c < 0 || blocked[c] || outside[c]) return;
            outside[c] = true;
            queue[tail++] = c;
        };
        for (int i = 0; i < width; ++i) {
            enqueue(i);
            enqueue((width - 1) * width + i);
            enqueue(i * width);
            enqueue(i * width + width - 1);
        }
        while (head < tail) for (int n : adjacent_[queue[head++]]) enqueue(n);
        auto claimed = owner_;
        Gain gain;
        for (int c = 0; c < cells; ++c) {
            if (outside[c] || !value_[c] || zone_[c] == foe_ || owner_[c] == seat_) continue;
            ++gain.count;
            gain.keys += value_[c] == 3;
            gain.enemy += owner_[c] == foe_;
            claimed[c] = seat_;
        }
        gain.score = board_score(claimed) - exact_base_score_;
        return gain;
    }

    void remember(std::array<std::vector<ScoredPath>, 4>& shortlist, const Path& p) const {
        const int slack = route_slack(p);
        if (!p.attack_tick && slack < -12) return;
        int travel_now = 0, low_x = me_ % width, high_x = low_x;
        int low_y = me_ / width, high_y = low_y;
        for (int i = 0; i < p.length; ++i) {
            const int c = p.trail[i];
            low_x = std::min(low_x, c % width);
            high_x = std::max(high_x, c % width);
            low_y = std::min(low_y, c / width);
            high_y = std::max(high_y, c / width);
            travel_now += value_[c] * (1 + (owner_[c] == foe_));
        }
        const int square = (high_x - low_x + 1) * (high_y - low_y + 1);
        const float tentative = p.closure_tick ? 0.55f * square + travel_now + my_trail_.size() : 0;
        const float strike = p.attack_tick ? 8.0f + foe_trail_ * 1.3f : 0;
        const float score = (tentative + strike) / (8 + p.turns)
            - 0.15f * std::max(0, -slack);
        auto& bucket = shortlist[heading(p.actions[0])];
        auto duplicate = [&](const ScoredPath& prev) {
            return p.turns == prev.route.turns &&
                std::equal(p.actions.begin(), p.actions.begin() + p.turns, prev.route.actions.begin());
        };
        if (bucket.size() == 10 && score < bucket.back().score) return;
        if (std::any_of(bucket.begin(), bucket.end(), duplicate)) return;
        auto position = std::find_if(bucket.begin(), bucket.end(), [&](const ScoredPath& existing) {
            return existing.score < score;
        });
        bucket.insert(position, {p, score, slack});
        if (bucket.size() > 10) bucket.pop_back();
    }

    float fallback_value(const Path& p) const {
        int away = std::min(25, home_[4 * p.cell + p.dir]);
        if (!my_trail_.empty()) return -0.35f * away;
        int frontier = 0;
        for (int next : adjacent_[p.cell])
            if (next >= 0 && value_[next] && owner_[next] != seat_) frontier += value_[next];
        return 0.16f * frontier - 0.25f * away + 0.045f * distance(me_, them_)
            - 0.045f * distance(p.cell, them_);
    }

    Candidate make_candidate(const Path& p, int slack) const {
        const Gain gain = p.closure_tick ? closed_gain(p) : Gain{};
        const float danger = collision_fraction(heading(p.actions[0]));
        const float strike = p.attack_tick ? 6.0f + 1.5f * foe_trail_ : 0.0f;
        const int endpoint_home = std::min(25, home_[4 * p.cell + p.dir]);
        float rank = (gain.score + strike) / (8 + p.turns) - 0.26f * std::max(0, -slack) - 8.0f * danger;
        if (!p.attack_tick && !p.closure_tick) rank += fallback_value(p);
        if (!p.closure_tick && !my_trail_.empty()) rank -= 2.0f;
        int closest = std::min(distance(me_, them_), distance(p.cell, them_));
        for (int i = 0; i < p.length; ++i) closest = std::min(closest, distance(p.trail[i], them_));
        const int exposed = p.start_exposure || !my_trail_.empty()
            ? (p.closure_tick ? p.closure_tick : 2 * p.turns) -
                (my_trail_.empty() ? p.start_exposure : 0)
            : 0;
        const int foe_home = owner_[them_] == foe_ ? 0 : [&] {
            int best = 80;
            for (int c = 0; c < cells; ++c)
                if (owner_[c] == foe_) best = std::min(best, distance(them_, c));
            return best;
        }();
        return {std::string(p.actions.begin(), p.actions.begin() + p.turns), {{
            std::clamp(score_gap_ / 250.0f, -5.0f, 5.0f), total_remaining_ / 600.0f,
            p.turns / 34.0f, exposed / 68.0f, my_trail_.size() / 50.0f,
            gain.score / 100.0f, gain.count / 100.0f, gain.keys / 20.0f,
            gain.enemy / 100.0f, distance(me_, them_) / 80.0f,
            std::clamp(slack / 30.0f, -2.0f, 2.0f), p.length / 50.0f,
            p.boost_turns / 10.0f, float(p.attack_tick != 0), float(p.closure_tick != 0),
            float(owner_[p.cell] == seat_ || (p.closure_tick && endpoint_home <= 1)), danger,
            foe_trail_ / 50.0f, rest_ / 5.0f, foe_rest_ / 5.0f,
            float(owner_[me_] == seat_), foe_home / 80.0f, closest / 80.0f, rank
        }}, rank};
    }
};

}  // namespace route_learning
