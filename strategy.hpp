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
#ifndef P_EW
#define P_EW 2.5          // aggressiveness weight for opponent-owned cells
#endif
#ifndef P_MARGIN
#define P_MARGIN 0
#endif
#ifndef P_C0
#define P_C0 20.0
#endif
#ifndef P_KB
#define P_KB 6.0
#endif
#ifndef P_KW
#define P_KW 1.5
#endif
#ifndef P_BUDGET_MS
#define P_BUDGET_MS 20.0
#endif
#ifndef P_RAND_ITERS
#define P_RAND_ITERS 3000
#endif
#ifndef P_RAND_MS
#define P_RAND_MS 35.0
#endif
#ifndef P_TOPK
#define P_TOPK 6000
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
       std::array<int, MAXC> deCell_{};   // opponent BFS distance in cells
       std::array<int, MAXC> dm_{};       // my BFS distance in cells (avoid own contour)
       std::array<int, MAXC> dmPar_{};    // parent direction along my BFS
       std::array<int, MAXC> hd_{};       // distance to my territory in cells
       std::array<int, MAXP> ps_{};
       std::array<std::uint64_t, 48> rOwn_{}, rTrl_{};
       std::array<int, MAXC> visit_{};
       std::array<int, MAXC> mark_{};
       std::array<int, MAXC> added_{};
       int visitStamp_ = 0;
       int markStamp_ = 0;
       int Te_ = INF;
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
           for (int y = 0; y < H_; ++y) {
               const std::string& orow = st.owner[y];
               const std::string& crow = st.contour[y];
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   char o = orow[x];
                   own_[k] = (o == '.') ? -1 : o - '0';
                   char c = crow[x];
                   trl_[k] = (c == '.') ? -1 : c - '0';
               }
           }
           const auto& me = st.beams[seat_];
           const auto& op = st.beams[opp_];
           meX_ = me.x; meY_ = me.y; meDir_ = strat_detail::dirIndex(me.dir); meAlive_ = me.alive;
           opX_ = op.x; opY_ = op.y; opDir_ = strat_detail::dirIndex(op.dir); opAlive_ = op.alive;
           opRestart_ = op.restart_in;
           meTl_ = 0; opTl_ = 0;
           myTrail_.clear();
           for (int k = 0; k < tileCount_; ++k) {
               if (trl_[k] == seat_) { ++meTl_; myTrail_.push_back(k); }
               else if (trl_[k] == opp_) ++opTl_;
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
           double v = (terr_[k] == T_KEY) ? 3.0 : 1.0;
           return own_[k] == opp_ ? v * P_EW : v;
       }
       // BFS from (sx,sy); first step cannot reverse; enemy's own contour blocked.
       void buildEnemyReach() {
           int sx, sy, extra, speed;
           if (opAlive_) {
               sx = opX_; sy = opY_; extra = 0;
               speed = moveSteps(opX_, opY_);
           } else {
               sx = calibX_[opp_]; sy = calibY_[opp_];
               extra = opRestart_;
               speed = 1;
           }
           for (int k = 0; k < tileCount_; ++k) deCell_[k] = INF;
           int qh = 0, qt = 0;
           int s = idx(sx, sy);
           deCell_[s] = 0;
           for (int d = 0; d < 4; ++d) {
               if (opAlive_ && d == (opDir_ ^ 1)) continue;
               int nx = sx + strat_detail::DX[d], ny = sy + strat_detail::DY[d];
               if (!inb(nx, ny)) continue;
               int k = ny * W_ + nx;
               if (terr_[k] == T_WALL || deCell_[k] != INF) continue;
               if (opAlive_ && trl_[k] == opp_) continue;
               deCell_[k] = 1;
               qbuf_[qt++] = k;
           }
           while (qh < qt) {
               int k = qbuf_[qh++];
               int x = k % W_, y = k / W_;
               for (int d = 0; d < 4; ++d) {
                   int nx = x + strat_detail::DX[d], ny = y + strat_detail::DY[d];
                   if (!inb(nx, ny)) continue;
                   int nk = ny * W_ + nx;
                   if (terr_[nk] == T_WALL || deCell_[nk] != INF) continue;
                   if (opAlive_ && trl_[nk] == opp_) continue;
                   deCell_[nk] = deCell_[k] + 1;
                   qbuf_[qt++] = nk;
               }
           }
           for (int k = 0; k < tileCount_; ++k) {
               de_[k] = (deCell_[k] >= INF) ? INF : extra + (deCell_[k] + speed - 1) / speed;
           }
           Te_ = INF;
           for (int k = 0; k < tileCount_; ++k) {
               if (own_[k] != opp_ || deCell_[k] >= INF) continue;
               int r = extra + (deCell_[k] + speed - 1) / speed;
               if (r < Te_) Te_ = r;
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
       void buildMyDist() {
           int qh = 0, qt = 0;
           int st = idx(meX_, meY_);
           for (int k = 0; k < tileCount_; ++k) dm_[k] = INF;
           dm_[st] = 0;
           for (int d = 0; d < 4; ++d) {
               if (d == (meDir_ ^ 1)) continue;
               int nx = meX_ + strat_detail::DX[d], ny = meY_ + strat_detail::DY[d];
               if (!inb(nx, ny)) continue;
               int k = ny * W_ + nx;
               if (terr_[k] == T_WALL || trl_[k] == seat_ || dm_[k] != INF) continue;
               dm_[k] = 1; dmPar_[k] = d; qbuf_[qt++] = k;
           }
           while (qh < qt) {
               int k = qbuf_[qh++];
               int x = k % W_, y = k / W_;
               for (int d = 0; d < 4; ++d) {
                   int nx = x + strat_detail::DX[d], ny = y + strat_detail::DY[d];
                   if (!inb(nx, ny)) continue;
                   int nk = ny * W_ + nx;
                   if (terr_[nk] == T_WALL || trl_[nk] == seat_ || dm_[nk] != INF) continue;
                   dm_[nk] = dm_[k] + 1; dmPar_[nk] = d; qbuf_[qt++] = nk;
               }
           }
       }
       bool simulate(const Leg* legs, int nl, Sim& s) {
           ++visitStamp_;
           int x = meX_, y = meY_;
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
                           if (d == (meDir_ ^ 1)) return false;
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
       bool pathSafe(const Sim& s) const {
           int L = s.turns + P_MARGIN;
           if (meTl_ > 0 && minDe_ <= L) return false;
           for (int i = 0; i < s.nt; ++i) {
               if (de_[s.tcells[i]] <= L) return false;
           }
           return true;
       }
       double estGain(const Sim& s) const {
           int x0 = s.minx, x1 = s.maxx, y0 = s.miny, y1 = s.maxy;
           int area = (x1 - x0 + 1) * (y1 - y0 + 1);
           int W1 = W_ + 1;
           int mine = ps_[(y1 + 1) * W1 + x1 + 1] - ps_[y0 * W1 + x1 + 1]
                    - ps_[(y1 + 1) * W1 + x0] + ps_[y0 * W1 + x0];
           return area - mine;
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
       // pick a move that stays inside own territory as long as possible
       int stayInside() const {
           int bestD = -1, bestScore = -1;
           for (int d = 0; d < 4; ++d) {
               if (d == (meDir_ ^ 1)) continue;
               int nx = meX_ + strat_detail::DX[d], ny = meY_ + strat_detail::DY[d];
               if (!inb(nx, ny)) continue;
               int k = ny * W_ + nx;
               if (terr_[k] == T_WALL || trl_[k] == seat_) continue;
               int score = 0;
               if (own_[k] == seat_) {
                   score = 1;
                   std::function<int(int, int, int, int)> go = [&](int x, int y, int dir, int depth) -> int {
                       if (depth == 0) return 0;
                       int best = 0;
                       for (int e = 0; e < 4; ++e) {
                           if (e == (dir ^ 1)) continue;
                           int ax = x + strat_detail::DX[e], ay = y + strat_detail::DY[e];
                           if (!inb(ax, ay)) continue;
                           int ak = ay * W_ + ax;
                           if (own_[ak] != seat_ || terr_[ak] == T_WALL || trl_[ak] == seat_) continue;
                           best = std::max(best, 1 + go(ax, ay, e, depth - 1));
                       }
                       return best;
                   };
                   score += go(nx, ny, d, 6);
               }
               if (score > bestScore && stepSafe(d)) { bestScore = score; bestD = d; }
           }
           return bestD;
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
           // prefix sums of own==seat
           int W1 = W_ + 1;
           for (int y = 0; y < H_; ++y) {
               for (int x = 0; x < W_; ++x) {
                   int k = y * W_ + x;
                   ps_[(y + 1) * W1 + x + 1] = ps_[y * W1 + x + 1] + ps_[(y + 1) * W1 + x]
                                          - ps_[y * W1 + x] + (own_[k] == seat_ ? 1 : 0);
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
           const int A = 41, B = 41;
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
           // ---- attack candidates ----
           {
               buildMyDist();
               if (opAlive_ && opTl_ > 0) {
                   int bk = -1, bd = INF;
                   for (int k = 0; k < tileCount_; ++k) {
                       if (trl_[k] == opp_ && dm_[k] < bd) { bd = dm_[k]; bk = k; }
                   }
                   if (bk >= 0 && bd < INF) {
                       int mySpeed = moveSteps(meX_, meY_);
                       int myRounds = (bd + mySpeed - 1) / mySpeed;
                       if (myRounds <= Te_) {
                           int T = myRounds + (hd_[bk] >= INF ? 1000 : hd_[bk]);
                           if (myRounds <= limitT) {
                               int dirsBuf[128], n = 0;
                               int c = bk;
                               while (c != idx(meX_, meY_) && n < 120) {
                                   int d = dmPar_[c];
                                   dirsBuf[n++] = d;
                                   c = (c % W_ - strat_detail::DX[d]) + (c / W_ - strat_detail::DY[d]) * W_;
                               }
                               std::reverse(dirsBuf, dirsBuf + n);
                               bool safe = n > 0 && c == idx(meX_, meY_) && stepSafe(dirsBuf[0]);
                               int x = meX_, y = meY_;
                               for (int i = 0; i < n && safe; ++i) {
                                   x += strat_detail::DX[dirsBuf[i]]; y += strat_detail::DY[dirsBuf[i]];
                                   int k = y * W_ + x;
                                   if (i == n - 1) break;
                                   if (own_[k] == seat_) continue;
                                   if (de_[k] <= myRounds) safe = false;
                               }
                               if (safe && meTl_ > 0) {
                                   for (int k : myTrail_) {
                                       if (de_[k] <= myRounds) { safe = false; break; }
                                   }
                               }
                               if (safe) {
                                   double V = P_KB + P_KW * opTl_;
                                   double rate = V / (myRounds + 2.0);
                                   if (rate > bestRate) {
                                       bestRate = rate; bestDir = dirsBuf[0];
                                       bestNl = 0; bestL = T;
                                   }
                               }
                           }
                       }
                   }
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
               int d = stayInside();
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
                   int v = hd_[k];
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
