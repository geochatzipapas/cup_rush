// ============================================================================
//  Cup Rush: X (παίκτης) εναντίον V (υπολογιστής) για το Κύπελλο K
//
//  Compile (Linux):  g++ -std=c++17 -O2 -Wall -o cup_rush cup_rush.cpp -lncursesw
//  Compile (macOS):  g++ -std=c++17 -O2 -Wall -o cup_rush cup_rush.cpp -lncurses
//
//  Εκτέλεση:         ./cup_rush maps/xartis.txt [καθυστέρηση_V_σε_ms]
//                    π.χ. ./cup_rush maps/xartis.txt 250
//
//  Ο χάρτης είναι αρχείο κειμένου: '*' = τοίχος, ' ' (κενό) = μονοπάτι.
//  Χειρισμός: βελάκια για τον X, Q για έξοδο.
// ============================================================================

#include <ncurses.h>

#include <algorithm>
#include <chrono>
#include <clocale>
#include <fstream>
#include <iostream>
#include <queue>
#include <random>
#include <string>
#include <vector>

using namespace std;
using Clock = chrono::steady_clock;

// ---------------------------------------------------------------------------
// Ρυθμίσεις
// ---------------------------------------------------------------------------
const int CUP_MIN_MS   = 4000;   // ελάχιστο διάστημα μέχρι να μετακινηθεί το κύπελλο
const int CUP_MAX_MS   = 10000;  // μέγιστο διάστημα μέχρι να μετακινηθεί το κύπελλο
const int DEFAULT_V_MS = 300;    // πόσο συχνά κινείται ο V (ms ανά βήμα)
const int MAP_TOP      = 2;      // από ποια γραμμή της οθόνης ξεκινά ο χάρτης

enum ColorPair { C_WALL = 1, C_X, C_V, C_CUP, C_INFO };

struct Pos {
    int r, c;
    bool operator==(const Pos& o) const { return r == o.r && c == o.c; }
    bool operator!=(const Pos& o) const { return !(*this == o); }
};

const int DR[4] = {-1, 1, 0, 0};
const int DC[4] = {0, 0, -1, 1};

// ---------------------------------------------------------------------------
// Ο χάρτης
// ---------------------------------------------------------------------------
class Maze {
public:
    vector<string> grid;
    int rows = 0, cols = 0;

    // Διαβάζει τον χάρτη από αρχείο. Επιστρέφει false και μήνυμα σε σφάλμα.
    bool load(const string& filename, string& error) {
        ifstream in(filename);
        if (!in) {
            error = "Δεν μπορώ να ανοίξω το αρχείο: " + filename;
            return false;
        }
        string line;
        while (getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();  // αρχεία Windows
            grid.push_back(line);
        }
        // Αφαιρούμε κενές γραμμές στο τέλος του αρχείου
        while (!grid.empty() && grid.back().empty()) grid.pop_back();

        if (grid.empty()) {
            error = "Ο χάρτης είναι άδειος.";
            return false;
        }

        rows = (int)grid.size();
        cols = 0;
        for (const string& s : grid) cols = max(cols, (int)s.size());

        // Όλες οι γραμμές ίδιο μήκος· ό,τι δεν είναι '*' θεωρείται μονοπάτι
        for (string& s : grid) {
            s.resize(cols, ' ');
            for (char& ch : s)
                if (ch != '*') ch = ' ';
        }
        return true;
    }

    // Είναι η θέση μέσα στον χάρτη και όχι τοίχος;
    bool isFree(int r, int c) const {
        return r >= 0 && r < rows && c >= 0 && c < cols && grid[r][c] != '*';
    }

    vector<Pos> emptyCells() const {
        vector<Pos> v;
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (isFree(r, c)) v.push_back({r, c});
        return v;
    }

    // Όλες οι κενές θέσεις που είναι προσβάσιμες από το start (BFS)
    vector<Pos> reachableFrom(Pos start) const {
        vector<vector<bool>> seen(rows, vector<bool>(cols, false));
        vector<Pos> result;
        queue<Pos> q;
        q.push(start);
        seen[start.r][start.c] = true;
        while (!q.empty()) {
            Pos p = q.front(); q.pop();
            result.push_back(p);
            for (int d = 0; d < 4; d++) {
                int nr = p.r + DR[d], nc = p.c + DC[d];
                if (isFree(nr, nc) && !seen[nr][nc]) {
                    seen[nr][nc] = true;
                    q.push({nr, nc});
                }
            }
        }
        return result;
    }

    // Συντομότερο μονοπάτι από from σε to με BFS, αποφεύγοντας τη θέση blocked.
    // Επιστρέφει το επόμενο βήμα (ή from αν δεν υπάρχει μονοπάτι).
    Pos nextStep(Pos from, Pos to, Pos blocked) const {
        if (from == to) return from;
        vector<vector<Pos>> parent(rows, vector<Pos>(cols, {-1, -1}));
        vector<vector<bool>> seen(rows, vector<bool>(cols, false));
        queue<Pos> q;
        q.push(from);
        seen[from.r][from.c] = true;

        while (!q.empty()) {
            Pos p = q.front(); q.pop();
            if (p == to) break;
            for (int d = 0; d < 4; d++) {
                int nr = p.r + DR[d], nc = p.c + DC[d];
                if (!isFree(nr, nc) || seen[nr][nc]) continue;
                if (Pos{nr, nc} == blocked) continue;
                seen[nr][nc] = true;
                parent[nr][nc] = p;
                q.push({nr, nc});
            }
        }
        if (!seen[to.r][to.c]) return from;  // δεν υπάρχει διαδρομή

        // Γυρνάμε πίσω από τον στόχο μέχρι το πρώτο βήμα μετά το from
        Pos cur = to;
        while (parent[cur.r][cur.c] != from) cur = parent[cur.r][cur.c];
        return cur;
    }
};

// ---------------------------------------------------------------------------
// Το παιχνίδι
// ---------------------------------------------------------------------------
class Game {
public:
    Game(const Maze& m, int vDelayMs) : maze(m), vDelay(vDelayMs), rng(random_device{}()) {}

    void run() {
        bool playing = true;
        while (playing) {
            if (!setupRound()) {
                showMessage("Ο χάρτης χρειάζεται τουλάχιστον 3 ενωμένες κενές θέσεις.");
                return;
            }
            int winner = playRound();          // 1 = X, 2 = V, 0 = έξοδος
            if (winner == 0) return;
            if (winner == 1) scoreX++; else scoreV++;
            playing = askPlayAgain(winner);
        }
    }

private:
    const Maze& maze;
    int vDelay;
    mt19937 rng;

    Pos X{0, 0}, V{0, 0}, K{0, 0};
    vector<Pos> area;            // οι θέσεις του ενωμένου τμήματος όπου παίζουμε
    int scoreX = 0, scoreV = 0;
    Clock::time_point nextVMove, nextCupMove, roundStart;

    int randInt(int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng); }

    // Τοποθετεί X, V, K σε τυχαίες, διαφορετικές κενές θέσεις.
    // Φροντίζει να είναι όλα στο ίδιο ενωμένο κομμάτι του λαβύρινθου,
    // ώστε ο καθένας να μπορεί πράγματι να φτάσει στο κύπελλο.
    bool setupRound() {
        vector<Pos> cells = maze.emptyCells();
        shuffle(cells.begin(), cells.end(), rng);
        for (const Pos& start : cells) {
            vector<Pos> comp = maze.reachableFrom(start);
            if (comp.size() >= 3) {
                area = comp;
                shuffle(comp.begin(), comp.end(), rng);
                X = comp[0];
                V = comp[1];
                K = comp[2];
                auto now = Clock::now();
                roundStart  = now;
                nextVMove   = now + chrono::milliseconds(vDelay);
                nextCupMove = now + chrono::milliseconds(randInt(CUP_MIN_MS, CUP_MAX_MS));
                return true;
            }
        }
        return false;
    }

    // Μετακινεί το κύπελλο σε νέα τυχαία κενή θέση (όχι πάνω σε παίκτη)
    void moveCup() {
        if (area.size() <= 3) return;
        Pos p;
        do {
            p = area[randInt(0, (int)area.size() - 1)];
        } while (p == X || p == V || p == K);
        K = p;
    }

    // Επιστρέφει 1 αν νίκησε ο X, 2 αν νίκησε ο V, 0 αν ο χρήστης πάτησε Q
    int playRound() {
        while (true) {
            draw();

            // ---- Πλήκτρα παίκτη ----
            int ch = getch();
            if (ch == 'q' || ch == 'Q') return 0;
            if (ch == KEY_RESIZE) clear();

            int dr = 0, dc = 0;
            switch (ch) {
                case KEY_UP:    dr = -1; break;
                case KEY_DOWN:  dr =  1; break;
                case KEY_LEFT:  dc = -1; break;
                case KEY_RIGHT: dc =  1; break;
            }
            if (dr || dc) {
                Pos np{X.r + dr, X.c + dc};
                if (maze.isFree(np.r, np.c) && np != V) X = np;
                if (X == K) return 1;
            }

            auto now = Clock::now();

            // ---- Κίνηση V ----
            if (now >= nextVMove) {
                V = maze.nextStep(V, K, X);  // ο X λειτουργεί σαν εμπόδιο
                nextVMove = now + chrono::milliseconds(vDelay);
                if (V == K) return 2;
            }

            // ---- Αλλαγή θέσης κυπέλλου ----
            if (now >= nextCupMove) {
                moveCup();
                nextCupMove = now + chrono::milliseconds(randInt(CUP_MIN_MS, CUP_MAX_MS));
            }
        }
    }

    void draw() {
        erase();
        if (LINES < maze.rows + MAP_TOP + 2 || COLS < maze.cols) {
            mvprintw(0, 0, "Το παράθυρο είναι μικρό. Χρειάζεται %dx%d.",
                     maze.cols, maze.rows + MAP_TOP + 2);
            refresh();
            return;
        }

        auto now = Clock::now();
        long secs = chrono::duration_cast<chrono::seconds>(now - roundStart).count();
        long cupIn = chrono::duration_cast<chrono::milliseconds>(nextCupMove - now).count();
        if (cupIn < 0) cupIn = 0;

        attron(COLOR_PAIR(C_INFO) | A_BOLD);
        mvprintw(0, 0, "Σκορ  X: %d   V: %d   |   Χρόνος: %lds   |   Q = έξοδος",
                 scoreX, scoreV, secs);
        attroff(COLOR_PAIR(C_INFO) | A_BOLD);

        // Χάρτης
        for (int r = 0; r < maze.rows; r++)
            for (int c = 0; c < maze.cols; c++)
                if (maze.grid[r][c] == '*') {
                    attron(COLOR_PAIR(C_WALL));
                    mvaddch(MAP_TOP + r, c, '*');
                    attroff(COLOR_PAIR(C_WALL));
                }

        // Κύπελλο και παίκτες
        attron(COLOR_PAIR(C_CUP) | A_BOLD);
        mvaddch(MAP_TOP + K.r, K.c, 'K');
        attroff(COLOR_PAIR(C_CUP) | A_BOLD);

        attron(COLOR_PAIR(C_X) | A_BOLD);
        mvaddch(MAP_TOP + X.r, X.c, 'X');
        attroff(COLOR_PAIR(C_X) | A_BOLD);

        attron(COLOR_PAIR(C_V) | A_BOLD);
        mvaddch(MAP_TOP + V.r, V.c, 'V');
        attroff(COLOR_PAIR(C_V) | A_BOLD);

        mvprintw(MAP_TOP + maze.rows + 1, 0,
                 "X = εσύ (βελάκια)   V = υπολογιστής   K = κύπελλο (αλλάζει θέση σε ~%lds)",
                 (cupIn + 999) / 1000);
        refresh();
    }

    bool askPlayAgain(int winner) {
        draw();
        int row = MAP_TOP + maze.rows + 1;
        move(row, 0);
        clrtoeol();
        attron(A_BOLD | COLOR_PAIR(winner == 1 ? C_X : C_V));
        mvprintw(row, 0, winner == 1 ? "Μπράβο! Ο X έφτασε πρώτος στο κύπελλο!"
                                     : "Ο V έφτασε πρώτος στο κύπελλο!");
        attroff(A_BOLD | COLOR_PAIR(winner == 1 ? C_X : C_V));
        printw("   R = νέος γύρος, Q = έξοδος");
        refresh();

        timeout(-1);  // περιμένουμε πλήκτρο
        int ch;
        do {
            ch = getch();
        } while (ch != 'r' && ch != 'R' && ch != 'q' && ch != 'Q');
        timeout(20);
        flushinp();
        return ch == 'r' || ch == 'R';
    }

    void showMessage(const string& msg) {
        clear();
        mvprintw(0, 0, "%s", msg.c_str());
        mvprintw(1, 0, "Πάτησε ένα πλήκτρο...");
        timeout(-1);
        getch();
    }
};

// ---------------------------------------------------------------------------
int main(int argc, char* argv[]) {
    if (argc < 2) {
        cerr << "Χρήση: " << argv[0] << " <αρχείο_χάρτη> [καθυστέρηση_V_ms]\n";
        return 1;
    }

    Maze maze;
    string error;
    if (!maze.load(argv[1], error)) {
        cerr << error << "\n";
        return 1;
    }

    int vDelay = DEFAULT_V_MS;
    if (argc >= 3) {
        try {
            vDelay = max(30, stoi(argv[2]));
        } catch (...) {
            cerr << "Μη έγκυρη καθυστέρηση: " << argv[2] << "\n";
            return 1;
        }
    }

    setlocale(LC_ALL, "");   // για σωστή εμφάνιση ελληνικών
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    timeout(20);             // το getch δεν μπλοκάρει: ~50 καρέ/δευτ.

    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(C_WALL, COLOR_BLUE, -1);
        init_pair(C_X, COLOR_GREEN, -1);
        init_pair(C_V, COLOR_RED, -1);
        init_pair(C_CUP, COLOR_YELLOW, -1);
        init_pair(C_INFO, COLOR_CYAN, -1);
    }

    Game game(maze, vDelay);
    game.run();

    endwin();
    return 0;
}
