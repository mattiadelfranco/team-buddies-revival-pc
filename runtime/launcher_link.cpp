// launcher_link.cpp - the launcher's ONLINE page and a game it started in the background (launcher/online.cpp).
// --background: the game boots without showing its window and without sound, runs the waiting room as usual
// (netplay.cpp) and shows its window when the session's match begins (its first lockstep frame).
// --control PORT: every 250 ms (and at once when it changes) the waiting room's state goes as one line of text to
// 127.0.0.1:PORT, the launcher's socket; the launcher answers with commands: "start" (the host's START), "leave"
// (the waiting room or the session), "emote N". Only datagrams from 127.0.0.1:PORT are read.
// State line: "TBROOM 1 stage=N host=0|1 quick=0|1 code=ABCDE count=N me=N slots=N percent=N start=0|1
// playing=0|1 slot=a,b,c,d,e,f ping=a,b,c,d,e,f error=text" (error last: the rest of the line).
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "psx.h"
#include "platform_common.h"

#ifdef _WIN32
typedef SOCKET LinkSock;
static const LinkSock NO_SOCK = INVALID_SOCKET;
static void sock_close(LinkSock s) { closesocket(s); }
#else
typedef int LinkSock;
static const LinkSock NO_SOCK = -1;
static void sock_close(LinkSock s) { close(s); }
#endif

namespace {
bool s_background = false;   // the window is not shown yet
LinkSock s_sock = NO_SOCK;
sockaddr_in s_to = {};
std::string s_last;          // the state line sent last
long long s_sent_ms = 0;

long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string state_line() {
    const LobbyInfo L = netplay_lobby();
    const bool playing = netplay_active() && !s_background;
    char head[256];
    snprintf(head, sizeof head, "TBROOM 1 stage=%d host=%d quick=%d code=%s count=%d me=%d slots=%d percent=%d start=%d playing=%d",
             (int)L.stage, L.host ? 1 : 0, L.quick ? 1 : 0, L.code.empty() ? "-" : L.code.c_str(), L.count, L.me, L.slots,
             L.percent, L.can_start ? 1 : 0, playing ? 1 : 0);
    std::string s = head;
    s += " slot=";
    for (int k = 0; k < 6; k++) s += std::to_string(L.slot[k]) + (k < 5 ? "," : "");
    s += " ping=";
    for (int k = 0; k < 6; k++) s += std::to_string(L.ping[k]) + (k < 5 ? "," : "");
    std::string err = L.error.empty() ? L.note : L.error;
    for (char& ch : err) if (ch == '\n' || ch == '\r') ch = ' ';
    s += " error=" + err;
    return s;
}

void command(const std::string& c) {
    plog("launcher: %s\n", c.c_str());
    if (c == "start") netplay_lobby_start();
    else if (c == "leave") {
        if (netplay_lobby().stage != LOBBY_OFF) netplay_lobby_leave(); // --exit-after-session: the game ends
        else if (!netplay_leave()) platform_request_quit();
    } else if (c.compare(0, 6, "emote ") == 0) netplay_emote(atoi(c.c_str() + 6));
}
} // namespace

void launcher_link_start(int argc, char** argv) {
    int port = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--background")) s_background = true;
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) port = atoi(argv[++i]);
    }
    if (port <= 0 || port > 65535) return;
#ifdef _WIN32
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return;
#endif
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock == NO_SOCK) return;
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s_sock, FIONBIO, &nb);
#else
    fcntl(s_sock, F_SETFL, fcntl(s_sock, F_GETFL, 0) | O_NONBLOCK);
#endif
    s_to.sin_family = AF_INET;
    s_to.sin_port = htons((u16)port);
    s_to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    plog("launcher: the waiting room goes to the launcher (port %d)%s\n", port, s_background ? ", the window waits for the match" : "");
}

bool launcher_background() { return s_background; }

// every frame, on the game thread: the window once the match begins; the state out, the commands in
void launcher_link_tick() {
    if (s_background && netplay_active() && !netplay_warping()) {
        s_background = false;
        plog("launcher: the match begins: the window shows\n");
        platform_show_window();
    }
    if (s_sock == NO_SOCK) return;
    char buf[256];
    for (;;) {
        sockaddr_in from = {};
        socklen_t fl = sizeof from;
        const int n = (int)recvfrom(s_sock, buf, sizeof buf - 1, 0, (sockaddr*)&from, &fl);
        if (n <= 0) break;
        if (from.sin_addr.s_addr != s_to.sin_addr.s_addr || from.sin_port != s_to.sin_port) continue;
        buf[n] = 0;
        command(buf);
    }
    const std::string s = state_line();
    const long long t = now_ms();
    if (s == s_last && t - s_sent_ms < 250) return;
    s_last = s;
    s_sent_ms = t;
    sendto(s_sock, s.data(), (int)s.size(), 0, (const sockaddr*)&s_to, sizeof s_to);
}
