// ============================================================================
//  Cup Rush: αγώνας μέσα σε λαβύρινθο για το Κύπελλο K
//
//  Compile (Linux):  g++ -std=c++17 -O2 -Wall -o cup_rush cup_rush.cpp -lncursesw
//  Compile (macOS):  g++ -std=c++17 -O2 -Wall -o cup_rush cup_rush.cpp -lncurses
//
//  Τρόποι παιχνιδιού:
//    ./cup_rush maps/xartis.txt                    μόνος σου εναντίον του V
//    ./cup_rush maps/xartis.txt --local [--bot]    2 παίκτες, ίδιο πληκτρολόγιο
//    ./cup_rush maps/xartis.txt --host [PORT] [--bot]   φιλοξενία (δίκτυο)
//    ./cup_rush --join <IP> [PORT]                 σύνδεση σε παιχνίδι δικτύου
//    --speed MS : πόσα ms περιμένει ο V ανάμεσα στα βήματα (προεπιλογή 300)
//
//  Ο χάρτης είναι αρχείο κειμένου: '*' = τοίχος, ' ' (κενό) = μονοπάτι.
// ============================================================================

#include <ncurses.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <cstring>
#include <fstream>
#include <iostream>
#include <queue>
#include <random>
#include <sstream>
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
const int DEFAULT_PORT = 5555;   // θύρα για το παιχνίδι δικτύου
const int MAP_TOP      = 2;      // από ποια γραμμή της οθόνης ξεκινά ο χάρτης
const int FRAME_MS     = 15;     // καθυστέρηση ανάμεσα στα καρέ

enum ColorPair { C_WALL = 1, C_X, C_Y, C_V, C_CUP, C_INFO };
enum Who { NOBODY = 0, PX = 1, PY = 2, PV = 3 };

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

    // Διαβάζει τον χάρτη από αρχείο
    bool load(const string& filename, string& error) {
        ifstream in(filename);
        if (!in) {
            error = "Δεν μπορώ να ανοίξω το αρχείο: " + filename;
            return false;
        }
        vector<string> lines;
        string line;
        while (getline(in, line)) lines.push_back(line);
        return fromLines(lines, error);
    }

    // Φτιάχνει τον χάρτη από γραμμές κειμένου (χρησιμοποιείται και στο δίκτυο)
    bool fromLines(vector<string> lines, string& error) {
        for (string& s : lines)
            if (!s.empty() && s.back() == '\r') s.pop_back();  // αρχεία Windows
        while (!lines.empty() && lines.back().empty()) lines.pop_back();
        if (lines.empty()) {
            error = "Ο χάρτης είναι άδειος.";
            return false;
        }
        grid = lines;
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

    bool inside(int r, int c) const { return r >= 0 && r < rows && c >= 0 && c < cols; }

    // Είναι η θέση μέσα στον χάρτη και όχι τοίχος;
    bool isFree(int r, int c) const { return inside(r, c) && grid[r][c] != '*'; }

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

    // Συντομότερη διαδρομή από from σε to με BFS, αποφεύγοντας τις θέσεις blocked.
    // Επιστρέφει το επόμενο βήμα (ή from αν δεν υπάρχει διαδρομή).
    Pos nextStep(Pos from, Pos to, const vector<Pos>& blocked) const {
        if (from == to) return from;
        vector<vector<Pos>> parent(rows, vector<Pos>(cols, {-1, -1}));
        vector<vector<bool>> seen(rows, vector<bool>(cols, false));
        for (const Pos& b : blocked)
            if (inside(b.r, b.c)) seen[b.r][b.c] = true;  // σαν να είναι τοίχος
        queue<Pos> q;
        q.push(from);
        seen[from.r][from.c] = true;

        while (!q.empty()) {
            Pos p = q.front(); q.pop();
            if (p == to) break;
            for (int d = 0; d < 4; d++) {
                int nr = p.r + DR[d], nc = p.c + DC[d];
                if (!isFree(nr, nc) || seen[nr][nc]) continue;
                seen[nr][nc] = true;
                parent[nr][nc] = p;
                q.push({nr, nc});
            }
        }
        if (parent[to.r][to.c].r == -1) return from;  // δεν υπάρχει διαδρομή

        // Γυρνάμε πίσω από τον στόχο μέχρι το πρώτο βήμα μετά το from
        Pos cur = to;
        while (parent[cur.r][cur.c] != from) cur = parent[cur.r][cur.c];
        return cur;
    }
};

// ---------------------------------------------------------------------------
// Η κατάσταση του παιχνιδιού (ό,τι χρειάζεται για να σχεδιαστεί η οθόνη).
// Στο παιχνίδι δικτύου ο host τη στέλνει στον client σε κάθε καρέ.
// ---------------------------------------------------------------------------
struct State {
    Pos X{0, 0}, Y{0, 0}, V{0, 0}, K{0, 0};
    int hasY = 0, hasV = 0;
    int scoreX = 0, scoreY = 0, scoreV = 0;
    int secs = 0;      // χρόνος γύρου σε δευτερόλεπτα
    int cupIn = 0;     // ms μέχρι να μετακινηθεί το κύπελλο
    int winner = NOBODY;

    string serialize() const {
        ostringstream o;
        o << "S " << X.r << ' ' << X.c << ' ' << Y.r << ' ' << Y.c << ' '
          << V.r << ' ' << V.c << ' ' << K.r << ' ' << K.c << ' '
          << hasY << ' ' << hasV << ' ' << scoreX << ' ' << scoreY << ' '
          << scoreV << ' ' << secs << ' ' << cupIn << ' ' << winner << '\n';
        return o.str();
    }

    bool parse(const string& line) {
        istringstream in(line);
        string tag;
        State s;
        if (!(in >> tag) || tag != "S") return false;
        if (!(in >> s.X.r >> s.X.c >> s.Y.r >> s.Y.c >> s.V.r >> s.V.c >> s.K.r >> s.K.c
                 >> s.hasY >> s.hasV >> s.scoreX >> s.scoreY >> s.scoreV
                 >> s.secs >> s.cupIn >> s.winner))
            return false;
        *this = s;
        return true;
    }
};

// ---------------------------------------------------------------------------
// Η λογική του παιχνιδιού: θέσεις, κινήσεις, AI του V, κύπελλο, νικητής.
// ---------------------------------------------------------------------------
class Match {
public:
    State st;

    Match(const Maze& m, bool withY, bool withV, int vDelayMs)
        : maze(m), vDelay(vDelayMs), rng(random_device{}()) {
        st.hasY = withY;
        st.hasV = withV;
    }

    // Νέος γύρος: όλοι σε τυχαίες, διαφορετικές κενές θέσεις, στο ίδιο
    // ενωμένο κομμάτι του λαβύρινθου ώστε το κύπελλο να είναι προσβάσιμο.
    bool newRound() {
        int need = 2 + st.hasY + st.hasV;  // X, K και (ίσως) Y, V
        vector<Pos> cells = maze.emptyCells();
        shuffle(cells.begin(), cells.end(), rng);
        for (const Pos& start : cells) {
            vector<Pos> comp = maze.reachableFrom(start);
            if ((int)comp.size() < need) continue;
            area = comp;
            shuffle(comp.begin(), comp.end(), rng);
            int i = 0;
            st.X = comp[i++];
            if (st.hasY) st.Y = comp[i++];
            if (st.hasV) st.V = comp[i++];
            st.K = comp[i++];
            st.winner = NOBODY;
            st.secs = 0;
            auto now = Clock::now();
            roundStart  = now;
            nextVMove   = now + chrono::milliseconds(vDelay);
            nextCupMove = now + chrono::milliseconds(randInt(CUP_MIN_MS, CUP_MAX_MS));
            st.cupIn = (int)chrono::duration_cast<chrono::milliseconds>(nextCupMove - now).count();
            return true;
        }
        return false;
    }

    // Κίνηση ανθρώπινου παίκτη (PX ή PY)
    void tryMove(int who, int dr, int dc) {
        if (st.winner != NOBODY) return;
        if (who == PY && !st.hasY) return;
        Pos& p = (who == PX) ? st.X : st.Y;
        Pos np{p.r + dr, p.c + dc};
        if (!maze.isFree(np.r, np.c) || occupied(np, who)) return;
        p = np;
        if (p == st.K) win(who);
    }

    // Καλείται σε κάθε καρέ: κίνηση V, μετακίνηση κυπέλλου, χρόνος
    void update() {
        if (st.winner != NOBODY) return;  // ο γύρος τελείωσε, ο χρόνος «παγώνει»
        auto now = Clock::now();
        st.secs = (int)chrono::duration_cast<chrono::seconds>(now - roundStart).count();

        if (st.hasV && now >= nextVMove) {
            vector<Pos> blocked{st.X};           // οι παίκτες είναι εμπόδια για τον V
            if (st.hasY) blocked.push_back(st.Y);
            st.V = maze.nextStep(st.V, st.K, blocked);
            nextVMove = now + chrono::milliseconds(vDelay);
            if (st.V == st.K) { win(PV); return; }
        }

        if (now >= nextCupMove) {
            moveCup();
            nextCupMove = now + chrono::milliseconds(randInt(CUP_MIN_MS, CUP_MAX_MS));
        }
        st.cupIn = max(0, (int)chrono::duration_cast<chrono::milliseconds>(nextCupMove - now).count());
    }

private:
    const Maze& maze;
    int vDelay;
    mt19937 rng;
    vector<Pos> area;  // οι θέσεις του ενωμένου τμήματος όπου παίζουμε
    Clock::time_point roundStart, nextVMove, nextCupMove;

    int randInt(int lo, int hi) { return uniform_int_distribution<int>(lo, hi)(rng); }

    // Είναι η θέση πιασμένη από κάποιον άλλον εκτός από τον except;
    bool occupied(Pos p, int except) const {
        if (except != PX && p == st.X) return true;
        if (st.hasY && except != PY && p == st.Y) return true;
        if (st.hasV && except != PV && p == st.V) return true;
        return false;
    }

    void win(int who) {
        st.winner = who;
        if (who == PX) st.scoreX++;
        else if (who == PY) st.scoreY++;
        else st.scoreV++;
    }

    // Νέα τυχαία θέση για το κύπελλο (όχι πάνω σε παίκτη ούτε στην ίδια θέση)
    void moveCup() {
        int need = 2 + st.hasY + st.hasV;
        if ((int)area.size() <= need) return;
        for (int tries = 0; tries < 1000; tries++) {
            Pos p = area[randInt(0, (int)area.size() - 1)];
            if (p != st.K && !occupied(p, NOBODY)) {
                st.K = p;
                return;
            }
        }
    }
};

// ---------------------------------------------------------------------------
// Σχεδίαση οθόνης (κοινή για όλους τους τρόπους παιχνιδιού)
//   me   : ποιος είναι ο παίκτης αυτής της οθόνης (για «Κέρδισες/Έχασες»)
//   help : το κείμενο οδηγιών στο κάτω μέρος
// ---------------------------------------------------------------------------
void drawScreen(const Maze& maze, const State& s, int me, const string& help) {
    erase();
    if (LINES < maze.rows + MAP_TOP + 2 || COLS < maze.cols) {
        mvprintw(0, 0, "Το παράθυρο είναι μικρό. Χρειάζεται τουλάχιστον %dx%d.",
                 maze.cols, maze.rows + MAP_TOP + 2);
        refresh();
        return;
    }

    // Επάνω γραμμή: σκορ και χρόνος
    ostringstream top;
    top << "Σκορ  X: " << s.scoreX;
    if (s.hasY) top << "   Y: " << s.scoreY;
    if (s.hasV) top << "   V: " << s.scoreV;
    top << "   |   Χρόνος: " << s.secs << "s   |   Q = έξοδος";
    attron(COLOR_PAIR(C_INFO) | A_BOLD);
    mvprintw(0, 0, "%s", top.str().c_str());
    attroff(COLOR_PAIR(C_INFO) | A_BOLD);

    // Τοίχοι
    attron(COLOR_PAIR(C_WALL));
    for (int r = 0; r < maze.rows; r++)
        for (int c = 0; c < maze.cols; c++)
            if (maze.grid[r][c] == '*') mvaddch(MAP_TOP + r, c, '*');
    attroff(COLOR_PAIR(C_WALL));

    auto put = [&](Pos p, char ch, int color) {
        if (!maze.inside(p.r, p.c)) return;
        attron(COLOR_PAIR(color) | A_BOLD);
        mvaddch(MAP_TOP + p.r, p.c, ch);
        attroff(COLOR_PAIR(color) | A_BOLD);
    };
    put(s.K, 'K', C_CUP);
    if (s.hasV) put(s.V, 'V', C_V);
    if (s.hasY) put(s.Y, 'Y', C_Y);
    put(s.X, 'X', C_X);

    // Κάτω γραμμή: οδηγίες ή αποτέλεσμα γύρου
    int row = MAP_TOP + maze.rows + 1;
    if (s.winner == NOBODY) {
        mvprintw(row, 0, "%s   K: αλλάζει θέση σε ~%ds", help.c_str(), (s.cupIn + 999) / 1000);
    } else {
        const char* name = s.winner == PX ? "X" : s.winner == PY ? "Y" : "V";
        int color        = s.winner == PX ? C_X : s.winner == PY ? C_Y : C_V;
        string msg;
        if (me != NOBODY) msg = (s.winner == me) ? "Κέρδισες! " : "Έχασες! ";
        msg += string("Ο ") + name + " έφτασε πρώτος στο κύπελλο!";
        attron(COLOR_PAIR(color) | A_BOLD);
        mvprintw(row, 0, "%s", msg.c_str());
        attroff(COLOR_PAIR(color) | A_BOLD);
        printw("   R = νέος γύρος, Q = έξοδος");
    }
    refresh();
}

// Μήνυμα σε όλη την οθόνη· περιμένει ένα πλήκτρο
void showMessage(const string& msg) {
    erase();
    mvprintw(0, 0, "%s", msg.c_str());
    mvprintw(2, 0, "Πάτησε ένα πλήκτρο...");
    refresh();
    flushinp();
    timeout(-1);
    getch();
    timeout(0);
}

// ---------------------------------------------------------------------------
// Πλήκτρα
// ---------------------------------------------------------------------------
bool arrowDir(int ch, int& dr, int& dc) {
    switch (ch) {
        case KEY_UP:    dr = -1; dc = 0; return true;
        case KEY_DOWN:  dr =  1; dc = 0; return true;
        case KEY_LEFT:  dr = 0; dc = -1; return true;
        case KEY_RIGHT: dr = 0; dc =  1; return true;
    }
    return false;
}

bool wasdDir(int ch, int& dr, int& dc) {
    switch (ch) {
        case 'w': case 'W': dr = -1; dc = 0; return true;
        case 's': case 'S': dr =  1; dc = 0; return true;
        case 'a': case 'A': dr = 0; dc = -1; return true;
        case 'd': case 'D': dr = 0; dc =  1; return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Δίκτυο (TCP sockets). Πρωτόκολλο κειμένου, ένα μήνυμα ανά γραμμή:
//   host -> client : "CUPRUSH 1", "MAP rows cols", rows γραμμές χάρτη,
//                    μετά "S ..." (κατάσταση) σε κάθε καρέ, "BYE" στο τέλος
//   client -> host : "M U|D|L|R" (κίνηση), "R" (νέος γύρος), "Q" (έξοδος)
// Ο host είναι ο «διαιτητής»: τρέχει όλη τη λογική, ο client μόνο σχεδιάζει.
// ---------------------------------------------------------------------------
const string PROTOCOL_HELLO = "CUPRUSH 1";

void setNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void setNoDelay(int fd) {
    int yes = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
}

class Connection {
public:
    explicit Connection(int fd = -1) : fd(fd) {}
    ~Connection() { if (fd >= 0) close(fd); }
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool sendLine(const string& s) {
        size_t off = 0;
        while (off < s.size()) {
            ssize_t n = send(fd, s.data() + off, s.size() - off, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) { usleep(1000); continue; }
                return false;
            }
            off += (size_t)n;
        }
        return true;
    }

    // Διαβάζει ό,τι έχει φτάσει και επιστρέφει τις ολοκληρωμένες γραμμές.
    // Επιστρέφει false αν η σύνδεση έκλεισε.
    bool readLines(vector<string>& out) {
        char tmp[4096];
        bool open = true;
        while (true) {
            ssize_t n = recv(fd, tmp, sizeof tmp, 0);
            if (n > 0) { buf.append(tmp, (size_t)n); continue; }
            if (n == 0) { open = false; break; }  // ο άλλος έκλεισε τη σύνδεση
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            open = false;
            break;
        }
        // Επιστρέφουμε και όσες γραμμές πρόλαβαν να έρθουν πριν το κλείσιμο
        size_t pos;
        while ((pos = buf.find('\n')) != string::npos) {
            string line = buf.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            out.push_back(line);
            buf.erase(0, pos + 1);
        }
        return open;
    }

private:
    int fd;
    string buf;
};

// Οι διευθύνσεις IPv4 αυτού του υπολογιστή (για να τις δώσεις στον φίλο σου)
vector<string> localAddresses() {
    vector<string> result;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return result;
    for (ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        char ip[INET_ADDRSTRLEN];
        auto* sin = (sockaddr_in*)a->ifa_addr;
        inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof ip);
        if (string(ip) != "127.0.0.1") result.push_back(ip);
    }
    freeifaddrs(list);
    return result;
}

int makeListener(int port, string& error) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { error = "Αποτυχία δημιουργίας socket."; return -1; }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (sockaddr*)&addr, sizeof addr) < 0) {
        error = "Η θύρα " + to_string(port) + " δεν είναι διαθέσιμη (" + strerror(errno) + ").";
        close(fd);
        return -1;
    }
    if (listen(fd, 1) < 0) {
        error = "Αποτυχία listen.";
        close(fd);
        return -1;
    }
    setNonBlocking(fd);
    return fd;
}

int connectTo(const string& host, int port, string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int rc = getaddrinfo(host.c_str(), to_string(port).c_str(), &hints, &res);
    if (rc != 0) {
        error = "Δεν βρέθηκε ο υπολογιστής " + host + " (" + gai_strerror(rc) + ").";
        return -1;
    }
    int fd = -1;
    for (addrinfo* p = res; p; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) error = "Δεν έγινε σύνδεση στο " + host + ":" + to_string(port) +
                        ". Έχει ξεκινήσει ο host με --host;";
    return fd;
}

// ---------------------------------------------------------------------------
// Ρυθμίσεις από τη γραμμή εντολών
// ---------------------------------------------------------------------------
enum Mode { SOLO, LOCAL, HOST, JOIN };

struct Options {
    Mode mode = SOLO;
    string mapFile;
    string host;
    int port = DEFAULT_PORT;
    int speed = DEFAULT_V_MS;
    int bot = -1;  // -1 = προεπιλογή του τρόπου, 0 = όχι, 1 = ναι
};

void printUsage(const char* prog) {
    cerr << "Χρήση:\n"
         << "  " << prog << " <χάρτης> [--speed MS]                       μόνος σου εναντίον του V\n"
         << "  " << prog << " <χάρτης> --local [--bot] [--speed MS]       2 παίκτες, ίδιο πληκτρολόγιο\n"
         << "  " << prog << " <χάρτης> --host [PORT] [--bot] [--speed MS] φιλοξενία παιχνιδιού δικτύου\n"
         << "  " << prog << " --join <IP> [PORT]                          σύνδεση σε παιχνίδι δικτύου\n\n"
         << "  --bot      προσθέτει τον V (υπολογιστή) στο παιχνίδι 2 παικτών\n"
         << "  --no-bot   χωρίς V\n"
         << "  --speed MS καθυστέρηση του V ανά βήμα σε ms (προεπιλογή " << DEFAULT_V_MS << ")\n"
         << "  PORT       θύρα δικτύου (προεπιλογή " << DEFAULT_PORT << ")\n";
}

bool isNumber(const string& s) {
    return !s.empty() && all_of(s.begin(), s.end(), [](char c) { return isdigit((unsigned char)c); });
}

bool parseArgs(int argc, char* argv[], Options& o, string& error) {
    vector<string> positional;
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        auto nextIsNumber = [&]() { return i + 1 < argc && isNumber(argv[i + 1]); };
        if (a == "-h" || a == "--help") { error = ""; return false; }
        else if (a == "--local") o.mode = LOCAL;
        else if (a == "--bot") o.bot = 1;
        else if (a == "--no-bot") o.bot = 0;
        else if (a == "--speed") {
            if (!nextIsNumber()) { error = "Το --speed θέλει αριθμό (ms)."; return false; }
            o.speed = max(30, stoi(argv[++i]));
        }
        else if (a == "--host") {
            o.mode = HOST;
            if (nextIsNumber()) o.port = stoi(argv[++i]);
        }
        else if (a == "--join") {
            o.mode = JOIN;
            if (i + 1 >= argc) { error = "Το --join θέλει διεύθυνση IP."; return false; }
            o.host = argv[++i];
            if (nextIsNumber()) o.port = stoi(argv[++i]);
        }
        else if (a.size() > 1 && a[0] == '-') { error = "Άγνωστη επιλογή: " + a; return false; }
        else positional.push_back(a);
    }

    if (!positional.empty()) o.mapFile = positional[0];
    if (positional.size() >= 2 && isNumber(positional[1]))      // συμβατότητα με την
        o.speed = max(30, stoi(positional[1]));                 // παλιά μορφή: <χάρτης> <ms>

    if (o.mode != JOIN && o.mapFile.empty()) { error = "Λείπει το αρχείο του χάρτη."; return false; }
    if (o.port < 1 || o.port > 65535) { error = "Μη έγκυρη θύρα."; return false; }

    if (o.mode == SOLO) o.bot = 1;           // μόνος σου: ο V είναι πάντα αντίπαλος
    else if (o.bot == -1) o.bot = 0;         // 2 παίκτες: χωρίς V, εκτός αν δοθεί --bot
    return true;
}

// ---------------------------------------------------------------------------
// Τρόπος 1 & 2: μόνος σου ή 2 παίκτες στο ίδιο πληκτρολόγιο
// ---------------------------------------------------------------------------
void runLocal(const Maze& maze, const Options& o) {
    bool twoPlayers = (o.mode == LOCAL);
    Match match(maze, twoPlayers, o.bot == 1, o.speed);
    if (!match.newRound()) {
        showMessage("Ο χάρτης δεν έχει αρκετές ενωμένες κενές θέσεις.");
        return;
    }

    string help;
    int me;
    if (twoPlayers) {
        help = o.bot ? "X: βελάκια   Y: WASD   V: υπολογιστής" : "X: βελάκια   Y: WASD";
        me = NOBODY;
    } else {
        help = "X = εσύ (βελάκια)   V = υπολογιστής";
        me = PX;
    }

    while (true) {
        int ch;
        while ((ch = getch()) != ERR) {
            int dr, dc;
            if (ch == 'q' || ch == 'Q') return;
            if (ch == KEY_RESIZE) clear();
            else if ((ch == 'r' || ch == 'R') && match.st.winner != NOBODY) match.newRound();
            else if (arrowDir(ch, dr, dc)) match.tryMove(PX, dr, dc);
            else if (wasdDir(ch, dr, dc)) match.tryMove(twoPlayers ? PY : PX, dr, dc);
        }
        match.update();
        drawScreen(maze, match.st, me, help);
        napms(FRAME_MS);
    }
}

// ---------------------------------------------------------------------------
// Τρόπος 3: host (φιλοξενεί το παιχνίδι, είναι ο X)
// ---------------------------------------------------------------------------
void runHost(const Maze& maze, const Options& o) {
    string error;
    int lfd = makeListener(o.port, error);
    if (lfd < 0) { showMessage(error); return; }

    // Αναμονή για τον δεύτερο παίκτη
    vector<string> ips = localAddresses();
    int cfd = -1;
    while (cfd < 0) {
        erase();
        attron(COLOR_PAIR(C_INFO) | A_BOLD);
        mvprintw(0, 0, "Cup Rush: παιχνίδι δικτύου");
        attroff(COLOR_PAIR(C_INFO) | A_BOLD);
        mvprintw(2, 0, "Περιμένω τον δεύτερο παίκτη στη θύρα %d...", o.port);
        mvprintw(4, 0, "Ο φίλος σου τρέχει:");
        int row = 5;
        if (ips.empty()) {
            mvprintw(row++, 2, "./cup_rush --join <IP του υπολογιστή σου> %d", o.port);
        }
        for (const string& ip : ips) mvprintw(row++, 2, "./cup_rush --join %s %d", ip.c_str(), o.port);
        mvprintw(row + 1, 0, "Q = ακύρωση");
        refresh();

        int ch = getch();
        if (ch == 'q' || ch == 'Q') { close(lfd); return; }
        cfd = accept(lfd, nullptr, nullptr);
        if (cfd < 0) napms(50);
    }
    close(lfd);
    setNonBlocking(cfd);
    setNoDelay(cfd);
    Connection conn(cfd);

    // Αποστολή χάρτη
    ostringstream hello;
    hello << PROTOCOL_HELLO << "\n" << "MAP " << maze.rows << ' ' << maze.cols << "\n";
    for (const string& line : maze.grid) hello << line << "\n";
    if (!conn.sendLine(hello.str())) { showMessage("Η σύνδεση χάθηκε."); return; }

    Match match(maze, true, o.bot == 1, o.speed);
    if (!match.newRound()) {
        conn.sendLine("BYE\n");
        showMessage("Ο χάρτης δεν έχει αρκετές ενωμένες κενές θέσεις.");
        return;
    }
    string help = o.bot ? "Είσαι ο X (βελάκια/WASD)   Y: φίλος σου   V: υπολογιστής"
                        : "Είσαι ο X (βελάκια/WASD)   Y: φίλος σου";

    while (true) {
        // Πλήκτρα του host
        int ch;
        while ((ch = getch()) != ERR) {
            int dr, dc;
            if (ch == 'q' || ch == 'Q') { conn.sendLine("BYE\n"); return; }
            if (ch == KEY_RESIZE) clear();
            else if ((ch == 'r' || ch == 'R') && match.st.winner != NOBODY) match.newRound();
            else if (arrowDir(ch, dr, dc) || wasdDir(ch, dr, dc)) match.tryMove(PX, dr, dc);
        }

        // Μηνύματα από τον client
        vector<string> lines;
        bool alive = conn.readLines(lines);
        for (const string& line : lines) {
            if (line == "Q") { showMessage("Ο άλλος παίκτης αποχώρησε."); return; }
            if (line == "R" && match.st.winner != NOBODY) match.newRound();
            if (line.size() == 3 && line[0] == 'M') {
                switch (line[2]) {
                    case 'U': match.tryMove(PY, -1, 0); break;
                    case 'D': match.tryMove(PY,  1, 0); break;
                    case 'L': match.tryMove(PY, 0, -1); break;
                    case 'R': match.tryMove(PY, 0,  1); break;
                }
            }
        }
        if (!alive) { showMessage("Ο άλλος παίκτης αποσυνδέθηκε."); return; }

        match.update();
        if (!conn.sendLine(match.st.serialize())) { showMessage("Ο άλλος παίκτης αποσυνδέθηκε."); return; }
        drawScreen(maze, match.st, PX, help);
        napms(FRAME_MS);
    }
}

// ---------------------------------------------------------------------------
// Τρόπος 4: client (συνδέεται στον host, είναι ο Y)
// Η σύνδεση και η λήψη του χάρτη γίνονται πριν ανοίξει η ncurses.
// ---------------------------------------------------------------------------
void runClient(Connection& conn, const Maze& maze, vector<string> pending) {
    State st;
    bool haveState = false;
    const string help = "Είσαι ο Y (βελάκια/WASD)";

    while (true) {
        int ch;
        while ((ch = getch()) != ERR) {
            int dr, dc;
            if (ch == 'q' || ch == 'Q') { conn.sendLine("Q\n"); return; }
            if (ch == KEY_RESIZE) clear();
            else if (ch == 'r' || ch == 'R') conn.sendLine("R\n");
            else if (arrowDir(ch, dr, dc) || wasdDir(ch, dr, dc)) {
                char d = dr < 0 ? 'U' : dr > 0 ? 'D' : dc < 0 ? 'L' : 'R';
                conn.sendLine(string("M ") + d + "\n");
            }
        }

        vector<string> lines;
        lines.swap(pending);  // (όχι std::move: η ncurses έχει μακροεντολή move)
        bool alive = conn.readLines(lines);
        for (const string& line : lines) {
            if (line == "BYE") { showMessage("Ο host τερμάτισε το παιχνίδι."); return; }
            if (st.parse(line)) haveState = true;
        }
        if (!alive) { showMessage("Η σύνδεση με τον host χάθηκε."); return; }

        if (haveState) {
            drawScreen(maze, st, PY, help);
        } else {
            erase();
            mvprintw(0, 0, "Σύνδεση... (Q = έξοδος)");
            refresh();
        }
        napms(FRAME_MS);
    }
}

// Λαμβάνει τον χάρτη από τον host (περιμένει έως 5 δευτερόλεπτα)
bool receiveMap(Connection& conn, Maze& maze, vector<string>& pending, string& error) {
    vector<string> lines;
    auto deadline = Clock::now() + chrono::seconds(5);
    while (Clock::now() < deadline) {
        if (!conn.readLines(lines)) { error = "Ο host έκλεισε τη σύνδεση."; return false; }
        if (lines.size() >= 2) {
            if (lines[0] != PROTOCOL_HELLO) { error = "Ο host δεν είναι παιχνίδι Cup Rush."; return false; }
            int rows = 0, cols = 0;
            if (sscanf(lines[1].c_str(), "MAP %d %d", &rows, &cols) != 2 || rows <= 0 || cols <= 0) {
                error = "Λάθος δεδομένα χάρτη από τον host.";
                return false;
            }
            if ((int)lines.size() >= 2 + rows) {
                vector<string> mapLines(lines.begin() + 2, lines.begin() + 2 + rows);
                pending.assign(lines.begin() + 2 + rows, lines.end());
                return maze.fromLines(mapLines, error);
            }
        }
        usleep(10000);
    }
    error = "Ο host δεν απάντησε.";
    return false;
}

// ---------------------------------------------------------------------------
void initCurses() {
    setlocale(LC_ALL, "");   // για σωστή εμφάνιση ελληνικών
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    timeout(0);              // το getch δεν μπλοκάρει
    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(C_WALL, COLOR_BLUE, -1);
        init_pair(C_X, COLOR_GREEN, -1);
        init_pair(C_Y, COLOR_MAGENTA, -1);
        init_pair(C_V, COLOR_RED, -1);
        init_pair(C_CUP, COLOR_YELLOW, -1);
        init_pair(C_INFO, COLOR_CYAN, -1);
    }
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);  // να μην «σκάει» το πρόγραμμα αν κοπεί η σύνδεση
    setlocale(LC_ALL, "");

    Options o;
    string error;
    if (!parseArgs(argc, argv, o, error)) {
        if (!error.empty()) cerr << error << "\n\n";
        printUsage(argv[0]);
        return error.empty() ? 0 : 1;
    }

    if (o.mode == JOIN) {
        Maze maze;
        vector<string> pending;
        cout << "Σύνδεση στο " << o.host << ":" << o.port << "..." << endl;
        int fd = connectTo(o.host, o.port, error);
        if (fd < 0) { cerr << error << "\n"; return 1; }
        setNonBlocking(fd);
        setNoDelay(fd);
        Connection conn(fd);
        if (!receiveMap(conn, maze, pending, error)) { cerr << error << "\n"; return 1; }
        initCurses();
        runClient(conn, maze, pending);
        endwin();
        return 0;
    }

    Maze maze;
    if (!maze.load(o.mapFile, error)) {
        cerr << error << "\n";
        return 1;
    }

    initCurses();
    if (o.mode == HOST) runHost(maze, o);
    else runLocal(maze, o);
    endwin();
    return 0;
}
