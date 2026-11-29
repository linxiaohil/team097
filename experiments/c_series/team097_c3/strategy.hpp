#pragma once
#include "bot_sdk.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>
#ifdef DEBUG
#include <iostream>
#endif
// ---------------- tunables ----------------
#ifndef DBG_T0
#define DBG_T0 1
#endif
#ifndef DBG_T1
#define DBG_T1 40
#endif
#ifndef P_MARGIN
#define P_MARGIN 0
#endif
#ifndef P_C0
#define P_C0 38.0
#endif
#ifndef P_KB
#define P_KB 6.0
#endif
#ifndef P_KW
#define P_KW 1.5
#endif
#ifndef P_BUDGET_MS
#define P_BUDGET_MS 6.0
#endif
#ifndef P_RAND_ITERS
#define P_RAND_ITERS 1350
#endif
#ifndef P_RAND_MS
#define P_RAND_MS 18.0
#endif
#ifndef P_TOPK
#define P_TOPK 1000
#endif
#ifndef P_GRAPH_MS
#define P_GRAPH_MS 11.5
#endif
namespace strat_detail {
inline constexpr int DX[4] = {0, 0, -1, 1};
inline constexpr int DY[4] = {-1, 1, 0, 0};
inline constexpr char DC[4] = {'U', 'D', 'L', 'R'};
inline int dirIndex(char c) {
       switch (c) {
           case 'U': return 0;
           case 'D': return 1;
           case 'L': return 2;
           case 'R': return 3;
       }
       return 0;
}
inline std::uint64_t hfillFwd(std::uint64_t seed, std::uint64_t freeMask) {
       std::uint64_t g = seed, p = freeMask;
       g |= p & (g << 1); p &= p << 1;
       g |= p & (g << 2); p &= p << 2;
       g |= p & (g << 4); p &= p << 4;
       g |= p & (g << 8); p &= p << 8;
       g |= p & (g << 16); p &= p << 16;
       g |= p & (g << 32);
       return g;
}
inline std::uint64_t hfillRev(std::uint64_t seed, std::uint64_t freeMask) {
       std::uint64_t g = seed, p = freeMask;
       g |= p & (g >> 1); p &= p >> 1;
       g |= p & (g >> 2); p &= p >> 2;
       g |= p & (g >> 4); p &= p >> 4;
       g |= p & (g >> 8); p &= p >> 8;
       g |= p & (g >> 16); p &= p >> 16;
       g |= p & (g >> 32);
       return g;
}
inline int ctz64(std::uint64_t v) {
#if defined(_MSC_VER)
       unsigned long index;
       _BitScanForward64(&index, v);
       return static_cast<int>(index);
#else
       return __builtin_ctzll(v);
#endif
}
}  // namespace strat_detail
class Strategy {
public:
       explicit Strategy(const bot_sdk::InitState& init) {
           base_.fill(-1);
           W_ = init.map.size();
           H_ = W_;
           tileCount_ = W_ * H_;
           seat_ = init.seat;
           opp_ = 1 - seat_;
           maxTurns_ = init.max_turns;
           const auto& terrain = init.map.terrain();
           for (int y = 0; y < H_; ++y) {
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   char c = terrain[y][x];
                   terr_[k] = (c == '#') ? T_WALL : ((c == '*') ? T_KEY : T_FREE);
               }
           }
           for (const auto& zone : init.map.boost_zones()) {
               for (const auto& p : zone.cells) {
                   if (inb(p.x, p.y)) boost_[p.y * W_ + p.x] = true;
               }
           }
           const auto& calib = init.map.calib();
           for (int s = 0; s < 2; ++s) {
               calibX_[s] = calib[s].x;
               calibY_[s] = calib[s].y;
               for (int y = calib[s].y - 1; y <= calib[s].y + 1; ++y) {
                   for (int x = calib[s].x - 1; x <= calib[s].x + 1; ++x) {
                       if (inb(x, y)) base_[y * W_ + x] = s;
                   }
               }
           }
           rowFull_ = (W_ >= 64) ? ~0ULL : ((1ULL << W_) - 1);
           edgeMask_ = 1ULL | (1ULL << (W_ - 1));
           visitStamp_ = 0;
           markStamp_ = 0;
           myTrail_.reserve(tileCount_);
           for (int k = 0; k < tileCount_; ++k) {
               for (int d = 0; d < 4; ++d) {
                   const int dx = strat_detail::DX[d], dy = strat_detail::DY[d];
                   const int x = k % W_ + dx, y = k / W_ + dy;
                   auto& move = moves_[k][d];
                   if (!inb(x, y) || terr_[idx(x, y)] == T_WALL) continue;
                   move.first = idx(x, y);
                   if (!boost_[k]) move.last = move.first;
                   else if (inb(x + dx, y + dy) && terr_[idx(x + dx, y + dy)] != T_WALL)
                       move.last = idx(x + dx, y + dy);
               }
           }
       }
       std::string act(const bot_sdk::TurnState& state) {
           t0_ = std::chrono::steady_clock::now();
           readState(state);
           int d;
           if (!meAlive_) {
               planNl_ = 0;
               committed_ = INF;
               d = meDir_;
           } else {
               d = decide();
           }
           return std::string(1, strat_detail::DC[d]);
       }
private:
       // ================= constants =================
       static constexpr int MAXC = 41 * 41;
       static constexpr int MAXP = 42 * 42;
       static constexpr int MAXL = 300;
       static constexpr int GraphDepth = 28;
       static constexpr int GraphWidth = 42;
       static constexpr int INF = 1000000000;
       static constexpr int T_FREE = 0;
       static constexpr int T_WALL = 1;
       static constexpr int T_KEY = 2;
       struct Leg {
           int d;
           int len;  // <0: until capture
       };
       struct Sim {
           int n;
           int L;
           int turns;
           bool cap;
           int cells[MAXL];
           int nt;
           int tcells[MAXL];
           int minx, maxx, miny, maxy;
       };
       struct Cand {
           double est;
           Leg legs[6];
           int nl;
       };
       struct GraphPath {
           std::array<Leg, 6> legs{};
           std::array<int, 2 * GraphDepth> trail{};
           int cell = 0, heading = 0, legCount = 0, trailSize = 0;
           int minx = 0, maxx = 0, miny = 0, maxy = 0;
           int deadline = INF;
           double trailValue = 0, rank = 0;
       };
       // ================= static map =================
       int W_ = 0, H_ = 0, tileCount_ = 0;
       int seat_ = 0, opp_ = 1;
       int maxTurns_ = 600;
       int calibX_[2]{}, calibY_[2]{};
       std::array<int, MAXC> base_{}, terr_{};
       std::array<bool, MAXC> boost_{};
       std::uint64_t rowFull_ = 0, edgeMask_ = 0;
       // ================= per-turn state =================
       int turnNo_ = 0;
       std::array<int, MAXC> own_{}, trl_{};
       int meX_ = 0, meY_ = 0, meDir_ = 0;
       bool meAlive_ = false;
       int opX_ = 0, opY_ = 0, opDir_ = 0;
       bool opAlive_ = false;
       int opRestart_ = 0;
       int meTl_ = 0, opTl_ = 0;
       std::vector<int> myTrail_;
       // ================= derived per turn =================
       std::array<int, MAXC> de_{};        // opponent rounds to reach each cell
       struct Move { int first = -1, last = -1; };
       struct RouteNode { int cell, heading, turns, firstDir, deadline; };
       std::array<std::array<Move, 4>, MAXC> moves_{};
       std::array<RouteNode, MAXC * 4> routes_{};
       std::array<int, MAXC> hd_{};       // distance to my territory in cells
       std::array<int, 4 * MAXC> graphHome_{};
       std::array<int, MAXC> raidDist_{}; // map distance to capturable enemy land
       std::array<int, MAXP> ps_{};
       std::array<std::uint64_t, 48> rOwn_{}, rTrl_{};
       std::array<int, MAXC> visit_{};
       std::array<int, MAXC> mark_{};
       std::array<int, MAXC> added_{};
       int visitStamp_ = 0;
       int markStamp_ = 0;
       int enemyHomeTick_ = INF;
       int invadedTrailValue_ = 0;
       int scoreLead_ = 0;
       bool raiding_ = false;
       std::array<int, MAXC> lostUntil_{};
       double recentLoss_ = 0.0;
       double raidWeight_ = 9.0;
       int minDe_ = INF;
       double constGain_ = 0;
       std::array<int, MAXC> qbuf_{};
       // ================= plan =================
       Leg planLegs_[6]{};
       int planNl_ = 0;
       int planX0_ = 0, planY0_ = 0;
       int committed_ = INF;
       std::chrono::steady_clock::time_point t0_{};
       double elapsedMs() const {
           return std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - t0_).count();
       }
       // ================= helpers =================
       bool inb(int x, int y) const { return x >= 0 && y >= 0 && x < W_ && y < H_; }
       int idx(int x, int y) const { return y * W_ + x; }
       bool inMyCalib(int x, int y) const {
           return std::abs(x - calibX_[seat_]) <= 1 && std::abs(y - calibY_[seat_]) <= 1;
       }
       int moveSteps(int x, int y) const { return boost_[y * W_ + x] ? 2 : 1; }
       void readState(const bot_sdk::TurnState& st) {
           turnNo_ = st.turn;
           scoreLead_ = st.score[seat_] - st.score[opp_];
           int lostValue = 0;
           int enemyLand = 0;
           for (int y = 0; y < H_; ++y) {
               const std::string& orow = st.owner[y];
               const std::string& crow = st.contour[y];
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   char o = orow[x];
                   const int previous = own_[k];
                   own_[k] = (o == '.') ? -1 : o - '0';
                   if (base_[k] < 0 && own_[k] == opp_) {
                       ++enemyLand;
                       if (turnNo_ > 1 && previous == seat_) {
                           lostUntil_[k] = turnNo_ + 36;
                           lostValue += terr_[k] == T_KEY ? 3 : 1;
                       }
                   }
                   char c = crow[x];
                   trl_[k] = (c == '.') ? -1 : c - '0';
               }
           }
           recentLoss_ = 0.97 * recentLoss_ + lostValue;
           raiding_ = turnNo_ > 24 || lostValue >= 12;
           // Prefer building toward the frontier until there is enough enemy
           // land to contest. A recent loss temporarily makes recovery pay more.
           raidWeight_ = (enemyLand >= 24 ? 9.0 : 5.0) +
                         std::clamp(recentLoss_ / 18.0, 0.0, 4.0) +
                         std::clamp(-scoreLead_ / 180.0, -2.0, 2.0);
           const auto& me = st.beams[seat_];
           const auto& op = st.beams[opp_];
           meX_ = me.x; meY_ = me.y; meDir_ = strat_detail::dirIndex(me.dir); meAlive_ = me.alive;
           opX_ = op.x; opY_ = op.y; opDir_ = strat_detail::dirIndex(op.dir); opAlive_ = op.alive;
           opRestart_ = op.restart_in;
           meTl_ = 0; opTl_ = 0; invadedTrailValue_ = 0;
           myTrail_.clear();
           for (int k = 0; k < tileCount_; ++k) {
               if (trl_[k] == seat_) { ++meTl_; myTrail_.push_back(k); }
               else if (trl_[k] == opp_) {
                   ++opTl_;
                   if (own_[k] == seat_ && base_[k] < 0)
                       invadedTrailValue_ += terr_[k] == T_KEY ? 3 : 1;
               }
           }
       }
       void buildRows() {
           for (int y = 0; y < H_; ++y) {
               std::uint64_t o = 0, t = 0;
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   if (own_[k] == seat_) o |= 1ULL << x;
                   if (trl_[k] == seat_) t |= 1ULL << x;
               }
               rOwn_[y] = o;
               rTrl_[y] = t;
           }
           constGain_ = 0;
           for (int k : myTrail_) constGain_ += cellVal(k);
       }
       double cellVal(int k) const {
           if (base_[k] >= 0 || terr_[k] == T_WALL) return 0;
           if (own_[k] == seat_) return 0;
           const double face = terr_[k] == T_KEY ? 3.0 : 1.0;
           if (!raiding_) return face;
           if (own_[k] == opp_) {
               const double recovery = lostUntil_[k] > turnNo_ ? 2.0 : 0.0;
               return (raidWeight_ + recovery) * face;
           }
           // Own a corridor near the opposing frontier so later raids have
           // somewhere to open and close.
           return face * (0.8 + 2.4 / (1.0 + 0.18 * raidDist_[k]));
       }
       void buildRaidDist() {
           raidDist_.fill(INF);
           int head = 0, tail = 0;
           for (int k = 0; k < tileCount_; ++k) {
               if (own_[k] == opp_ && base_[k] < 0) {
                   raidDist_[k] = 0;
                   qbuf_[tail++] = k;
               }
           }
           if (tail == 0) {
               const int spawn = idx(calibX_[opp_], calibY_[opp_]);
               raidDist_[spawn] = 0;
               qbuf_[tail++] = spawn;
           }
           while (head < tail) {
               const int k = qbuf_[head++];
               for (const Move& move : moves_[k]) {
                   const int n = move.first;
                   if (n < 0 || raidDist_[n] != INF) continue;
                   raidDist_[n] = raidDist_[k] + 1;
                   qbuf_[tail++] = n;
               }
           }
       }
       // A graph edge is one whole command. A beam can sweep an intermediate
       // cell even when its second step hits a wall. Only landings enter the queue.
       void buildEnemyReach() {
           const int start = opAlive_ ? idx(opX_, opY_) : idx(calibX_[opp_], calibY_[opp_]);
           const int heading = opAlive_ ? opDir_ : opp_;
           const int delay = opAlive_ ? 0 : opRestart_;
           std::array<bool, MAXC * 4> seen{};
           std::fill(de_.begin(), de_.end(), INF);
           de_[start] = delay;
           enemyHomeTick_ = own_[start] == opp_ ? 2 * delay : INF;
           int head = 0, tail = 1;
           routes_[0] = {start, heading, delay, -1, 0};
           seen[4 * start + heading] = true;
           while (head < tail) {
               const auto node = routes_[head++];
               const int turn = node.turns + 1, tick = 2 * turn - 1;
               for (int d = 0; d < 4; ++d) {
                   if (d == (node.heading ^ 1)) continue;
                   const auto move = moves_[node.cell][d];
                   if (move.first < 0 || (trl_[move.first] == opp_ && tick <= enemyHomeTick_)) continue;
                   de_[move.first] = std::min(de_[move.first], turn);
                   if (own_[move.first] == opp_) enemyHomeTick_ = std::min(enemyHomeTick_, tick);
                   if (move.last < 0) continue;
                   if (move.last != move.first) {
                       if (trl_[move.last] == opp_ && tick + 1 <= enemyHomeTick_) continue;
                       de_[move.last] = std::min(de_[move.last], turn);
                       if (own_[move.last] == opp_) enemyHomeTick_ = std::min(enemyHomeTick_, tick + 1);
                   }
                   int state = 4 * move.last + d;
                   if (seen[state]) continue;
                   seen[state] = true;
                   routes_[tail++] = {move.last, d, turn, -1, 0};
               }
           }
       }
       void buildHomeDist() {
           int qh = 0, qt = 0;
           for (int k = 0; k < tileCount_; ++k) {
               hd_[k] = INF;
               if (own_[k] == seat_) { hd_[k] = 0; qbuf_[qt++] = k; }
           }
           while (qh < qt) {
               int k = qbuf_[qh++];
               int x = k % W_, y = k / W_;
               for (int d = 0; d < 4; ++d) {
                   int nx = x + strat_detail::DX[d], ny = y + strat_detail::DY[d];
                   if (!inb(nx, ny)) continue;
                   int nk = ny * W_ + nx;
                   if (terr_[nk] == T_WALL || trl_[nk] == seat_ || hd_[nk] != INF) continue;
                   hd_[nk] = hd_[k] + 1;
                   qbuf_[qt++] = nk;
               }
           }
       }
       // Search for a cut before the opponent can close. Remember when the
       // earliest exposed cell on this route can be reached by the opponent.
       int intercept(int remaining, int& arrival, bool patrol = false) {
           if (!opAlive_ || opTl_ == 0) return -1;
           const int deadline = enemyHomeTick_ + (patrol ? 8 : 0);
           const int horizon = std::min({remaining, (deadline + 1) / 2, minDe_ - 1});
           if (horizon < 1) return -1;
           std::array<bool, MAXC * 4> seen{};
           const int start = idx(meX_, meY_);
           int head = 0, tail = 1;
           routes_[0] = {start, meDir_, 0, -1, horizon};
           seen[4 * start + meDir_] = true;
           while (head < tail) {
               const auto node = routes_[head++];
               const int t = node.turns + 1;
               if (t > node.deadline) continue;
               for (int d = 0; d < 4; ++d) {
                   if (d == (node.heading ^ 1)) continue;
                   const auto move = moves_[node.cell][d];
                   if (move.last < 0 || trl_[move.first] == seat_ || trl_[move.last] == seat_) continue;
                   // A speculative approach must stay on friendly ground for the whole turn.
                   if (patrol && (own_[move.first] != seat_ || own_[move.last] != seat_)) continue;
                   const int first = node.turns == 0 ? d : node.firstDir;
                   int safeUntil = node.deadline;
                   for (int step = 0; step < (move.first == move.last ? 1 : 2); ++step) {
                       const int cell = step == 0 ? move.first : move.last;
                       if (trl_[cell] == opp_ && 2 * t - 1 + step <= deadline) {
                           arrival = t;
                           return first;
                       }
                       if (own_[cell] != seat_) safeUntil = std::min(safeUntil, de_[cell] - 1);
                       if (safeUntil < t) break;
                   }
                   int state = 4 * move.last + d;
                   if (t >= safeUntil || seen[state]) continue;
                   seen[state] = true;
                   routes_[tail++] = {move.last, d, t, first, safeUntil};
               }
           }
           return -1;
       }
       bool simulate(const Leg* legs, int nl, Sim& s, int start = -1, int heading = -1) {
           ++visitStamp_;
           int x = start < 0 ? meX_ : start % W_, y = start < 0 ? meY_ : start / W_;
           if (heading < 0) heading = meDir_;
           bool hasTrail = meTl_ > 0;
           s.n = 0; s.nt = 0; s.turns = 0; s.cap = false;
           s.minx = s.maxx = x; s.miny = s.maxy = y;
           bool first = true;
           for (int li = 0; li < nl; ++li) {
               int d = legs[li].d;
               int len = legs[li].len;
               int walked = 0;
               while (len < 0 || walked < len) {
                   if (s.n >= MAXL) return false;
                   int steps = moveSteps(x, y);
                   for (int st = 0; st < steps; ++st) {
                       if (first) {
                           if (d == (heading ^ 1)) return false;
                           first = false;
                       }
                       x += strat_detail::DX[d]; y += strat_detail::DY[d];
                       if (!inb(x, y)) return false;
                       int k = y * W_ + x;
                       if (terr_[k] == T_WALL || trl_[k] == seat_) return false;
                       if (visit_[k] == visitStamp_) return false;
                       if (s.n >= MAXL) return false;
                       s.cells[s.n++] = k;
                       ++walked;
                       if (x < s.minx) s.minx = x;
                       if (x > s.maxx) s.maxx = x;
                       if (y < s.miny) s.miny = y;
                       if (y > s.maxy) s.maxy = y;
                       if (own_[k] == seat_) {
                           if (hasTrail) {
                               if (st + 1 < steps) {
                                   int nx = x + strat_detail::DX[d], ny = y + strat_detail::DY[d];
                                   if (!inb(nx, ny) || terr_[idx(nx, ny)] == T_WALL) return false;
                               }
                               s.cap = true;
                               ++s.turns;
                               s.L = s.n;
                               return true;
                           }
                       } else {
                           visit_[k] = visitStamp_;
                           s.tcells[s.nt++] = k;
                           hasTrail = true;
                       }
                   }
                   ++s.turns;
               }
           }
           s.L = s.n;
           return false;
       }
       // Extend a short outbound path with legal turns towards the nearest
       // territory, avoiding both the existing contour and this path's prefix.
       bool completeLoop(const Leg* prefix, int prefixSize, int horizon, Leg* route, int& count,
                         int start = -1, int heading = -1) {
           int cell = start < 0 ? idx(meX_, meY_) : start, leg = 0, walked = 0;
           if (heading < 0) heading = meDir_;
           bool outside = meTl_ > 0;
           count = 0;
           ++visitStamp_;
           for (int t = 0; t < std::min(horizon, 80); ++t) {
               const bool outbound = leg < prefixSize;
               if (!outbound && !outside) return false;
               int best = -1, bestCost = INF;
               for (int d = 0; d < 4; ++d) {
                   if (d == (heading ^ 1) || (outbound && d != prefix[leg].d)) continue;
                   const auto move = moves_[cell][d];
                   if (move.last < 0 || trl_[move.first] == seat_ || visit_[move.first] == visitStamp_) continue;
                   const bool closesFirst = outside && own_[move.first] == seat_;
                   if (!closesFirst && (trl_[move.last] == seat_ || visit_[move.last] == visitStamp_)) continue;
                   const int home = closesFirst ? 0 : hd_[move.last];
                   const int cost = 24 * std::min(1000, home) - std::min(12, de_[move.last]) + (heading != d);
                   if (cost < bestCost) { bestCost = cost; best = d; }
               }
               if (best < 0) return false;
               if (count == 0 || route[count - 1].d != best) {
                   if (count == 6) return false;
                   route[count++] = {best, 0};
               }
               const auto move = moves_[cell][best];
               const int steps = move.first == move.last ? 1 : 2;
               for (int n = 0; n < steps; ++n) {
                   const int next = n == 0 ? move.first : move.last;
                   if (own_[next] == seat_) {
                       if (outside) { route[count - 1].len = -1; return true; }
                   } else {
                       visit_[next] = visitStamp_;
                       outside = true;
                   }
               }
               route[count - 1].len += steps;
               if (outbound) {
                   walked += steps;
                   if (walked >= prefix[leg].len) { ++leg; walked = 0; }
               }
               cell = move.last;
               heading = best;
           }
           return false;
       }
       bool pathSafe(const Sim& s, int approach = 0) const {
           int L = approach + s.turns + P_MARGIN;
           if (meTl_ > 0 && minDe_ <= L) return false;
           for (int i = 0; i < s.nt; ++i) {
               if (de_[s.tcells[i]] <= L) return false;
           }
           return true;
       }

       // Reverse command distances account for forbidden U-turns and boosts.
       // The queue uses the current trail as an obstacle; future trail cells
       // are checked separately for each branch of the forward search.
       void buildGraphHome() {
           graphHome_.fill(INF);
           int head = 0, tail = 0;
           for (int cell = 0; cell < tileCount_; ++cell) {
               if (own_[cell] == seat_ || terr_[cell] == T_WALL) continue;
               for (int d = 0; d < 4; ++d) {
                   const auto move = moves_[cell][d];
                   if (move.last < 0 || trl_[move.first] == seat_) continue;
                   const bool closes = own_[move.first] == seat_ ||
                       (own_[move.last] == seat_ && trl_[move.last] != seat_);
                   if (!closes) continue;
                   for (int heading = 0; heading < 4; ++heading) {
                       if (heading == (d ^ 1)) continue;
                       const int state = 4 * cell + heading;
                       if (graphHome_[state] != INF) continue;
                       graphHome_[state] = 1;
                       routes_[tail++] = {cell, heading, 1, -1, 0};
                   }
               }
           }
           while (head < tail) {
               const auto node = routes_[head++];
               if (trl_[node.cell] == seat_) continue;
               for (int length = 1; length <= 2; ++length) {
                   const int x = node.cell % W_ - length * strat_detail::DX[node.heading];
                   const int y = node.cell / W_ - length * strat_detail::DY[node.heading];
                   if (!inb(x, y)) continue;
                   const int cell = idx(x, y);
                   if (terr_[cell] == T_WALL || own_[cell] == seat_) continue;
                   const auto move = moves_[cell][node.heading];
                   if (move.last != node.cell || trl_[move.first] == seat_) continue;
                   for (int heading = 0; heading < 4; ++heading) {
                       if (heading == (node.heading ^ 1)) continue;
                       const int state = 4 * cell + heading;
                       if (graphHome_[state] != INF) continue;
                       graphHome_[state] = node.turns + 1;
                       routes_[tail++] = {cell, heading, node.turns + 1, -1, 0};
                   }
               }
           }
       }

       double graphArea(const GraphPath& path) const {
           const int left = path.minx, right = path.maxx + 1;
           const int top = path.miny, bottom = path.maxy + 1;
           const int stride = W_ + 1;
           return 0.25 * (ps_[bottom * stride + right] - ps_[top * stride + right] -
                          ps_[bottom * stride + left] + ps_[top * stride + left]);
       }

       void searchGraphLoops(int limit, double& bestRate, int& bestDir, Leg* bestLegs, int& bestNl) {
           const double startMs = elapsedMs();
           if (startMs >= P_GRAPH_MS || limit < 1) return;
           const double stopMs = std::min(P_GRAPH_MS, startMs + 2.0);
           buildGraphHome();
           GraphPath start;
           start.cell = idx(meX_, meY_);
           start.heading = meDir_;
           start.minx = start.maxx = meX_;
           start.miny = start.maxy = meY_;
           start.deadline = std::min(limit, minDe_ - P_MARGIN - 1);
           start.trailValue = constGain_;
           for (int k : myTrail_) {
               start.minx = std::min(start.minx, k % W_);
               start.maxx = std::max(start.maxx, k % W_);
               start.miny = std::min(start.miny, k / W_);
               start.maxy = std::max(start.maxy, k / W_);
           }
           std::vector<GraphPath> beam{start}, next, closed;
           beam.reserve(GraphWidth);
           next.reserve(3 * GraphWidth);
           closed.reserve(3 * GraphWidth);
           const auto higherRank = [](const GraphPath& a, const GraphPath& b) { return a.rank > b.rank; };
           for (int turn = 1; turn <= std::min(limit, GraphDepth) && elapsedMs() < stopMs; ++turn) {
               next.clear();
               closed.clear();
               for (const auto& path : beam) {
                   for (int d = 0; d < 4; ++d) {
                       if (d == (path.heading ^ 1)) continue;
                       const auto move = moves_[path.cell][d];
                       if (move.last < 0) continue;
                       GraphPath child = path;
                       if (child.legCount == 0 || d != child.heading) {
                           if (child.legCount == static_cast<int>(child.legs.size())) continue;
                           child.legs[child.legCount++] = {d, 0};
                       }
                       auto& leg = child.legs[child.legCount - 1];
                       const int steps = move.first == move.last ? 1 : 2;
                       bool closes = false, legal = true;
                       for (int step = 0; step < steps; ++step) {
                           const int k = step == 0 ? move.first : move.last;
                           if (trl_[k] == seat_ || std::find(child.trail.begin(), child.trail.begin() + child.trailSize, k) !=
                               child.trail.begin() + child.trailSize) {
                               legal = false;
                               break;
                           }
                           ++leg.len;
                           if (own_[k] == seat_) {
                               closes = meTl_ > 0 || child.trailSize > 0;
                               if (closes) break;
                               continue;
                           }
                           child.trail[child.trailSize++] = k;
                           child.trailValue += cellVal(k);
                           child.deadline = std::min(child.deadline, de_[k] - P_MARGIN - 1);
                           child.minx = std::min(child.minx, k % W_);
                           child.maxx = std::max(child.maxx, k % W_);
                           child.miny = std::min(child.miny, k / W_);
                           child.maxy = std::max(child.maxy, k / W_);
                       }
                       if (!legal || child.deadline < turn) continue;
                       const double area = graphArea(child);
                       if (closes) {
                           leg.len = -1;
                           child.rank = child.trailValue + area;
                           closed.push_back(child);
                           continue;
                       }
                       const bool preparingLaunch = meTl_ == 0 && child.trailSize == 0;
                       if (preparingLaunch && turn >= 3) continue;
                       const int back = preparingLaunch ? 0 : graphHome_[4 * move.last + d];
                       if (back > std::min(child.deadline, GraphDepth) - turn) continue;
                       child.cell = move.last;
                       child.heading = d;
                       child.rank = (child.trailValue + 0.6 * area) / (P_C0 + turn + back) +
                           0.015 * std::min(12, child.deadline - turn - back);
                       next.push_back(child);
                   }
               }
               const auto shortlist = closed.begin() + std::min<std::size_t>(8, closed.size());
               std::partial_sort(closed.begin(), shortlist, closed.end(), higherRank);
               for (auto it = closed.begin(); it != shortlist; ++it) {
                   Sim s;
                   if (!simulate(it->legs.data(), it->legCount, s) || !pathSafe(s)) continue;
                   const double rate = exactGain(s) / (P_C0 + s.turns);
                   if (rate <= bestRate) continue;
                   bestRate = rate;
                   bestDir = it->legs[0].d;
                   bestNl = it->legCount;
                   std::copy_n(it->legs.begin(), bestNl, bestLegs);
               }
               std::sort(next.begin(), next.end(), higherRank);
               std::array<unsigned char, 4 * MAXC> cluster{};
               beam.clear();
               for (const auto& path : next) {
                   const int block = (path.cell / W_ / 3) * W_ + (path.cell % W_ / 3);
                   const int bucket = 4 * block + path.heading;
                   if (cluster[bucket] >= 2) continue;
                   ++cluster[bucket];
                   beam.push_back(path);
                   if (beam.size() == GraphWidth) break;
               }
               if (beam.empty()) break;
           }
       }
       // Price the entire trip from the current head, including all commands
       // needed to reach another launch point inside friendly territory.
       int chooseLaunch(int remaining, double& bestRate) {
           struct Launch { int cell, heading, out, distance, first, priority; };
           static constexpr int depth = 20;
           std::vector<Launch> exits;
           std::array<bool, MAXC * 4> seen{}, exitSeen{};
           const int start = idx(meX_, meY_);
           routes_[0] = {start, meDir_, 0, -1, 0};
           seen[4 * start + meDir_] = true;
           int head = 0, tail = 1;
           while (head < tail) {
               const auto node = routes_[head++];
               for (int d = 0; d < 4; ++d) {
                   if (d == (node.heading ^ 1)) continue;
                   const auto m = moves_[node.cell][d];
                   if (m.last < 0) continue;
                   if (own_[m.first] == seat_ && own_[m.last] == seat_) {
                       const int state = 4 * m.last + d;
                       if (!seen[state] && node.turns < depth) {
                           seen[state] = true;
                           routes_[tail++] = {m.last, d, node.turns + 1, node.turns ? node.firstDir : d, 0};
                       }
                       continue;
                   }
                   const int edge = 4 * node.cell + d;
                   if (node.cell == start || exitSeen[edge] || node.turns + 3 > remaining) continue;
                   exitSeen[edge] = true;
                   const int slack = de_[m.first] - node.turns;
                   if (slack <= 2) continue;
                   int value = std::min(36, slack) - node.turns;
                   int ahead = node.cell;
                   for (int i = 0; i < 8; ++i) {
                       ahead = moves_[ahead][d].first;
                       if (ahead < 0 || own_[ahead] == seat_) break;
                       value += int(2 * cellVal(ahead));
                   }
                   exits.push_back({node.cell, node.heading, d, node.turns, node.firstDir, value});
               }
           }
           std::stable_sort(exits.begin(), exits.end(), [](const Launch& a, const Launch& b) {
               return a.priority > b.priority;
           });
           // Evaluate spatially distinct exits before refining neighbouring ones.
           // A narrow uncovered edge can otherwise occupy the entire shortlist.
           std::vector<Launch> picked;
           for (const auto& e : exits) {
               bool nearby = false;
               for (const auto& p : picked) {
                   if (e.out == p.out && std::abs(e.cell % W_ - p.cell % W_) +
                       std::abs(e.cell / W_ - p.cell / W_) < 4) { nearby = true; break; }
               }
               if (nearby) continue;
               picked.push_back(e);
               if (picked.size() >= 12) break;
           }
           int approachDir = -1;
           for (const auto& e : picked) {
               if (elapsedMs() >= 12.0) break;
               for (int a : {2, 4, 7, 11, 16}) {
                   for (int b : {2, 5, 9, 15}) {
                       for (int side : {0, 1}) {
                           const Leg prefix[2] = {{e.out, a}, {(e.out < 2 ? 2 : 0) + side, b}};
                           Leg route[6];
                           int count;
                           Sim s;
                           if (!completeLoop(prefix, 2, remaining - e.distance, route, count, e.cell, e.heading) ||
                               !simulate(route, count, s, e.cell, e.heading) || !pathSafe(s, e.distance)) continue;
                           double rate = exactGain(s) / (P_C0 + s.turns + e.distance) * 0.94;
                           if (rate > bestRate) { bestRate = rate; approachDir = e.first; }
                       }
                   }
               }
           }
           return approachDir;
       }
       double estGain(const Sim& s) const {
           int x0 = s.minx, x1 = s.maxx, y0 = s.miny, y1 = s.maxy;
           int W1 = W_ + 1;
           return (ps_[(y1 + 1) * W1 + x1 + 1] - ps_[y0 * W1 + x1 + 1]
                 - ps_[(y1 + 1) * W1 + x0] + ps_[y0 * W1 + x0]) * 0.25;
       }
       bool consumePlan(const Leg* legs, int nl, int tx, int ty, Leg* out, int& outNl) const {
           int x = planX0_, y = planY0_;
           for (int li = 0; li < nl; ++li) {
               int d = legs[li].d;
               int len = legs[li].len;
               int walked = 0;
               while (len < 0 || walked < len) {
                   int steps = moveSteps(x, y);
                   for (int st = 0; st < steps; ++st) {
                       x += strat_detail::DX[d]; y += strat_detail::DY[d];
                       ++walked;
                       if (!inb(x, y)) return false;
                       if (x == tx && y == ty) {
                           int remLen = (len < 0) ? -1 : std::max(0, len - walked);
                           outNl = 0;
                           if (remLen != 0 && outNl < 6) out[outNl++] = {d, remLen};
                           for (int j = li + 1; j < nl && outNl < 6; ++j) out[outNl++] = legs[j];
                           return outNl > 0;
                       }
                   }
               }
           }
           return false;
       }
       // Reposition inside our territory towards a productive place to start the
       // next loop. Straight-line depth and enemy arrival distinguish boundaries.
       int frontierMove() {
           std::array<bool, MAXC * 4> seen{};
           const int start = idx(meX_, meY_);
           int head = 0, tail = 1, bestDir = -1;
           int bestScore = -INF;
           routes_[0] = {start, meDir_, 0, -1, 0};
           seen[4 * start + meDir_] = true;
           while (head < tail) {
               const auto node = routes_[head++];
               for (int d = 0; d < 4; ++d) {
                   if (d == (node.heading ^ 1)) continue;
                   const auto move = moves_[node.cell][d];
                   if (move.last < 0 || trl_[move.first] == seat_ || trl_[move.last] == seat_) continue;
                   if (own_[move.first] == seat_ && own_[move.last] == seat_) {
                       int state = 4 * move.last + d;
                       if (!seen[state] && node.turns < 16) {
                           seen[state] = true;
                           routes_[tail++] = {move.last, d, node.turns + 1, node.turns ? node.firstDir : d, 0};
                       }
                       continue;
                   }
                   if (node.turns == 0 || node.cell == start || maxTurns_ - turnNo_ < node.turns + 3) continue;
                   const int safety = std::min(15, de_[move.last] - node.turns);
                   if (safety < (scoreLead_ > 0 ? 5 : 3)) continue;
                   int score = safety - 3 * node.turns;
                   if (raiding_) score -= 6 * std::min(100, raidDist_[move.first]);
                   int cell = node.cell;
                   for (int i = 0; i < 5; ++i) {
                       cell = moves_[cell][d].first;
                       if (cell < 0 || base_[cell] >= 0 || own_[cell] == seat_) break;
                       score += 3 + (terr_[cell] == T_KEY ? 3 : 0) + (own_[cell] == opp_ ? 1 : 0);
                   }
                   if (score > bestScore) { bestScore = score; bestDir = node.firstDir; }
               }
           }
           return bestDir;
       }
       bool stepSafe(int d) const {
           int x = meX_, y = meY_;
           int steps = moveSteps(x, y);
           for (int i = 0; i < steps; ++i) {
               x += strat_detail::DX[d]; y += strat_detail::DY[d];
               if (!inb(x, y)) return false;
               int k = y * W_ + x;
               if (terr_[k] == T_WALL || trl_[k] == seat_) return false;
           }
           return true;
       }
       int decide() {
           int remaining = maxTurns_ - turnNo_ + 1;
           if (raiding_) buildRaidDist();
           // Cheap bounding-box score used before evaluating the actual capture.
           int W1 = W_ + 1;
           for (int y = 0; y < H_; ++y) {
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   ps_[(y + 1) * W1 + x + 1] = ps_[y * W1 + x + 1] + ps_[(y + 1) * W1 + x]
                                          - ps_[y * W1 + x] + int(4 * cellVal(k));
               }
           }
           buildRows();
           buildEnemyReach();
           minDe_ = INF;
           for (int k : myTrail_) minDe_ = std::min(minDe_, de_[k]);
           buildHomeDist();
           // commitment: while outside, the plan may never get longer than what is left
           if (!meAlive_ || meTl_ == 0) { committed_ = INF; planNl_ = 0; }
           int limitT = (meTl_ > 0) ? committed_ - 1 : INF;
#ifndef USE_LIMIT
           limitT = INF;
#endif
           if (limitT > remaining) limitT = remaining;
           // ---- loop candidates ----
           std::vector<Cand> cands;
           cands.reserve(4096);
           Sim s;
           const int A = 32, B = 26;
           for (int d1 = 0; d1 < 4; ++d1) {
               if (d1 == (meDir_ ^ 1)) continue;
               for (int a = 1; a <= A; ++a) {
                   for (int si = 0; si < 2; ++si) {
                       int sd = ((d1 < 2) ? 2 : 0) + si;
                       {
                           Cand c; c.nl = 2;
                           c.legs[0] = {d1, a}; c.legs[1] = {sd, -1};
                           if (simulate(c.legs, 2, s) && s.cap && s.turns <= limitT && pathSafe(s)) {
                               c.est = estGain(s) / (s.turns + P_C0);
                               cands.push_back(c);
                           }
                       }
                       for (int b = 1; b <= B; ++b) {
                           Cand c; c.nl = 3;
                           c.legs[0] = {d1, a}; c.legs[1] = {sd, b}; c.legs[2] = {d1 ^ 1, -1};
                           if (simulate(c.legs, 3, s) && s.cap && s.turns <= limitT && pathSafe(s)) {
                               c.est = estGain(s) / (s.turns + P_C0);
                               cands.push_back(c);
                           }
                       }
                   }
               }
           }
           int K = std::min<int>(P_TOPK, (int)cands.size());
           if (K > 0) {
               std::partial_sort(cands.begin(), cands.begin() + K, cands.end(),
                   [](const Cand& a, const Cand& b) { return a.est > b.est; });
           }
           double bestRate = 0;
           int bestDir = -1;
           Leg bestLegs[6]; int bestNl = 0;
           if (planNl_ > 0 && meTl_ > 0) {
               Leg rem[6]; int remNl = 0;
               if (consumePlan(planLegs_, planNl_, meX_, meY_, rem, remNl) && remNl > 0) {
                   if (simulate(rem, remNl, s) && s.cap && s.turns <= limitT && pathSafe(s)) {
                       double g = exactGain(s);
                       double rate = g / (s.turns + P_C0);
                       bestRate = rate * 1.02;  // slight stickiness
                       bestDir = rem[0].d;
                       bestNl = remNl;
                       for (int j = 0; j < remNl; ++j) bestLegs[j] = rem[j];
                   }
               }
           }
           for (int i = 0; i < K; ++i) {
               if (elapsedMs() > P_BUDGET_MS) break;
               Cand& c = cands[i];
               if (!simulate(c.legs, c.nl, s)) continue;
               if (!s.cap || s.turns > limitT || !pathSafe(s)) continue;
               double g = exactGain(s);
               double rate = g / (s.turns + P_C0);
               if (rate > bestRate) {
                   bestRate = rate; bestDir = c.legs[0].d;
                   bestNl = c.nl; for (int j = 0; j < c.nl; ++j) bestLegs[j] = c.legs[j];
               }
           }
           auto considerReturn = [&](const Leg* prefix, int length) {
               Leg route[6];
               int count = 0;
               if (!completeLoop(prefix, length, limitT, route, count) ||
                   !simulate(route, count, s) || !pathSafe(s)) return;
               const double rate = exactGain(s) / (s.turns + P_C0);
               if (rate > bestRate) {
                   bestRate = rate;
                   bestDir = route[0].d;
                   bestNl = count;
                   std::copy_n(route, count, bestLegs);
               }
           };
           if (meTl_ > 0) considerReturn(nullptr, 0);
           for (int d = 0; d < 4; ++d) {
               if (d == (meDir_ ^ 1)) continue;
               for (int length = 1; length <= 23 && elapsedMs() < 10.0; length += 2) {
                   Leg prefix[2] = {{d, length}, {0, 0}};
                   considerReturn(prefix, 1);
                   for (int side : {0, 1}) {
                       for (int lateral : {2, 5, 9, 15}) {
                           prefix[1] = {(d < 2 ? 2 : 0) + side, lateral};
                           considerReturn(prefix, 2);
                       }
                   }
               }
           }
           searchGraphLoops(limitT, bestRate, bestDir, bestLegs, bestNl);
           if (meTl_ == 0 && remaining > 4) {
               const int d = chooseLaunch(remaining, bestRate);
               if (d >= 0) { bestDir = d; bestNl = 0; }
           }
           // random / hill-climbing refinement with the remaining budget
           {
               static std::uint64_t rs = 88172645463325252ULL;
               auto rnd = [&]() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (unsigned)(rs >> 11); };
               int iters = 0;
               while (iters < P_RAND_ITERS && elapsedMs() < P_RAND_MS) {
                   ++iters;
                   Leg lg[6]; int nl;
                   if (bestNl > 0 && (rnd() & 1)) {
                       nl = bestNl;
                       for (int j = 0; j < nl; ++j) lg[j] = bestLegs[j];
                       int m = rnd() % nl;
                       if (lg[m].len < 0) m = (nl >= 2) ? nl - 2 : 0;
                       if (lg[m].len < 0) continue;
                       int delta = (int)(rnd() % 7) - 3;
                       if (delta == 0) delta = 1;
                       lg[m].len += delta;
                       if (lg[m].len < 1) continue;
                       if (rnd() % 3 == 0 && nl >= 2) {  // second mutation
                           int m2 = rnd() % nl;
                           if (lg[m2].len > 0) { lg[m2].len += (int)(rnd() % 5) - 2; if (lg[m2].len < 1) continue; }
                       }
                   } else {
                       nl = 3 + rnd() % 3;
                       int d = rnd() % 4;
                       if (d == (meDir_ ^ 1)) d = meDir_;
                       lg[0] = {d, 1 + (int)(rnd() % 22)};
                       for (int j = 1; j < nl; ++j) {
                           int pd = lg[j - 1].d;
                           int nd = ((pd < 2) ? 2 : 0) + (rnd() & 1);
                           lg[j] = {nd, j == nl - 1 ? -1 : 1 + (int)(rnd() % 14)};
                       }
                   }
                   if (!simulate(lg, nl, s) || !s.cap || s.turns > limitT || !pathSafe(s)) continue;
                   double g = exactGain(s);
                   double rate = g / (s.turns + P_C0);
                   if (rate > bestRate) {
                       bestRate = rate; bestDir = lg[0].d;
                       bestNl = nl; for (int j = 0; j < nl; ++j) bestLegs[j] = lg[j];
                   }
               }
           }
           int bestL = 0;
           if (bestDir >= 0) {
               if (simulate(bestLegs, bestNl, s)) bestL = s.turns; else bestL = INF;
           }
           int arrival = 0;
           const bool contested = recentLoss_ >= 15.0 || opTl_ >= 18;
           const bool intrusion = invadedTrailValue_ >= 4;
           const int cutHorizon = intrusion ? 10 : (raiding_ ? (contested ? 4 : 1) : remaining);
           int attackDir = intercept(std::min(remaining, cutHorizon), arrival);
           bool patrol = false;
           if (attackDir < 0 && intrusion && meTl_ == 0) {
               attackDir = intercept(std::min(remaining, 8), arrival, true);
               patrol = attackDir >= 0;
           }
           if (attackDir >= 0) {
               double disrupted = P_KB + P_KW * opTl_ + 0.12 * std::min(1600, opTl_ * opTl_);
               disrupted += 3.0 * invadedTrailValue_;
               if (patrol) disrupted *= 0.55;
               if (raiding_ && contested) disrupted *= 1.0 + std::min(0.60, recentLoss_ / 90.0);
               if (disrupted / (arrival + 2.0) > bestRate) {
                   bestDir = attackDir;
                   bestNl = 0;
                   bestL = arrival;
               }
           }
#ifdef DEBUG
           if (turnNo_ >= DBG_T0 && turnNo_ < DBG_T1) {
               std::cerr << "E" << opX_ << ',' << opY_ << 'd' << opDir_ << " etl" << opTl_
                         << " t" << turnNo_ << " tl" << meTl_ << " pos " << meX_ << ',' << meY_
                         << " best " << bestDir << " rate " << bestRate << " nl " << bestNl
                         << " cands " << cands.size() << " minDe " << minDe_
                         << " limitT " << limitT << " bestL " << bestL << std::endl;
           }
#endif
           if (bestDir >= 0) {
               if (bestNl > 0) {
                   planNl_ = bestNl;
                   for (int j = 0; j < bestNl; ++j) planLegs_[j] = bestLegs[j];
                   planX0_ = meX_; planY0_ = meY_;
               } else {
                   planNl_ = 0;
               }
               committed_ = bestL;
               return bestDir;
           }
           planNl_ = 0;
           // ---- fallbacks ----
#ifdef DEBUG
           static int fbCount = 0;
           ++fbCount;
           if (turnNo_ % 5 == 0 && meTl_ == 0) {
               std::cerr << "FB t" << turnNo_ << " tl " << meTl_ << " pos " << meX_ << ',' << meY_
                         << " cands " << cands.size() << " limitT " << limitT << std::endl;
           }
#endif
           if (meTl_ == 0) {
               int d = frontierMove();
               if (d >= 0) return d;
           }
           {
               int bd = -1, bv = INF;
               for (int d = 0; d < 4; ++d) {
                   if (d == (meDir_ ^ 1)) continue;
                   int nx = meX_ + strat_detail::DX[d], ny = meY_ + strat_detail::DY[d];
                   if (!inb(nx, ny)) continue;
                   int k = ny * W_ + nx;
                   if (terr_[k] == T_WALL || trl_[k] == seat_) continue;
                   if (!stepSafe(d)) continue;
                   const int landing = moves_[idx(meX_, meY_)][d].last;
                   int v = hd_[landing];
                   if (v < bv) { bv = v; bd = d; }
               }
               if (bd >= 0) return bd;
           }
           for (int d = 0; d < 4; ++d) {
               if (d == (meDir_ ^ 1)) continue;
               int nx = meX_ + strat_detail::DX[d], ny = meY_ + strat_detail::DY[d];
               if (inb(nx, ny) && terr_[ny * W_ + nx] != T_WALL && stepSafe(d)) return d;
           }
           return meDir_;
       }
       double exactGain(const Sim& s) {
           ++markStamp_;
           std::uint64_t wall[48], reach[48];
           for (int y = 0; y < H_; ++y) { wall[y] = rOwn_[y] | rTrl_[y]; reach[y] = 0; }
           for (int i = 0; i < s.nt; ++i) {
               int k = s.tcells[i];
               wall[k / W_] |= 1ULL << (k % W_);
           }
           double g = constGain_;
           for (int i = 0; i < s.nt; ++i) g += cellVal(s.tcells[i]);
           for (int k : myTrail_) mark_[k] = markStamp_;
           for (int i = 0; i < s.nt; ++i) mark_[s.tcells[i]] = markStamp_;
           std::uint64_t edge = edgeMask_;
           for (int y = 0; y < H_; ++y) {
               std::uint64_t fr = ~wall[y] & rowFull_;
               reach[y] = (y == 0 || y == H_ - 1) ? fr : (fr & edge);
           }
           bool ch = true;
           while (ch) {
               ch = false;
               for (int y = 0; y < H_; ++y) {
                   std::uint64_t fr = ~wall[y] & rowFull_;
                   std::uint64_t sd = reach[y] | (fr & ((y > 0 ? reach[y - 1] : 0ULL)
                                                     | (y + 1 < H_ ? reach[y + 1] : 0ULL)));
                   std::uint64_t nr = strat_detail::hfillFwd(sd, fr) | strat_detail::hfillRev(sd, fr);
                   if (nr != reach[y]) { reach[y] = nr; ch = true; }
               }
               for (int y = H_ - 1; y >= 0; --y) {
                   std::uint64_t fr = ~wall[y] & rowFull_;
                   std::uint64_t sd = reach[y] | (fr & ((y > 0 ? reach[y - 1] : 0ULL)
                                                     | (y + 1 < H_ ? reach[y + 1] : 0ULL)));
                   std::uint64_t nr = strat_detail::hfillFwd(sd, fr) | strat_detail::hfillRev(sd, fr);
                   if (nr != reach[y]) { reach[y] = nr; ch = true; }
               }
           }
           int added = 0;
           for (int y = 0; y < H_; ++y) {
               std::uint64_t enc = ~wall[y] & rowFull_ & ~reach[y];
               while (enc) {
                   int bit = strat_detail::ctz64(enc);
                   enc &= enc - 1;
                   int k = y * W_ + bit;
                   if (base_[k] < 0 && terr_[k] != T_WALL && own_[k] != seat_) {
                       g += cellVal(k);
                       mark_[k] = markStamp_;
                       added_[added++] = k;
                   }
               }
           }
           int dE = 0;
           for (int k : myTrail_) dE += edgeDeltaOf(k);
           for (int i = 0; i < s.nt; ++i) dE += edgeDeltaOf(s.tcells[i]);
           for (int i = 0; i < added; ++i) dE += edgeDeltaOf(added_[i]);
           g -= dE / 3.0;
           return g;
       }
       int edgeDeltaOf(int k) const {
           int x = k % W_, y = k / W_;
           int d = 0;
           for (int dir = 0; dir < 4; ++dir) {
               int nx = x + strat_detail::DX[dir], ny = y + strat_detail::DY[dir];
               if (!inb(nx, ny)) { ++d; continue; }
               int m = ny * W_ + nx;
               if (mark_[m] == markStamp_) continue;
               if (own_[m] == seat_) {
                   if (!inMyCalib(nx, ny)) --d;
               } else ++d;
           }
           return d;
       }
};
