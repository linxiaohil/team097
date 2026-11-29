#pragma once

#include "bot_sdk.hpp"
#include <algorithm>
#include <array>
#include <memory>

namespace c25 {

struct Simulator {
    bot_sdk::TurnState state{};

    explicit Simulator(const bot_sdk::InitState& init)
        : board(std::make_shared<Board>(init)), last_turn(init.max_turns) {}

    void reset(const bot_sdk::TurnState& position) {
        state = position;
        trails = {};
        for (const auto& row : state.contour) {
            for (char cell : row) {
                if (cell == '0' || cell == '1') ++trails[cell - '0'];
            }
        }
    }

    bool step(char dir0, char dir1) {
        if (state.turn > last_turn) return false;
        const std::array<char, 2> commands{dir0, dir1};
        std::array<bool, 2> cut{};
        for (int s = 0; s < 2; ++s) {
            auto& b = state.beams[s];
            if (!b.alive) continue;
            int requested = direction(commands[s]);
            if (requested >= 0 && requested != (direction(b.dir) ^ 1)) b.dir = commands[s];
            b.speed = board->steps[index(b)];
        }
        for (int sub = 1; sub <= 2; ++sub) {
            std::array<bool, 2> moving{};
            std::array<int, 2> target{};
            for (int s = 0; s < 2; ++s) {
                const auto& b = state.beams[s];
                if (!b.alive || cut[s] || b.speed < sub) continue;
                target[s] = board->adj[index(b)][direction(b.dir)];
                if (target[s] < 0 || board->tile[target[s]] == '#') cut[s] = true;
                else moving[s] = true;
            }
            if (moving[0] && moving[1] &&
                    (target[0] == target[1] ||
                     (target[0] == index(state.beams[1]) && target[1] == index(state.beams[0])))) {
                for (int s = 0; s < 2; ++s) {
                    if (owner(target[s]) != mark(s)) {
                        cut[s] = true;
                        moving[s] = false;
                    }
                }
            }
            // Scan both original contours before either beam extends its own.
            for (int s = 0; s < 2; ++s) {
                if (!moving[s]) continue;
                auto& b = state.beams[s];
                b.x = target[s] % N;
                b.y = target[s] / N;
                char previous = trail(target[s]);
                if (previous != '.') cut[previous - '0'] = true;
            }
            std::array<bool, 2> close{};
            for (int s = 0; s < 2; ++s) {
                if (!moving[s] || cut[s]) continue;
                if (owner(target[s]) == mark(s)) close[s] = trails[s] > 0;
                else put_trail(target[s], s);
            }
            if (close[0] || close[1]) capture(close);
        }

        for (int s = 0; s < 2; ++s) if (cut[s]) down(s);
        std::array<bool, 2> restart_cut{};
        for (int s = 0; s < 2; ++s) {
            auto& b = state.beams[s];
            if (b.alive || cut[s] || --b.restart_in > 0) continue;
            auto center = board->center[s];
            b = {s, center.x, center.y, s == 0 ? 'U' : 'D', 1, true, 0};
            if (trail(index(b)) == mark(1 - s)) restart_cut[1 - s] = true;
        }
        for (int s = 0; s < 2; ++s) if (restart_cut[s] && state.beams[s].alive) down(s);
        for (int s = 0; s < 2; ++s) {
            const auto& b = state.beams[s];
            if (b.alive && owner(index(b)) != mark(s)) put_trail(index(b), s);
        }
        if (state.score[0] != state.score[1]) ++state.lead_turns[state.score[1] > state.score[0]];
        return ++state.turn <= last_turn;
    }

private:
    static constexpr int N = 41, AREA = N * N;
    using Grid = std::array<unsigned char, AREA>;
    struct Board {
        std::array<char, AREA> tile{}, base{};
        Grid steps{};
        std::array<std::array<int, 4>, AREA> adj{};
        std::array<bot_sdk::Point, 2> center;

        explicit Board(const bot_sdk::InitState& init) : center(init.map.calib()) {
            base.fill('.');
            for (int k = 0; k < AREA; ++k) {
                int x = k % N, y = k / N;
                tile[k] = init.map.terrain()[y][x];
                steps[k] = static_cast<unsigned char>(init.map.move_steps(x, y));
                adj[k] = {y > 0 ? k - N : -1, y + 1 < N ? k + N : -1,
                          x > 0 ? k - 1 : -1, x + 1 < N ? k + 1 : -1};
            }
            for (int s = 0; s < 2; ++s)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        base[(center[s].y + dy) * N + center[s].x + dx] = mark(s);
        }
    };
    std::shared_ptr<const Board> board;
    int last_turn;
    std::array<int, 2> trails{};

    static int direction(char dir) {
        switch (dir) {
            case 'U': return 0;
            case 'D': return 1;
            case 'L': return 2;
            case 'R': return 3;
            default: return -1;
        }
    }
    static int index(const bot_sdk::Beam& b) { return b.y * N + b.x; }
    static char mark(int s) { return static_cast<char>('0' + s); }
    char owner(int k) const { return state.owner[k / N][k % N]; }
    char trail(int k) const { return state.contour[k / N][k % N]; }

    void put_trail(int k, int s) {
        auto& cell = state.contour[k / N][k % N];
        if (cell == mark(s)) return;
        if (cell != '.') --trails[cell - '0'];
        cell = mark(s);
        ++trails[s];
    }
    void clear_trail(int s) {
        if (!trails[s]) return;
        for (auto& row : state.contour) std::replace(row.begin(), row.end(), mark(s), '.');
        trails[s] = 0;
    }
    void down(int s) {
        clear_trail(s);
        auto& b = state.beams[s];
        b.alive = false;
        b.speed = 1;
        b.restart_in = 5;
    }

    void claims(int s, Grid& claimed) const {
        // Friendly territory and contours block the outside flood, including on the edge.
        Grid closed{};
        std::array<int, AREA> queue;
        int head = 0, tail = 0;
        for (int k = 0; k < AREA; ++k) {
            closed[k] = owner(k) == mark(s) || trail(k) == mark(s);
            if (!closed[k] && (k < N || k >= AREA - N || k % N == 0 || k % N == N - 1)) {
                closed[k] = 2;
                queue[tail++] = k;
            }
        }
        while (head < tail) {
            for (int n : board->adj[queue[head++]]) {
                if (n >= 0 && !closed[n]) {
                    closed[n] = 2;
                    queue[tail++] = n;
                }
            }
        }
        for (int k = 0; k < AREA; ++k) {
            if (closed[k] != 2 && owner(k) != mark(s) &&
                    board->base[k] == '.' && board->tile[k] != '#') {
                claimed[k] |= static_cast<unsigned char>(1 << s);
            }
        }
    }
    void capture(const std::array<bool, 2>& close) {
        Grid claimed{};
        for (int s = 0; s < 2; ++s) if (close[s]) claims(s, claimed);
        for (int k = 0; k < AREA; ++k) {
            if (claimed[k] == 1 || claimed[k] == 2)
                state.owner[k / N][k % N] = mark(claimed[k] - 1);
        }
        for (int s = 0; s < 2; ++s) if (close[s]) clear_trail(s);
        std::array<int, 2> edges{};
        state.score = {};
        for (int k = 0; k < AREA; ++k) {
            char side = owner(k);
            if (side == '.') continue;
            int s = side - '0';
            state.score[s] += board->tile[k] == '*' ? 3 : 1;
            if (board->base[k] == side) continue;
            for (int n : board->adj[k]) edges[s] += n < 0 || owner(n) != side;
        }
        for (int s = 0; s < 2; ++s) state.score[s] -= edges[s] / 3;
    }
};

}  // namespace c25
