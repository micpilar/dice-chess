// Self-play sanity harness: Casual (level 0, fast) vs Strong (level 1)
// over random dice, same rules/API as the browser build. Not part of CI —
// run manually with `make selfplay` to check strength ordering.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>
using namespace std;

extern "C" {
char* dice_legal_moves(const char* state, const char* rollPiece);
char* dice_apply_move(const char* state, const char* move);
char* dice_search(const char* state, const char* rolls, int timeMs, int level);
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
static string callSearch(const string& st, const string& rolls, int ms, int lvl) {
    char* r = dice_search(st.c_str(), rolls.c_str(), ms, lvl);
    string s(r ? r : ""); dice_free_string(r); return s;
}
static vector<string> split(const string& s) {
    vector<string> v; stringstream ss(s); string w;
    while (ss >> w) v.push_back(w);
    return v;
}
static string flipSide(string st) {
    auto t = split(st);
    if (t.size() >= 2) t[1] = (t[1] == "w" ? "b" : "w");
    string out;
    for (size_t i = 0; i < t.size(); i++) { if (i) out += ' '; out += t[i]; }
    return out;
}

int main(int argc, char** argv) {
    int games = argc > 1 ? atoi(argv[1]) : 8;
    int hiLevel = argc > 2 ? atoi(argv[2]) : 1;
    int hiMs = argc > 3 ? atoi(argv[3]) : 120;
    int loLevel = argc > 4 ? atoi(argv[4]) : 0;
    int loMs = argc > 5 ? atoi(argv[5]) : 25;
    const string START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -";
    int strongWins = 0, casualWins = 0, draws = 0;

    for (int g = 0; g < games; g++) {
        // Strong plays White on even games, Black on odd games.
        bool strongWhite = (g % 2 == 0);
        mt19937 rng(12345 + g * 7919);
        string state = START;
        char winner = 0; // 'w' / 'b' / 0 draw
        auto t0 = chrono::steady_clock::now();

        for (int ply = 0; ply < 240 && !winner; ply++) {
            string sideTok = split(state)[1];
            bool whiteTurn = (sideTok == "w");
            bool strongTurn = whiteTurn == strongWhite;
            int level = strongTurn ? hiLevel : loLevel;
            int budgetMs = strongTurn ? hiMs : loMs;
            string rolls;
            for (int i = 0; i < 3; i++) rolls += "pnbrqk"[rng() % 6];

            for (int sub = 0; sub < 3; sub++) {
                string legal = callLegal(state, string(1, rolls[sub]));
                if (legal.empty()) continue;
                string res = callSearch(state, rolls.substr(sub), budgetMs, level);
                auto parts = split(res);
                string mv = parts.empty() ? "" : parts[0];
                auto legalVec = split(legal);
                if (find(legalVec.begin(), legalVec.end(), mv) == legalVec.end())
                    mv = legalVec[0]; // safety fallback
                string applied = callApply(state, mv);
                auto at = split(applied);
                string captured = at.size() > 4 ? at[4] : "-";
                state = applied.substr(0, applied.rfind(' '));
                if (captured == "K" || captured == "k") { winner = whiteTurn ? 'w' : 'b'; break; }
            }
            if (!winner) state = flipSide(state);
        }

        double secs = chrono::duration<double>(chrono::steady_clock::now() - t0).count();
        string label;
        if (!winner) { draws++; label = "draw (ply cap)"; }
        else if ((winner == 'w') == strongWhite) { strongWins++; label = "STRONG wins"; }
        else { casualWins++; label = "Casual wins"; }
        cout << "game " << (g + 1) << "/" << games
             << " strong=" << (strongWhite ? "White" : "Black")
             << " -> " << label << " (" << secs << "s)\n";
    }
    cout << "\nStrong " << strongWins << " - " << casualWins << " Casual, " << draws << " draws\n";
    return 0;
}
