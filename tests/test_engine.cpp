#include <bits/stdc++.h>
using namespace std;
extern "C" {
char* dice_legal_moves(const char* state, const char* rollPiece);
char* dice_apply_move(const char* state, const char* move);
char* dice_search(const char* state, const char* rolls, int timeMs, int level);
char* dice_evaluate(const char* state);
char* dice_analyse(const char* state, const char* rolls);
void dice_free_string(char* p);
}
static string callLegal(const string& st, const string& roll) {
    char* r = dice_legal_moves(st.c_str(), roll.c_str());
    string s(r ? r : ""); dice_free_string(r); return s;
}
static string callApply(const string& st, const string& mv) {
    char* r = dice_apply_move(st.c_str(), mv.c_str());
    string s(r ? r : ""); dice_free_string(r); return s;
}
static int callAnalyse(const string& st, const string& rolls) {
    char* r = dice_analyse(st.c_str(), rolls.c_str());
    string s(r ? r : "0"); dice_free_string(r); return stoi(s);
}
static string callSearch(const string& st, const string& rolls, int ms, int lvl) {
    char* r = dice_search(st.c_str(), rolls.c_str(), ms, lvl);
    string s(r ? r : ""); dice_free_string(r); return s;
}
static vector<string> split(const string& s) {
    vector<string> v; stringstream ss(s); string w;
    while (ss >> w) v.push_back(w);
    return v;
}
static bool has(const vector<string>& v, const string& x) { return find(v.begin(), v.end(), x) != v.end(); }
static int failures = 0;
static void check(bool cond, const string& name) {
    cout << (cond ? "PASS " : "FAIL ") << name << "\n";
    if (!cond) failures++;
}

int main() {
    const string START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -";
    // 1: start position pawn moves = 16 (8 single + 8 double), knight = 4, bishop/rook/queen = 0, king = 0
    check(split(callLegal(START, "p")).size() == 16, "start pawn moves == 16");
    check(split(callLegal(START, "n")).size() == 4, "start knight moves == 4");
    check(split(callLegal(START, "b")).empty(), "start bishop moves == 0 (skip case)");
    check(split(callLegal(START, "r")).empty(), "start rook moves == 0");
    check(split(callLegal(START, "q")).empty(), "start queen moves == 0");
    check(split(callLegal(START, "k")).empty(), "start king moves == 0 (castling blocked by pieces)");

    // 2: castling regardless of check/through check
    // black rook e8 checks white king e1 down the e-file; castle must still be generated
    auto km = split(callLegal("4r3/8/8/8/8/8/8/4K2R w K -", "k"));
    check(has(km, "e1g1"), "castling out of check allowed (e1g1)");
    // rook f8 attacks f1 (through-square): still allowed
    auto km2 = split(callLegal("5r2/8/8/8/8/8/8/4K2R w K -", "k"));
    check(has(km2, "e1g1"), "castling through check allowed (e1g1)");

    // 3: en passant available and captured pawn removed
    const string EP = "8/8/8/3pP3/8/8/8/4K2k w - d6";
    auto pm = split(callLegal(EP, "p"));
    check(has(pm, "e5d6"), "en passant generated e5d6");
    string after = callApply(EP, "e5d6");
    check(after.find("3P4") != string::npos || after.find("P7") != string::npos || after.find("3P") != string::npos,
          "ep pawn lands on d6");
    check(after.find(" p") != string::npos || after.back() == 'p', "ep captured piece reported as black pawn");
    check(after.find("3pP3") == string::npos, "captured pawn removed from d5");

    // 4: promotion choices generated, apply promotes
    const string PROMO = "8/4P3/8/8/8/8/8/4K2k w - -";
    auto pr = split(callLegal(PROMO, "p"));
    check(has(pr, "e7e8q") && has(pr, "e7e8n") && has(pr, "e7e8r") && has(pr, "e7e8b"),
          "promotion generates q/r/b/n");
    string pa = callApply(PROMO, "e7e8n");
    check(pa.find("4N3") != string::npos, "knight promotion applied");

    // 5: king lists as capturable; capture reported
    const string KC = "8/8/8/8/8/8/8/3QK2k w - -"; // Qd1, black Kh1: queen row attacks h1? d1-h1 over e1 king blocks... use clear line below
    const string KC2 = "4k3/8/8/8/8/8/8/3QK3 w - -";
    auto qm = split(callLegal(KC2, "q"));
    // Qd1 to e8 is not a straight/diagonal line; instead check with rook
    const string KC3 = "4k3/8/8/8/8/8/8/4K2R w - -"; // rook h1, king e8: rook h-file no. use queen diagonal:
    const string KC4 = "4k3/3Q4/8/8/8/8/8/4K3 w - -"; // Qd7 attacks e8 diagonally
    auto qm4 = split(callLegal(KC4, "q"));
    check(has(qm4, "d7e8"), "queen can capture king d7e8");
    string ka = callApply(KC4, "d7e8");
    check(ka.size() && ka.back() == 'k', "king capture reported as 'k'");

    // 6: blocked bishop has no moves
    auto bm = split(callLegal("8/8/8/8/8/2PPPPP1/3BBB2/2PPKPPk w - -", "b"));
    check(bm.empty(), "blocked bishops yield no moves");

    // 7: double push sets en-passant square available to opponent
    string dp = callApply(START, "e2e4");
    check(dp.find(" e3") != string::npos, "double push sets ep square e3");

    // 8: search returns a legal move for the current roll
    string sres = callSearch(START, "nqn", 400, 1);
    auto parts = split(sres);
    check(parts.size() >= 1 && has(split(callLegal(START, "n")), parts[0]),
          "search returns legal knight move (" + sres + ")");

    // 9: search takes an immediate king capture
    string sres2 = callSearch(KC4, "qqq", 600, 2);
    auto p2 = split(sres2);
    check(p2.size() >= 1 && p2[0] == "d7e8", "search captures king when possible (" + sres2 + ")");

    // 10: castling apply moves rook too
    string ca = callApply("4r3/8/8/8/8/8/8/4K2R w K -", "e1g1");
    check(ca.find("5RK1") != string::npos || (ca.find("R") != string::npos && ca.find("5RK") != string::npos),
          "castling apply places rook f1 king g1 (" + ca + ")");

    // 11: analysis is sane and recognises a King attacked by a Knight
    int aStart = callAnalyse(START, "nqn");
    int aKnight = callAnalyse("4k3/8/8/8/8/8/2n5/4K3 w - -", "ppp");
    int aBare = callAnalyse("4k3/8/8/8/8/8/8/4K3 w - -", "ppp");
    cout << "analyse start=" << aStart << " knight-on-c2=" << aKnight << " bare=" << aBare << "\n";
    check(abs(aStart) < 1200, "analyse start position near equality");
    check(aKnight < aBare - 500, "analyse penalises Knight attacking the King vs bare position");
    check(aKnight < -800, "analyse rates hanging King clearly worse for White");

    cout << (failures ? "FAILURES: " : "ALL PASS ") << failures << "\n";
    return failures ? 1 : 0;
}
