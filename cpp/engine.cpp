// Dice Chess engine: pseudo-legal movegen (capture-the-King), expectimax search.
// Shared between native build (tests / self-play) and WebAssembly (browser).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sstream>
#include <string>
#include <vector>
using namespace std;

// ---------- board representation ----------
// sq index: file + rank*8, rank 0 = rank 1 (White home), file 0 = a.
// piece encoding: 0 empty, White 1..6 (P N B R Q K), Black 7..12.
enum PT { EMPTY = 0, PAWN = 1, KNIGHT = 2, BISHOP = 3, ROOK = 4, QUEEN = 5, KING = 6 };

static inline int typeOf(int p) { return p == 0 ? 0 : ((p - 1) % 6) + 1; }
static inline bool isWhiteP(int p) { return p >= 1 && p <= 6; }
static inline bool isBlackP(int p) { return p >= 7; }
static inline int makePiece(int type, bool white) { return white ? type : type + 6; }
static inline bool enemyOf(int p, bool whiteSide) { return p && (whiteSide ? isBlackP(p) : isWhiteP(p)); }
static inline bool ownOf(int p, bool whiteSide) { return p && (whiteSide ? isWhiteP(p) : isBlackP(p)); }

struct Pos {
    uint8_t sq[64]{};
    bool whiteSide = true;      // owner of the current turn (does not flip per sub-move)
    uint8_t castling = 0;       // 1=WK 2=WQ 4=BK 8=BQ
    int8_t ep = -1;             // en-passant target square or -1
};

static string sqName(int s) {
    string n;
    n += char('a' + (s % 8));
    n += char('1' + (s / 8));
    return n;
}
static int parseSq(const string& s) { return (s[1] - '1') * 8 + (s[0] - 'a'); }

static Pos parseState(const string& st) {
    Pos pos;
    memset(pos.sq, 0, sizeof(pos.sq));
    stringstream ss(st);
    string board, side, castle, ep;
    ss >> board >> side >> castle >> ep;
    int rank = 7, file = 0;
    for (char c : board) {
        if (c == '/') { rank--; file = 0; }
        else if (c >= '1' && c <= '8') { file += c - '0'; }
        else {
            int t = 0;
            switch (tolower((unsigned char)c)) {
                case 'p': t = PAWN; break; case 'n': t = KNIGHT; break;
                case 'b': t = BISHOP; break; case 'r': t = ROOK; break;
                case 'q': t = QUEEN; break; case 'k': t = KING; break;
            }
            bool w = isupper((unsigned char)c);
            if (rank >= 0 && file < 8) pos.sq[rank * 8 + file] = (uint8_t)makePiece(t, w);
            file++;
        }
    }
    pos.whiteSide = (side != "b");
    pos.castling = 0;
    if (castle != "-") {
        for (char c : castle) {
            if (c == 'K') pos.castling |= 1;
            if (c == 'Q') pos.castling |= 2;
            if (c == 'k') pos.castling |= 4;
            if (c == 'q') pos.castling |= 8;
        }
    }
    pos.ep = (ep == "-" || ep.size() < 2) ? -1 : (int8_t)parseSq(ep);
    return pos;
}

static string stateString(const Pos& pos) {
    string out;
    for (int rank = 7; rank >= 0; rank--) {
        int empty = 0;
        for (int file = 0; file < 8; file++) {
            int p = pos.sq[rank * 8 + file];
            if (!p) { empty++; continue; }
            if (empty) { out += char('0' + empty); empty = 0; }
            char c = "pnbrqk"[typeOf(p) - 1];
            if (isWhiteP(p)) c = toupper((unsigned char)c);
            out += c;
        }
        if (empty) out += char('0' + empty);
        if (rank) out += '/';
    }
    out += pos.whiteSide ? " w " : " b ";
    string cast;
    if (pos.castling & 1) cast += 'K';
    if (pos.castling & 2) cast += 'Q';
    if (pos.castling & 4) cast += 'k';
    if (pos.castling & 8) cast += 'q';
    out += cast.empty() ? "-" : cast;
    out += ' ';
    out += pos.ep < 0 ? string("-") : sqName(pos.ep);
    return out;
}

// ---------- moves ----------
struct Move {
    uint8_t from = 0, to = 0;
    char promo = 0;        // 'q','r','b','n' or 0
    bool ep = false;
    bool castle = false;
    uint8_t captured = 0;  // piece encoding captured (0 = none)
    int order = 0;
};
static string moveStr(const Move& m) {
    string s = sqName(m.from) + sqName(m.to);
    if (m.promo) s += m.promo;
    return s;
}
static char promoChar(int t) { return t == QUEEN ? 'q' : t == ROOK ? 'r' : t == BISHOP ? 'b' : 'n'; }
static int charType(char c) {
    switch (tolower((unsigned char)c)) {
        case 'p': return PAWN; case 'n': return KNIGHT; case 'b': return BISHOP;
        case 'r': return ROOK; case 'q': return QUEEN; case 'k': return KING;
    }
    return 0;
}

static void addMove(vector<Move>& out, int from, int to, const Pos& pos, char promo = 0, bool ep = false, bool castle = false) {
    Move m;
    m.from = (uint8_t)from; m.to = (uint8_t)to; m.promo = promo; m.ep = ep; m.castle = castle;
    static const int val[7] = {0, 100, 320, 330, 500, 975, 100000};
    if (ep) {
        int capSq = to + (pos.whiteSide ? -8 : 8);
        m.captured = pos.sq[capSq];
    } else {
        m.captured = pos.sq[to];
    }
    int piece = pos.sq[from];
    m.order = 0;
    if (m.captured) m.order = 1000000 + val[typeOf(m.captured)] * 10 - val[typeOf(piece)] / 10;
    if (promo) m.order += 900000 + val[charType(promo)] / 10;
    if (castle) m.order += 5000;
    out.push_back(m);
}

static void genMovesForType(const Pos& pos, int type, vector<Move>& out) {
    bool w = pos.whiteSide;
    static const int knightD[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
    static const int kingD[8][2] = {{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1},{0,-1},{1,-1}};
    static const int diagD[4][2] = {{1,1},{1,-1},{-1,1},{-1,-1}};
    static const int straightD[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};

    auto onBoard = [](int f, int r) { return f >= 0 && f < 8 && r >= 0 && r < 8; };

    for (int s = 0; s < 64; s++) {
        int p = pos.sq[s];
        if (!ownOf(p, w) || typeOf(p) != type) continue;
        int f = s % 8, r = s / 8;
        if (type == PAWN) {
            int dir = w ? 8 : -8;
            int dirRank = w ? 1 : -1;
            int startRank = w ? 1 : 6;
            int promoFrom = w ? 6 : 1;
            int one = s + dir;
            if (one >= 0 && one < 64 && !pos.sq[one]) {
                if (r == promoFrom) {
                    for (int pt : {QUEEN, ROOK, BISHOP, KNIGHT}) addMove(out, s, one, pos, promoChar(pt));
                } else {
                    addMove(out, s, one, pos);
                    int two = s + 2 * dir;
                    if (r == startRank && !pos.sq[two]) addMove(out, s, two, pos);
                }
            }
            for (int df : {-1, 1}) {
                int nf = f + df, nr = r + dirRank;
                if (!onBoard(nf, nr)) continue;
                int t = nr * 8 + nf;
                if (enemyOf(pos.sq[t], w)) {
                    if (r == promoFrom) {
                        for (int pt : {QUEEN, ROOK, BISHOP, KNIGHT}) addMove(out, s, t, pos, promoChar(pt));
                    } else addMove(out, s, t, pos);
                } else if (t == pos.ep) {
                    int capSq = t - dir;
                    int cp = (capSq >= 0 && capSq < 64) ? pos.sq[capSq] : 0;
                    if (cp && typeOf(cp) == PAWN && enemyOf(cp, w)) addMove(out, s, t, pos, 0, true);
                }
            }
        } else if (type == KNIGHT || type == KING) {
            const int (*dirs)[2] = (type == KNIGHT) ? knightD : kingD;
            for (int i = 0; i < 8; i++) {
                int nf = f + dirs[i][0], nr = r + dirs[i][1];
                if (!onBoard(nf, nr)) continue;
                int t = nr * 8 + nf;
                if (!ownOf(pos.sq[t], w)) addMove(out, s, t, pos);
            }
            if (type == KING) {
                // Castling: rights + rook present + empty between. Check/attacks irrelevant in this variant.
                if (w && s == 4 && p == makePiece(KING, true)) {
                    if ((pos.castling & 1) && pos.sq[7] == makePiece(ROOK, true) && !pos.sq[5] && !pos.sq[6])
                        addMove(out, 4, 6, pos, 0, false, true);
                    if ((pos.castling & 2) && pos.sq[0] == makePiece(ROOK, true) && !pos.sq[1] && !pos.sq[2] && !pos.sq[3])
                        addMove(out, 4, 2, pos, 0, false, true);
                }
                if (!w && s == 60 && p == makePiece(KING, false)) {
                    if ((pos.castling & 4) && pos.sq[63] == makePiece(ROOK, false) && !pos.sq[61] && !pos.sq[62])
                        addMove(out, 60, 62, pos, 0, false, true);
                    if ((pos.castling & 8) && pos.sq[56] == makePiece(ROOK, false) && !pos.sq[57] && !pos.sq[58] && !pos.sq[59])
                        addMove(out, 60, 58, pos, 0, false, true);
                }
            }
        } else {
            // sliders
            auto slide = [&](const int dirs[][2], int n) {
                for (int i = 0; i < n; i++) {
                    int nf = f, nr = r;
                    while (true) {
                        nf += dirs[i][0]; nr += dirs[i][1];
                        if (!onBoard(nf, nr)) break;
                        int t = nr * 8 + nf;
                        if (!pos.sq[t]) { addMove(out, s, t, pos); continue; }
                        if (enemyOf(pos.sq[t], w)) addMove(out, s, t, pos);
                        break;
                    }
                }
            };
            if (type == BISHOP || type == QUEEN) slide(diagD, 4);
            if (type == ROOK || type == QUEEN) slide(straightD, 4);
        }
    }
}

static Pos applyMove(const Pos& pos, const Move& m) {
    Pos np = pos;
    int piece = np.sq[m.from];
    bool w = isWhiteP(piece);
    np.sq[m.from] = 0;
    np.ep = -1;
    if (m.ep) {
        int capSq = m.to + (w ? -8 : 8);
        np.sq[capSq] = 0;
    }
    if (m.castle) {
        if (m.to == 6) { np.sq[5] = np.sq[7]; np.sq[7] = 0; }
        else if (m.to == 2) { np.sq[3] = np.sq[0]; np.sq[0] = 0; }
        else if (m.to == 62) { np.sq[61] = np.sq[63]; np.sq[63] = 0; }
        else if (m.to == 58) { np.sq[59] = np.sq[56]; np.sq[56] = 0; }
    }
    np.sq[m.to] = (uint8_t)(m.promo ? makePiece(charType(m.promo), w) : piece);
    if (typeOf(piece) == PAWN && abs((int)m.to - (int)m.from) == 16) np.ep = (int8_t)((m.from + m.to) / 2);
    // castling rights
    if (piece == makePiece(KING, true)) np.castling &= ~(1 | 2);
    if (piece == makePiece(KING, false)) np.castling &= ~(4 | 8);
    if (m.from == 7 || m.to == 7) np.castling &= ~1;
    if (m.from == 0 || m.to == 0) np.castling &= ~2;
    if (m.from == 63 || m.to == 63) np.castling &= ~4;
    if (m.from == 56 || m.to == 56) np.castling &= ~8;
    return np;
}

static bool hasKing(const Pos& pos, bool white) {
    int k = makePiece(KING, white);
    for (int i = 0; i < 64; i++) if (pos.sq[i] == k) return true;
    return false;
}
static int kingSq(const Pos& pos, bool white) {
    int k = makePiece(KING, white);
    for (int i = 0; i < 64; i++) if (pos.sq[i] == k) return i;
    return -1;
}

// ---------- evaluation ----------
static const int MAT[7] = {0, 100, 320, 330, 500, 975, 0};
static const int PST[7][64] = {
    {0},
    { // pawn, rank8..rank1
        0,0,0,0,0,0,0,0, 50,50,50,50,50,50,50,50, 10,10,20,30,30,20,10,10,
        5,5,10,25,25,10,5,5, 0,0,0,20,20,0,0,0, 5,-5,-10,0,0,-10,-5,5,
        5,10,10,-20,-20,10,10,5, 0,0,0,0,0,0,0,0 },
    { // knight
        -50,-40,-30,-30,-30,-30,-40,-50, -40,-20,0,0,0,0,-20,-40,
        -30,0,10,15,15,10,0,-30, -30,5,15,20,20,15,5,-30,
        -30,0,15,20,20,15,0,-30, -30,5,10,15,15,10,5,-30,
        -40,-20,0,5,5,0,-20,-40, -50,-40,-30,-30,-30,-30,-40,-50 },
    { // bishop
        -20,-10,-10,-10,-10,-10,-10,-20, -10,0,0,0,0,0,0,-10,
        -10,0,5,10,10,5,0,-10, -10,5,5,10,10,5,5,-10,
        -10,0,10,10,10,10,0,-10, -10,10,10,10,10,10,10,-10,
        -10,5,0,0,0,0,5,-10, -20,-10,-10,-10,-10,-10,-10,-20 },
    { // rook
        0,0,0,0,0,0,0,0, 5,10,10,10,10,10,10,5, -5,0,0,0,0,0,0,-5,
        -5,0,0,0,0,0,0,-5, -5,0,0,0,0,0,0,-5, -5,0,0,0,0,0,0,-5,
        -5,0,0,0,0,0,0,-5, 0,0,0,5,5,0,0,0 },
    { // queen
        -20,-10,-10,-5,-5,-10,-10,-20, -10,0,0,0,0,0,0,-10,
        -10,0,5,5,5,5,0,-10, -5,0,5,5,5,5,0,-5,
        0,0,5,5,5,5,0,-5, -10,5,5,5,5,5,0,-10,
        -10,0,5,0,0,0,0,-10, -20,-10,-10,-5,-5,-10,-10,-20 },
    { // king middlegame
        -30,-40,-40,-50,-50,-40,-40,-30, -30,-40,-40,-50,-50,-40,-40,-30,
        -30,-40,-40,-50,-50,-40,-40,-30, -30,-40,-40,-50,-50,-40,-40,-30,
        -20,-30,-30,-40,-40,-30,-30,-20, -10,-20,-20,-40,-40,-20,-20,-10,
        20,20,0,0,0,0,20,20, 20,30,10,0,0,10,30,20 },
};

static int evaluateWhite(const Pos& pos) {
    if (!hasKing(pos, true)) return -30000;
    if (!hasKing(pos, false)) return 30000;
    int score = 0;
    int wk = kingSq(pos, true), bk = kingSq(pos, false);
    int dangerMaskW = 0, dangerMaskB = 0; // types that can capture that king next turn
    int moveCount[2][7] = {};
    int totalMoves[2] = {0, 0};
    int defCover[2] = {0, 0}; // own non-King moves landing next to the own King

    for (int ci = 0; ci < 2; ci++) {
        bool cw = ci == 0;
        Pos tmp = pos; tmp.whiteSide = cw;
        vector<Move> mv;
        mv.reserve(64);
        for (int t = 1; t <= 6; t++) {
            mv.clear();
            genMovesForType(tmp, t, mv);
            moveCount[ci][t] = (int)mv.size();
            totalMoves[ci] += (int)mv.size();
            if (cw) { // white pieces attacking black king?
                for (auto& m : mv) if (m.to == bk) dangerMaskB |= (1 << (t - 1));
            } else {
                for (auto& m : mv) if (m.to == wk) dangerMaskW |= (1 << (t - 1));
            }
            if (t != KING) {
                int ownKing = cw ? wk : bk;
                int kf = ownKing % 8, kr = ownKing / 8;
                for (auto& m : mv) {
                    int df = abs((int)(m.to % 8) - kf), dr = abs((int)(m.to / 8) - kr);
                    if (max(df, dr) == 1) defCover[ci]++;
                }
            }
        }
    }
    for (int s = 0; s < 64; s++) {
        int p = pos.sq[s];
        if (!p) continue;
        int t = typeOf(p);
        int f = s % 8, r = s / 8;
        int pstIdx = isWhiteP(p) ? (7 - r) * 8 + f : r * 8 + f;
        int v = MAT[t] + PST[t][pstIdx];
        score += isWhiteP(p) ? v : -v;
    }
    score += (totalMoves[0] - totalMoves[1]) * 2;
    // dice flexibility: having a movable piece of each type is valuable
    for (int t = 1; t <= 5; t++) {
        if (moveCount[0][t] > 0) score += 14;
        if (moveCount[1][t] > 0) score -= 14;
    }
    // King-danger: probability the opponent rolls a capturing type at least
    // once in 3 dice, scaled down smoothly by the King's flight squares and
    // own defensive coverage around it. (A flat coefficient made the eval —
    // and the analysis bar — jump by thousands the moment any piece type
    // gained an attack on a King, regardless of how well defended it was.)
    auto dangerProb = [](int mask) {
        int cnt = __builtin_popcount((unsigned)mask);
        double miss = (6 - cnt) / 6.0;
        return 1.0 - miss * miss * miss;
    };
    auto escapeFactor = [](int kingMoves) {
        if (kingMoves >= 4) return 0.55;
        if (kingMoves == 3) return 0.65;
        if (kingMoves == 2) return 0.78;
        if (kingMoves == 1) return 0.88;
        return 1.0;
    };
    auto defFactor = [](int cover) {
        return 1.0 / (1.0 + 0.15 * min(cover, 10));
    };
    score -= (int)(dangerProb(dangerMaskW) * 5200 * escapeFactor(moveCount[0][KING]) * defFactor(defCover[0]));
    score += (int)(dangerProb(dangerMaskB) * 5200 * escapeFactor(moveCount[1][KING]) * defFactor(defCover[1]));
    // passed pawns
    for (int s = 0; s < 64; s++) {
        int p = pos.sq[s];
        if (!p || typeOf(p) != PAWN) continue;
        int f = s % 8, r = s / 8;
        bool w = isWhiteP(p);
        bool passed = true;
        for (int ss = 0; ss < 64 && passed; ss++) {
            int ep2 = pos.sq[ss];
            if (!ep2 || typeOf(ep2) != PAWN || isWhiteP(ep2) == w) continue;
            int ef = ss % 8, er = ss / 8;
            if (abs(ef - f) <= 1 && (w ? er > r : er < r)) passed = false;
        }
        if (passed) score += w ? (r * 6) : -((7 - r) * 6);
    }
    // remaining castling rights are a small asset
    score += ((pos.castling & 3) ? 10 : 0) - ((pos.castling & 12) ? 10 : 0);
    if (pos.castling & 1) score += 5;
    if (pos.castling & 2) score += 5;
    if (pos.castling & 4) score -= 5;
    if (pos.castling & 8) score -= 5;
    return score;
}
static inline int evaluate(const Pos& pos, bool aiWhite) {
    int s = evaluateWhite(pos);
    return aiWhite ? s : -s;
}

// ---------- search ----------
static const int MATE = 100000;
static const int INF = 1000000000;
struct TimeoutExc {};
static chrono::steady_clock::time_point g_deadline;
static long long g_nodes = 0;

static inline void checkTime() {
    if ((++g_nodes & 1023) == 0 && chrono::steady_clock::now() >= g_deadline) throw TimeoutExc();
}

struct TurnRes {
    int score = 0;
    Pos endPos;
    bool kingCaptured = false;
};

static TurnRes searchTurnRec(const Pos& pos, const vector<int>& rolls, int idx, int alpha, int beta, bool aiWhite, int ply) {
    checkTime();
    if (idx >= (int)rolls.size()) {
        return {evaluate(pos, aiWhite), pos, false};
    }
    vector<Move> moves;
    genMovesForType(pos, rolls[idx], moves);
    if (moves.empty()) return searchTurnRec(pos, rolls, idx + 1, alpha, beta, aiWhite, ply);
    sort(moves.begin(), moves.end(), [](const Move& a, const Move& b) { return a.order > b.order; });

    bool maximizing = (pos.whiteSide == aiWhite);
    TurnRes best;
    best.score = maximizing ? -INF : INF;
    best.endPos = pos;
    for (auto& m : moves) {
        TurnRes child;
        if (m.captured && typeOf(m.captured) == KING) {
            bool capturerIsAI = (pos.whiteSide == aiWhite);
            child.score = capturerIsAI ? (MATE - ply) : -(MATE - ply);
            child.endPos = applyMove(pos, m);
            child.kingCaptured = true;
        } else {
            Pos np = applyMove(pos, m);
            child = searchTurnRec(np, rolls, idx + 1, alpha, beta, aiWhite, ply + 1);
        }
        if (maximizing) {
            if (child.score > best.score) { best = child; }
            alpha = max(alpha, best.score);
        } else {
            if (child.score < best.score) { best = child; }
            beta = min(beta, best.score);
        }
        if (beta <= alpha) break;
    }
    return best;
}

// exhaustive best completion (no pruning) returning end position, for reranking candidates
static TurnRes bestCompletionRec(const Pos& pos, const vector<int>& rolls, int idx, bool aiWhite, int ply) {
    checkTime();
    if (idx >= (int)rolls.size()) return {evaluate(pos, aiWhite), pos, false};
    vector<Move> moves;
    genMovesForType(pos, rolls[idx], moves);
    if (moves.empty()) return bestCompletionRec(pos, rolls, idx + 1, aiWhite, ply);
    bool maximizing = (pos.whiteSide == aiWhite);
    TurnRes best;
    best.score = maximizing ? -INF : INF;
    best.endPos = pos;
    for (auto& m : moves) {
        TurnRes child;
        if (m.captured && typeOf(m.captured) == KING) {
            bool capturerIsAI = (pos.whiteSide == aiWhite);
            child.score = capturerIsAI ? (MATE - ply) : -(MATE - ply);
            child.endPos = applyMove(pos, m);
            child.kingCaptured = true;
        } else {
            child = bestCompletionRec(applyMove(pos, m), rolls, idx + 1, aiWhite, ply + 1);
        }
        if ((maximizing && child.score > best.score) || (!maximizing && child.score < best.score)) best = child;
    }
    return best;
}

static uint64_t hashPos(const Pos& p) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < 64; i++) { h ^= (uint64_t)(p.sq[i] + 1); h *= 1099511628211ULL; }
    h ^= (uint64_t)(p.castling * 131 + (p.ep + 2) * 17 + (p.whiteSide ? 1 : 0));
    return h;
}

static int doSearch(const Pos& pos, const vector<int>& rolls, int timeMs, int level, bool aiWhite, Move& bestMoveOut, int& scoreOut) {
    g_deadline = chrono::steady_clock::now() + chrono::milliseconds(max(1, timeMs));
    g_nodes = 0;
    vector<Move> rootMoves;
    genMovesForType(pos, rolls[0], rootMoves);
    if (rootMoves.empty()) { scoreOut = evaluate(pos, aiWhite); return 0; } // skip
    sort(rootMoves.begin(), rootMoves.end(), [](const Move& a, const Move& b) { return a.order > b.order; });
    bool maximizing = (pos.whiteSide == aiWhite);

    struct Cand { Move move; int score; };
    vector<Cand> cands;
    int bestScore = maximizing ? -INF : INF;
    int alpha = -INF, beta = INF;
    Move bestMove = rootMoves[0];
    vector<int> restRolls;
    if (rolls.size() > 1) restRolls.assign(rolls.begin() + 1, rolls.end());

    try {
        for (auto& m : rootMoves) {
            int sc;
            if (m.captured && typeOf(m.captured) == KING) {
                sc = maximizing ? (MATE) : -(MATE);
                // capturer is side to move at root == aiWhite in normal use
                sc = (pos.whiteSide == aiWhite) ? MATE : -MATE;
            } else {
                Pos np = applyMove(pos, m);
                TurnRes r = restRolls.empty()
                    ? TurnRes{evaluate(np, aiWhite), np, false}
                    : searchTurnRec(np, restRolls, 0, alpha, beta, aiWhite, 1);
                sc = r.score;
            }
            cands.push_back({m, sc});
            if ((maximizing && sc > bestScore) || (!maximizing && sc < bestScore)) {
                bestScore = sc; bestMove = m;
            }
            if (maximizing) alpha = max(alpha, sc); else beta = min(beta, sc);
            // immediate king capture at root: cannot do better
            if (abs(sc) >= MATE - 1000 && ((sc > 0) == maximizing)) break;
        }
    } catch (TimeoutExc&) {
        // fall through with best completed so far
    }

    scoreOut = bestScore == -INF || bestScore == INF ? evaluate(pos, aiWhite) : bestScore;
    bestMoveOut = bestMove;
    if (cands.empty()) return 1;

    if (level == 0) {
        // Casual: mostly best, sometimes picks a mediocre move or blunders.
        mt19937_64 rng((uint64_t)chrono::steady_clock::now().time_since_epoch().count() ^ hashPos(pos));
        uniform_real_distribution<double> u(0.0, 1.0);
        double d = u(rng);
        if (d < 0.18) {
            bestMoveOut = cands[rng() % cands.size()].move;
        } else if (d < 0.45) {
            vector<Cand> nearBest;
            for (auto& c : cands) if (abs(c.score - bestScore) <= 150) nearBest.push_back(c);
            if (!nearBest.empty()) bestMoveOut = nearBest[rng() % nearBest.size()].move;
        }
        return 1;
    }

    // --- expectimax reranking over sampled opponent + next own rolls ---
    // Pre-generate common samples so candidates are compared on identical dice.
    int S = (level >= 2 ? 96 : 9);
    int K = (level >= 2 ? 6 : 5);
    struct Sample { int opp[3]; int mine[3]; };
    vector<Sample> samples;
    {
        uint64_t seed = hashPos(pos) ^ 0x9E3779B97F4A7C15ULL;
        mt19937_64 rng(seed);
        for (int i = 0; i < S; i++) {
            Sample s;
            for (int j = 0; j < 3; j++) s.opp[j] = 1 + (int)(rng() % 6);
            for (int j = 0; j < 3; j++) s.mine[j] = 1 + (int)(rng() % 6);
            samples.push_back(s);
        }
    }
    // top-K root candidates by stage-1 score
    sort(cands.begin(), cands.end(), [&](const Cand& a, const Cand& b) {
        return maximizing ? a.score > b.score : a.score < b.score;
    });
    if ((int)cands.size() > K) cands.resize(K);

    struct CandState {
        Cand cand;
        Pos endPos;
        bool kingCaptured = false;
        long long total = 0;
        int done = 0;
    };
    vector<CandState> states;
    try {
        for (auto& c : cands) {
            Pos afterRoot = applyMove(pos, c.move);
            TurnRes completion;
            if (c.move.captured && typeOf(c.move.captured) == KING) {
                completion = {c.score, afterRoot, true};
            } else if (restRolls.empty()) {
                completion = {evaluate(afterRoot, aiWhite), afterRoot, false};
            } else {
                completion = bestCompletionRec(afterRoot, restRolls, 0, aiWhite, 1);
            }
            states.push_back({c, completion.endPos, completion.kingCaptured, 0, 0});
        }
    } catch (TimeoutExc&) {
        // keep whichever candidates completed their turn completion
    }

    // Round-robin over the common sample pool: every candidate sees the same
    // dice in the same order. Level 1 uses a small fixed pool; Level 2 keeps
    // widening the sample until the search deadline (the pool is a cap), so
    // its larger time budget actually converts into lower-variance lookahead
    // instead of finishing early. Per-sample scores are clamped: raw mate
    // scores (±100000) averaged over few samples are extremely high-variance
    // and would swamp the exact-turn score; clamped, a losing sample is
    // still a strong signal without dominating by luck alone.
    try {
        for (auto& s : samples) {
            for (auto& st : states) {
                if (st.kingCaptured) continue;
                Pos p2 = st.endPos;
                p2.whiteSide = !aiWhite;
                vector<int> oppRolls(s.opp, s.opp + 3);
                TurnRes oppRes = searchTurnRec(p2, oppRolls, 0, -INF, INF, aiWhite, 10);
                int sampleScore;
                if (oppRes.kingCaptured || abs(oppRes.score) >= MATE - 1000) {
                    sampleScore = oppRes.score;
                } else {
                    Pos p3 = oppRes.endPos;
                    p3.whiteSide = aiWhite;
                    vector<int> myRolls(s.mine, s.mine + 3);
                    TurnRes myRes = searchTurnRec(p3, myRolls, 0, -INF, INF, aiWhite, 20);
                    sampleScore = myRes.score;
                }
                st.total += max(-8000, min(8000, sampleScore));
                st.done++;
            }
        }
    } catch (TimeoutExc&) {
        // deadline hit: fall through to selection over completed rounds
    }

    int bestSampledScore = maximizing ? -INF : INF;
    Move bestSampledMove = bestMove;
    int eligible = 0;
    int maxDone = 0;
    for (auto& st : states) maxDone = max(maxDone, st.done);
    for (auto& st : states) {
        int blended;
        if (st.kingCaptured) {
            // guaranteed King capture within our own turn: mate score stands
            blended = st.cand.score;
        } else {
            if (st.done < 4 || st.done < maxDone - 1) continue;
            int avg = (int)(st.total / st.done);
            // Blend: stage-1 exact-turn score stays primary; the sampled
            // opponent/next-turn lookahead adjusts it.
            int stageClamped = max(-12000, min(12000, st.cand.score));
            blended = (int)llround(0.55 * stageClamped + 0.45 * avg);
        }
        eligible++;
        if ((maximizing && blended > bestSampledScore) || (!maximizing && blended < bestSampledScore)) {
            bestSampledScore = blended;
            bestSampledMove = st.cand.move;
        }
    }
    if (eligible >= 2) {
        bestMoveOut = bestSampledMove;
        scoreOut = bestSampledScore;
    }
    return 1;
}

// Analysis score (White perspective) for the UI eval bar. Unlike the raw
// static eval this looks ahead through the dice: the turn owner's remaining
// rolls are played optimally, then the opponent's and the owner's next turns
// are averaged over sampled dice (with mate scores clamped per sample, as in
// search reranking). The result is far more stable move-to-move than the
// static eval, whose King-danger term flips discretely. `rolls` is the turn
// owner's remaining rolled sequence (may be empty just after their last
// sub-move, meaning the opponent is to move next).
static int analyseScoreWhite(const Pos& posIn, const vector<int>& remainingRolls) {
    if (!hasKing(posIn, true)) return -25000;
    if (!hasKing(posIn, false)) return 25000;
    bool ownerWhite = posIn.whiteSide;
    g_deadline = chrono::steady_clock::now() + chrono::milliseconds(110);
    g_nodes = 0;

    Pos completionPos = posIn;
    try {
        TurnRes comp = remainingRolls.empty()
            ? TurnRes{evaluate(posIn, ownerWhite), posIn, false}
            : bestCompletionRec(posIn, remainingRolls, 0, ownerWhite, 0);
        if (comp.kingCaptured) {
            int sWhite = ownerWhite ? comp.score : -comp.score;
            return max(-25000, min(25000, sWhite));
        }
        completionPos = comp.endPos;
    } catch (TimeoutExc&) {
        completionPos = posIn;
    }

    int staticClamped = max(-8000, min(8000, evaluate(completionPos, ownerWhite)));

    const int S = 28;
    mt19937_64 rng(hashPos(completionPos) ^ 0xA11CE55ULL ^ (uint64_t)(remainingRolls.size() << 54));
    long long total = 0;
    int done = 0;
    try {
        for (int i = 0; i < S; i++) {
            int oppR[3], myR[3];
            for (int j = 0; j < 3; j++) oppR[j] = 1 + (int)(rng() % 6);
            for (int j = 0; j < 3; j++) myR[j] = 1 + (int)(rng() % 6);
            Pos p2 = completionPos;
            p2.whiteSide = !ownerWhite;
            vector<int> oppRolls(oppR, oppR + 3);
            TurnRes oppRes = searchTurnRec(p2, oppRolls, 0, -INF, INF, ownerWhite, 10);
            int sampleScore;
            if (oppRes.kingCaptured || abs(oppRes.score) >= MATE - 1000) {
                sampleScore = oppRes.score;
            } else {
                Pos p3 = oppRes.endPos;
                p3.whiteSide = ownerWhite;
                vector<int> myRolls(myR, myR + 3);
                TurnRes myRes = searchTurnRec(p3, myRolls, 0, -INF, INF, ownerWhite, 20);
                sampleScore = myRes.score;
            }
            total += max(-8000, min(8000, sampleScore));
            done++;
        }
    } catch (TimeoutExc&) {
        // fall back to whatever samples completed (or the static score)
    }
    int avg = done ? (int)(total / done) : staticClamped;
    int blendedOwner = (int)llround(0.45 * staticClamped + 0.55 * avg);
    return ownerWhite ? blendedOwner : -blendedOwner;
}

// ---------- C API ----------
static char* dupStr(const string& s) {
    char* p = (char*)malloc(s.size() + 1);
    memcpy(p, s.data(), s.size());
    p[s.size()] = 0;
    return p;
}

extern "C" {

char* dice_legal_moves(const char* state, const char* rollPiece) {
    Pos pos = parseState(state);
    int t = charType(rollPiece[0]);
    vector<Move> moves;
    if (t) genMovesForType(pos, t, moves);
    string out;
    for (size_t i = 0; i < moves.size(); i++) {
        if (i) out += ' ';
        out += moveStr(moves[i]);
    }
    return dupStr(out);
}

char* dice_apply_move(const char* state, const char* move) {
    Pos pos = parseState(state);
    string mv(move);
    if (mv.size() < 4) return dupStr(string(state) + " -");
    int from = parseSq(mv.substr(0, 2));
    int to = parseSq(mv.substr(2, 2));
    char promo = mv.size() > 4 ? mv[4] : 0;
    int piece = pos.sq[from];
    vector<Move> moves;
    genMovesForType(pos, typeOf(piece), moves);
    const Move* found = nullptr;
    for (auto& m : moves) {
        if (m.from == from && m.to == to && m.promo == promo) { found = &m; break; }
    }
    if (!found) {
        // tolerate promo-less move to a promotion square matching by from/to (first promo)
        for (auto& m : moves) if (m.from == from && m.to == to) { found = &m; break; }
    }
    if (!found) return dupStr(string(state) + " -");
    Move fm = *found;
    Pos np = applyMove(pos, fm);
    string cap = "-";
    if (fm.captured) {
        char c = "pnbrqk"[typeOf(fm.captured) - 1];
        if (isWhiteP(fm.captured)) c = toupper((unsigned char)c);
        cap = string(1, c);
    }
    return dupStr(stateString(np) + " " + cap);
}

char* dice_search(const char* state, const char* rolls, int timeMs, int level) {
    Pos pos = parseState(state);
    vector<int> rollTypes;
    for (const char* p = rolls; *p; p++) {
        int t = charType(*p);
        if (t) rollTypes.push_back(t);
    }
    if (rollTypes.empty()) return dupStr("skip 0");
    Move best;
    int score = 0;
    bool aiWhite = pos.whiteSide; // side to move at search root is the searching side
    int found = doSearch(pos, rollTypes, timeMs, level, aiWhite, best, score);
    if (!found) return dupStr("skip " + to_string(score));
    return dupStr(moveStr(best) + " " + to_string(score));
}

char* dice_analyse(const char* state, const char* rolls) {
    Pos pos = parseState(state);
    vector<int> rollTypes;
    for (const char* p = rolls; *p; p++) {
        int t = charType(*p);
        if (t) rollTypes.push_back(t);
    }
    return dupStr(to_string(analyseScoreWhite(pos, rollTypes)));
}

char* dice_evaluate(const char* state) {
    Pos pos = parseState(state);
    return dupStr(to_string(evaluateWhite(pos)));
}

void dice_free_string(char* p) { free(p); }

} // extern "C"
