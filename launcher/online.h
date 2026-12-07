// online.h - the launcher's ONLINE page asks the matchmaking server (server/tbmatch, protocol in
// server/tbmatch_proto.h) for its listed rooms, as the game's ROOM LIST does (runtime/netplay.cpp): LIST every 2 s
// from a thread of its own while the page is open, answered with ROOMS. Joining, creating and Quick Match are the
// game's: the launcher starts it with --code, --listed, --room or --quick.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum OnlineState { ONL_OFF, ONL_ASKING, ONL_OK, ONL_NO_ANSWER, ONL_NO_SERVER };
struct OnlineRoom {
    std::string code; // 5 letters of tbm::CODE_ALPHABET
    int players = 0;
};
struct OnlineList {
    OnlineState state = ONL_OFF;
    int total = 0;                 // listed rooms this game could join (more than rooms: not all fit in one answer)
    std::vector<OnlineRoom> rooms; // the fullest first
};

// server: match_server of teambuddies.ini (host name or IPv4, optionally :port); build and disc: the game's own
// fingerprints (--online-ids), which the server matches. Stops a list that runs. on_change: called from the list's
// thread when the answer changes.
void online_list_start(const std::string& server, uint64_t build, uint64_t disc, void (*on_change)());
void online_list_stop();
OnlineList online_list(); // a copy, any time
