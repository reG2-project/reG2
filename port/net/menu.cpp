// port/net (port/docs/netcode.md, "Playing"): the frontend's MULTIPLAYER pages. The main menu gets "Multiplayer" with a
// BETA tag (between options and quit); its page offers QUICK PLAY, JOIN BY ADDRESS, BROWSE GAMES (the coordinator's
// list, server_list.cpp), HOST A GAME (a server started as a child process, host.cpp, then joined at 127.0.0.1) and the
// player's name. A game with a password asks for it before the join. A join runs in the background (NetMenu_Join,
// NetMenu_Poll) on a page with its steps; a failure shows a page with one sentence and what to do next. Once the server
// welcomes us the network game is set up as the command line's --connect does, and the frontend boots it as it boots a
// level (Booting_Map_2). The pages are one of the frontend's unused ones (13): the game draws and moves through the
// options, this file sets them each frame (Refresh), takes the input (gPortFrontendInput) and draws the rest
// (gPortFrontendDraw). The settings are kept in gta2_registry.ini, beside the game's own network settings.
#include "core/player_limit.hpp"
#include "host.hpp"
#include "maps.hpp"
#include "net_main.hpp"
#include "server_list.hpp"
#include "core/protocol.hpp"
#include "port/src/menu.hpp"
#include "port/src/net_hooks.hpp"
#include "port/src/options_menu.hpp"
#include "port/src/prompts.hpp"
#include "port/src/settings.hpp"
#include "Source/Draw.hpp"
#include "Source/Frontend.hpp"
#include "Source/SoundObject.hpp"
#include "Source/winmain.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <ctype.h>
#include <dinput.h>
#include <string>
#include <string.h>
#include <vector>
#if defined(SDL_PLATFORM_ANDROID)
    #include "port/src/touch_controls.hpp"
SDL_Window* port_MainSDLWindow();
#endif

EXTERN_GLOBAL(HINSTANCE, gHInstance);
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest);
void port_SetTyping(bool on); // compat/src/dinput.cpp: SDL's text input, the on-screen keyboard where there is one
std::string port_TakeTyped(); // what was typed since, in order: '\b' a deletion, '\r' the on-screen keyboard closed
int port_KeyLetter(int dik); // compat/src/dinput.cpp: the letter a key has in the keyboard's layout, 0 for none
EXTERN_GLOBAL(SoundObject, snd1); // the frontend's sound: 1 up, 2 down, 5 enter, 6 back, 7 a key, 8 a deletion

namespace
{
const u16 kPage = MENUPAGE_13; // 12 is the options's (port/src/options_menu.cpp)
const u16 kNoTarget = 268; // an ENTERABLE option's target the game does nothing for (UpdatePageFromUserInput)
#if defined(SDL_PLATFORM_EMSCRIPTEN) || defined(SDL_PLATFORM_ANDROID)
const bool kCanHost = false; // no processes for a server to run in
#else
const bool kCanHost = true;
#endif

// The panel right of the picture: its title in the small font, then the content, the hint near the bottom where the
// Rockstar logo (x 560 and on, from y 400) leaves it 250 wide
const s32 kLeft = 300;
const s32 kTitleY = 175, kTopY = 195;
const s32 kHintY = 405, kHintWidth = 250;
const s32 kOptionStep = 23, kSmallStep = 15;
const int kRows = 6; // games shown at once
const s32 kRowStep = 32; // a game's two lines: its name and players in the normal font, its map, mode and ping in the small one
const char* const kDiscordUrl = "https://discord.gg/BTdbHvQWsd";
const char* const kDiscordText = "Play with us on Discord";
const s32 kDiscordY = 456; // Discord's line at the bottom, left of the Rockstar logo, in the small font
const char* const kIssuesUrl = "https://github.com/reG2-project/reG2/issues";
const char* const kNoticeText = "Multiplayer is very early, so expect bugs. Your feedback helps a lot. Tell us what you find on Discord or GitHub.";
const char* const kHostingHelpUrl = "https://github.com/reG2-project/reG2/blob/main/port/docs/hosting.md";

enum Page
{
    kMainPage,
    kAddressPage,
    kPasswordPage,
    kListPage,
    kHostPage,
    kProgressPage,
    kErrorPage,
};

// What an option does
enum Id
{
    kQuickPlay,
    kJoinAddress,
    kBrowse,
    kHost,
    kName,
    kBack,
    kAddressField,
    kJoin,
    kPasswordField,
    kJoinPassword,
    kVisibility,
    kHostPassword,
    kMode,
    kMap,
    kPlayers,
    kBots,
    kGameName,
    kStart,
    kCancel,
    kRefresh,
    kTryAgain,
    kReconnect,
    kRetryHost,
    kPlayHosted,
    kHostingHelp,
    kBackToMain,
    kDiscord,
    kRow, // kRow + n: the nth game shown
};

struct Option
{
    int id;
    std::string label;
    std::string value; // right-aligned on its line
};

// A page as shown this frame: the game draws the options, DrawPage the rest
struct Screen
{
    std::string title, text, hint;
    s32 block = 0; // room between the text and the options for the page's own drawing (cells, rows)
    std::vector<Option> options;
    std::vector<s32> ys; // the options', as Layout placed them
    s32 blockY = kTopY;
};

// A failure: one sentence and what to do next
struct Error
{
    std::string title, text, hint;
    std::vector<int> actions;
};

// What a join was, for TRY AGAIN and RECONNECT
struct Target
{
    std::string address; // host[:port]
    std::string title; // the game's name, empty if unknown
    std::string password; // what the player typed when the game asked
};

Page gPage = kMainPage;
Page gFrom = kMainPage; // where BACK goes from a join's or a failure's page
Screen gScreen;
Error gError;
Target gTarget;
std::string gAddress, gName, gTitle;
std::string gPassword; // the password page's field, for gTarget
std::string gHostPassword; // the host page's, never saved
bool gWrongPassword; // the password page says the last one was wrong
bool gPublic = true;
int gMode = 1; // 1 frags, 2 points, 3 tag
std::vector<std::string> gMaps; // "" (every map in turn), then data/'s maps by name (net::DataMaps)
std::vector<std::string> gMapTitles;
std::vector<int> gMapPlayers;
size_t gMap;
int gPlayers = 6, gBots;
size_t gFirst; // the list's first game shown
// The join under way: quick play's list, our server starting, the connection
bool gQuick, gStarting, gHosting, gJoining;
Uint64 gHostStartMs; // our server's start: past kHostCheckMs, it is joined whatever the reachability check says
const Uint64 kHostCheckMs = 15000;
bool gNotice; // the early multiplayer notice over the main page, until it's closed
u16 gNoticeOption; // the main page's selection under the notice, kept from the pointer
int gNoticeButton; // the notice's button selected (NoticeButton)
bool gNoRoom; // quick play found no game with room: the list says so
Uint64 gQuickFetchedMs; // quick play: when the list came, its pings awaited a little
int gEditing = -1; // the option typed into (kName, kAddressField, kPasswordField, kGameName, kHostPassword), or -1
std::string gBefore; // the field as it was: Esc gives it back
unsigned gBlink;
int gLastOption = -1; // the list's selection last frame: a tap on another row selects it, a tap on it joins
char gPrevKeys[256];

const char* const kSettings = "SOFTWARE\\DMA Design Ltd\\GTA2\\Network";

std::string Load(const char* name)
{
    HKEY key;
    char text[64] = {};
    DWORD size = sizeof(text) - 1;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, kSettings, 0, KEY_ALL_ACCESS, &key) != ERROR_SUCCESS)
    {
        return "";
    }
    if (RegQueryValueExA(key, name, 0, 0, (LPBYTE)text, &size) != ERROR_SUCCESS)
    {
        text[0] = 0;
    }
    RegCloseKey(key);
    return text;
}

void Save()
{
    HKEY key;
    DWORD disposition;
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, kSettings, 0, 0, 0, KEY_ALL_ACCESS, 0, &key, &disposition) != ERROR_SUCCESS)
    {
        return;
    }
    const std::string values[][2] = {{"ServerAddress", gAddress},
                                      {"PlayerName", gName}, // the game's own
                                      {"HostMap", gMaps.empty() ? "" : gMaps[gMap]},
                                      {"HostPlayers", std::to_string(gPlayers)},
                                      {"HostBots", std::to_string(gBots)},
                                      {"HostTitle", gTitle},
                                      {"HostPublic", gPublic ? "1" : "0"},
                                      {"HostMode", std::to_string(gMode)}};
    for (const auto& value : values)
    {
        RegSetValueExA(key, value[0].c_str(), 0, REG_SZ, (const BYTE*)value[1].c_str(), (DWORD)value[1].size() + 1);
    }
    RegCloseKey(key);
}

// Into one of the frontend's 50-character labels, in capitals. By hand, not with the C library's wide functions or
// strings: the game's wchar_t is 2 bytes (-fshort-wchar), the library's 4
void SetText(wchar_t* out, const std::string& text)
{
    size_t n = 0;
    for (; n < text.size() && n < 49; n++)
    {
        out[n] = (wchar_t)(unsigned char)toupper((unsigned char)text[n]);
    }
    out[n] = 0;
}

s32 Width(const std::string& text, u16 font)
{
    wchar_t wide[50];
    SetText(wide, text);
    return Frontend::GetMaxTextWidth(wide, font);
}

std::string Upper(std::string text)
{
    for (char& c : text)
    {
        c = (char)toupper((unsigned char)c);
    }
    return text;
}

// The panel's right edge: the frame's, or on Android short of the touch controls' OK and BACK
s32 Right()
{
#if defined(SDL_PLATFORM_ANDROID)
    return std::min(630, (s32)PortTouch::MenuButtonsLeft() - 6);
#else
    return 630;
#endif
}

// <text> in lines no wider than <width> in <font>, a word wider than a line (an address) cut where it stops fitting
std::vector<std::string> Wrap(const std::string& text, u16 font, s32 width)
{
    std::vector<std::string> lines;
    std::string line;
    size_t at = 0;
    while (at < text.size())
    {
        const size_t space = text.find(' ', at);
        std::string word = text.substr(at, space == std::string::npos ? std::string::npos : space - at);
        at = space == std::string::npos ? text.size() : space + 1;
        while (!word.empty())
        {
            const std::string longer = line.empty() ? word : line + " " + word;
            if (Width(longer, font) <= width)
            {
                line = longer;
                word.clear();
            }
            else if (!line.empty())
            {
                lines.push_back(line);
                line.clear();
            }
            else
            {
                size_t n = word.size() - 1;
                while (n > 1 && Width(word.substr(0, n), font) > width)
                {
                    n--;
                }
                lines.push_back(word.substr(0, n));
                word.erase(0, n);
            }
        }
    }
    if (!line.empty())
    {
        lines.push_back(line);
    }
    return lines;
}

// --- Fields

std::string& Field(int id)
{
    return id == kAddressField    ? gAddress
           : id == kGameName      ? gTitle
           : id == kPasswordField ? gPassword
           : id == kHostPassword  ? gHostPassword
                                  : gName;
}

size_t MaxLength(int id)
{
    return id == kAddressField ? 40 : id == kGameName ? 20 : id == kPasswordField || id == kHostPassword ? 16 : 15;
}

// Whether c can go in the field: what its font has a width for
bool Allowed(int id, char c)
{
    const bool common = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    return common || (id == kGameName ? c == '_' || c == ' ' || c == '\'' : id == kAddressField ? c == '.' || c == ':' : c == '_');
}

void Add(int id, char typed)
{
    std::string& text = Field(id);
    const char c = (char)toupper((unsigned char)typed);
    if (Allowed(id, c) && text.size() < MaxLength(id))
    {
        text += c;
        snd1.mObjectType = 7;
    }
}

void Erase(int id)
{
    std::string& text = Field(id);
    if (!text.empty())
    {
        text.erase(text.size() - 1);
        snd1.mObjectType = 8;
    }
}

// The pad's typing, as the player name's (PortOptionsMenu::UpdateNameEntry): up and down change the last character,
// right adds one, left (and X) removes one
void PadKey(int id, int k)
{
    std::string& text = Field(id);
    const std::string set = id == kGameName       ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_ '"
                            : id == kAddressField ? "0123456789.:ABCDEFGHIJKLMNOPQRSTUVWXYZ-"
                                                  : "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    if (k == DIK_LEFT || k == DIK_DELETE)
    {
        Erase(id);
        return;
    }
    if (text.empty() || (k == DIK_RIGHT && text.size() < MaxLength(id)))
    {
        text += text.empty() ? set[0] : text.back();
    }
    else if (k == DIK_UP || k == DIK_DOWN)
    {
        const size_t at = set.find(text.back());
        const size_t n = set.size();
        text.back() = set[at == std::string::npos ? 0 : (at + (k == DIK_UP ? 1 : n - 1)) % n];
    }
    snd1.mObjectType = 7;
}

// The platform's paste shortcut (Ctrl, Cmd on macOS, held as the game's keys, with the V of the keyboard's layout):
// the clipboard's characters the field can take, the others left out
void Paste(int id, int k)
{
#if defined(SDL_PLATFORM_APPLE)
    const bool held = (gPrevKeys[DIK_LWIN] | gPrevKeys[DIK_RWIN]) & 0x80;
#else
    const bool held = (gPrevKeys[DIK_LCONTROL] | gPrevKeys[DIK_RCONTROL]) & 0x80;
#endif
    if (!held || port_KeyLetter(k) != 'V')
    {
        return;
    }
    char* clip = SDL_GetClipboardText();
    for (const char* p = clip; p && *p; p++)
    {
        Add(id, *p);
    }
    SDL_free(clip);
}

// --- Pages

std::string ModeName(int mode)
{
    return mode == 3 ? "Tag" : mode == 2 ? "Points" : "Frags";
}

// The small font draws ':' as ';': an address's port written out
std::string Title(const Target& t)
{
    const size_t colon = t.address.rfind(':');
    const std::string address = colon == std::string::npos ? t.address : t.address.substr(0, colon) + " port " + t.address.substr(colon + 1);
    return t.title.empty() ? address : t.title;
}

// A step of a join or a start, on a line of its own: done (1), under way (0) or to come (-1)
std::string Step(int state, const std::string& text)
{
    return std::string(state > 0 ? "+" : state == 0 ? ">" : "-") + text + "\n";
}

Screen Build(const MenuPage& page)
{
    Screen s;
    const int selected = page.mCurrentOptionIdx < gScreen.options.size() ? gScreen.options[page.mCurrentOptionIdx].id : -1;
    switch (gPage)
    {
        case kMainPage:
            s.title = "Multiplayer";
            s.options = {{kQuickPlay, "Quick play", ""}, {kBrowse, "Browse games", ""}, {kJoinAddress, "Join by address", ""}};
            if (kCanHost)
            {
                s.options.push_back({kHost, "Host a game", ""});
            }
            s.options.push_back({kName, "Name", gName});
            s.options.push_back({kDiscord, "", ""});
            s.hint = selected == kJoinAddress ? "A game's IP address, from your friend or on your network."
                     : selected == kBrowse   ? "Every public game, with its map, mode and ping."
                     : selected == kHost     ? "Starts a game on this computer, public or private."
                     : selected == kName     ? (gEditing == kName ? "Press Enter to keep it, Esc to cancel." : "Your name in the game. Press Enter to change it.")
                     : selected == kDiscord  ? "Opens our Discord, where players meet and report bugs."
                                             : "Jumps into the public game with the most players and room left.";
            break;
        case kAddressPage:
            s.title = "Join by address";
            s.text = "Type an address: an IP, a machine's name, a port if needed";
            s.options = {{kAddressField, "", ""}, {kJoin, "Join", ""}, {kBack, "Back", ""}};
            s.hint = "The host sees it on their screen. The port is 27920 if left out. Paste works too.";
            break;
        case kPasswordPage:
            s.title = "Joining " + Title(gTarget);
            s.text = gWrongPassword ? "Wrong password. Check it with the host." : "This game needs a password.";
            s.options = {{kPasswordField, "", ""}, {kJoinPassword, "Join", ""}, {kBack, "Cancel", ""}};
            s.hint = "Not case sensitive. Press Enter to join.";
            break;
        case kListPage:
        {
            s.title = "Browse games";
            const std::vector<net::ListedGame>& games = net::ServerList();
            const net::FetchState state = net::ServerListState();
            if (!games.empty())
            {
                int rows = 0;
                for (; rows < kRows && gFirst + rows < games.size(); rows++)
                {
                    s.options.push_back({kRow + rows, "", ""});
                }
                s.block = rows * kRowStep;
                s.options.push_back({kRefresh, "Refresh", ""});
                const size_t below = games.size() - std::min(games.size(), gFirst + kRows);
#if defined(SDL_PLATFORM_ANDROID)
                s.hint = "Tap a game, then again to join.";
#else
                s.hint = PortMenu::PadMode() ? "Press A to join." : "Press Enter to join.";
#endif
                s.hint += below ? " " + std::to_string(below) + " more below." : "";
                const size_t row = selected >= kRow ? gFirst + (selected - kRow) : games.size();
                s.hint = selected == kRefresh                         ? "Asks the game list again."
                         : gNoRoom                                    ? "No game had room. Pick one or host a game."
                         : row < games.size() && games[row].password ? "This game needs a password. " + s.hint
                                                                      : s.hint;
                break;
            }
            if (state == net::kFetching)
            {
                s.text = "Looking for games...";
                s.options = {{kBack, "Back", ""}};
                break;
            }
            const bool unreachable = state == net::kUnreachable;
            s.text = unreachable ? "Couldn't reach the game list." : "No public games right now.";
            if (unreachable)
            {
                s.options.push_back({kRefresh, "Try again", ""});
            }
            if (kCanHost)
            {
                s.options.push_back({kHost, "Host a game", ""});
            }
            s.options.push_back({kJoinAddress, "Join by address", ""});
            if (!unreachable)
            {
                s.options.push_back({kRefresh, "Refresh", ""});
            }
            s.hint = selected == kHost          ? "A public game shows here once players can reach it."
                     : selected == kJoinAddress ? "A game's address works without the list."
                     : unreachable             ? "Check your internet connection, then try again."
                                               : "Asks the game list again.";
            break;
        }
        case kHostPage:
            s.title = "Host a game";
            s.options = {{kVisibility, "Visibility", gPublic ? "Public" : "Private"},
                         {kHostPassword, "Password", gHostPassword.empty() && gEditing != kHostPassword ? "None" : gHostPassword},
                         {kMode, "Mode", ModeName(gMode)},
                         {kMap, "Map", gMaps.empty() ? "" : gMapTitles[gMap]},
                         {kPlayers, "Players", std::to_string(gPlayers)},
                         {kBots, "Bots", std::to_string(gBots)},
                         {kGameName, "Game name", gTitle},
                         {kStart, "Start", ""}};
            s.hint = selected == kVisibility && gPublic ? "On the game list, once players can reach it from the internet."
                     : selected == kVisibility          ? "Not listed. Players join by address, or on your network."
                     : selected == kHostPassword        ? (gEditing == kHostPassword ? "Press Enter to keep it, Esc to cancel."
                                                                                     : "Players need it to join. Press Enter to change it. Not kept for the next game.")
                     : selected == kMode                ? "Frags, points or tag, with their usual limits."
                     : selected == kGameName            ? "Press Enter to change it."
                     : selected == kStart           ? "Starts the game, then takes you in."
                                                    : "Left and right change it.";
            break;
        case kProgressPage:
        {
            const int joining = !gJoining ? -1 : NetMenu_JoinStep();
            if (gHosting)
            {
                const net::HostStatus host = net::GetHostStatus();
                const net::HostReach reach = net::GetHostReach(host, false);
                const bool checked = host.port && host.Checked();
                s.title = "Starting " + gTitle;
                s.text = Step(host.port ? 1 : 0, "Game started") + Step(!host.port ? -1 : host.upnp == "pending" ? 0 : 1, "Opening your router") +
                         Step(!host.port ? -1 : 0, "Checking access from the internet");
                if (checked)
                {
                    s.text = reach.lan + "\n" + (reach.internet.empty() ? "" : reach.internet + "\n");
                    s.text += host.listed && host.coordinator == "reachable" ? "Your public IP shows in the game list.\n"
                              : host.listed && host.coordinator == "none"    ? "The game list didn't answer: the game isn't listed.\n"
                                                                             : "";
                }
                if (gStarting && checked && host.coordinator == "unreachable")
                {
                    s.options = {{kPlayHosted, "Play", ""}};
                    if (reach.unreachable)
                    {
                        s.options.push_back({kHostingHelp, "How to open a port", ""});
                    }
                    s.options.push_back({kCancel, "Cancel", ""});
                    s.hint = selected == kHostingHelp ? "Opens the hosting help in your browser."
                             : selected == kCancel    ? "Ends your game."
                                                      : "";
                    break;
                }
                s.hint = checked ? "Taking you in..." : "This can take a few seconds.";
            }
            else if (gQuick)
            {
                s.title = "Quick play";
                s.text = Step(0, "Finding a game");
                s.hint = "Looks for the public game with the most players and room left.";
            }
            else if (joining == 2)
            {
                // The download screen, as Source's and Quake 3's: the map, a bar, the percent and the MB
                std::string title;
                uint64_t have = 0, total = 0;
                bool checking = false;
                NetMenu_JoinDownload(&title, &have, &total, &checking);
                const int percent = total ? (int)(have * 100 / total) : 0;
                char mb[64];
                if (total < 1048576) // under a MB: KB, else a small map shows 0.0 of 0.1
                {
                    snprintf(mb, sizeof(mb), "%d%%   %d KB of %d KB", percent, (int)((have + 512) / 1024), (int)((total + 512) / 1024));
                }
                else
                {
                    snprintf(mb, sizeof(mb), "%d%%   %.1f of %.1f MB", percent, have / 1048576.0, total / 1048576.0);
                }
                s.title = (checking ? "Checking map " : "Downloading map ") + title;
                s.text = "=" + std::to_string(percent) + "\n" + mb + "\n";
                static std::string sLogged;
                const std::string logged = s.title + " " + std::to_string(percent / 10);
                if (logged != sLogged)
                {
                    sLogged = logged;
                    SDL_Log("Network page: %s, %s", s.title.c_str(), mb);
                }
            }
            else
            {
                s.title = "Joining " + Title(gTarget);
                s.text = Step(joining == 0 ? 0 : 1, "Reaching the host") + Step(joining == 1 ? 0 : -1, "Joining");
                s.hint = "This can take up to 10 seconds.";
            }
            s.options = {{kCancel, "Cancel", ""}};
            break;
        }
        case kErrorPage:
            s.title = gError.title;
            s.text = gError.text;
            s.hint = gError.hint;
            for (const int a : gError.actions)
            {
                const char* name = a == kTryAgain          ? "Try again"
                                   : a == kReconnect      ? "Reconnect"
                                   : a == kRetryHost      ? "Retry"
                                   : a == kBackToMain     ? "Back to multiplayer"
                                   : a == kBrowse         ? "Browse games"
                                                          : "Back";
                s.options.push_back({a, name, ""});
            }
            break;
    }
    return s;
}

// The text's lines: a step on its own, the rest wrapped
std::vector<std::string> TextLines(const std::string& text)
{
    std::vector<std::string> lines;
    size_t at = 0;
    while (at < text.size())
    {
        const size_t end = text.find('\n', at);
        const std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end == std::string::npos ? text.size() : end + 1;
        if (!line.empty() && strchr("+>-", line[0]))
        {
            lines.push_back(line);
            continue;
        }
        for (const std::string& l : Wrap(line, gFrontendFont7, Right() - kLeft))
        {
            lines.push_back(l);
        }
    }
    return lines;
}

s32 LineHeight(const std::string& line)
{
    return strchr("+>-=", line[0]) ? 18 : kSmallStep;
}

// The options where they go this frame, after the text and the page's own drawing
void Layout(Frontend* pFrontend)
{
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    Screen& s = gScreen;
    s32 y = kTopY;
    const std::vector<std::string> lines = TextLines(s.text);
    for (const std::string& line : lines)
    {
        y += LineHeight(line);
    }
    y += lines.empty() ? 0 : 8;
    s.blockY = y;
    y += s.block;
    s.ys.clear();
    page.mNumberOfOptions = (u16)s.options.size();
    for (size_t i = 0; i < s.options.size(); i++)
    {
        const int id = s.options[i].id;
        y += id == kName ? 10 : 0; // set apart from the pages it leads to
        const s32 at = id >= kRow ? s.blockY + (id - kRow) * kRowStep : id == kDiscord ? kDiscordY : y;
        y += id >= kRow || id == kDiscord ? 0 : id == kAddressField || id == kPasswordField ? 34 : kOptionStep;
        s.ys.push_back(at);
        MenuItem& item = page.mOptionsArray[i];
        item.mOptionType = ENTERABLE_1;
        item.mXPos = (s16)kLeft;
        item.mYPos = (s16)at;
        item.mMenuPageTarget = kNoTarget;
        item.mIsUnlocked = 1;
        page.mOptionStates[i].mIsOptionUnlocked = 1;
        std::string label = s.options[i].label;
#if defined(SDL_PLATFORM_ANDROID)
        // A label too wide for the panel, short of the touch BACK and OK, says less
        if (Width(label, pFrontend->mSelectedFont) > Right() - kLeft)
        {
            label = label.compare(0, 4, "Back") == 0 ? "Back" : label == "How to open a port" ? "Help" : label;
        }
#endif
        SetText(item.mOptionNameStr, label);
    }
    page.mCurrentOptionIdx = std::min<u16>(page.mCurrentOptionIdx, (u16)(s.options.size() - 1));
}

void Refresh(Frontend* pFrontend)
{
    static Page sShown;
    if (gPage != sShown)
    {
        pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = 0; // a new page starts on its first option
        sShown = gPage;
    }
    ++gBlink; // the cursor's
    gScreen = Build(pFrontend->mMenuPagesArray[kPage]);
    Layout(pFrontend);
}

int SelectedId(Frontend* pFrontend)
{
    const u16 option = pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx;
    return option < gScreen.options.size() ? gScreen.options[option].id : -1;
}

void Select(Frontend* pFrontend, int id)
{
    for (size_t i = 0; i < gScreen.options.size(); i++)
    {
        if (gScreen.options[i].id == id)
        {
            pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = (u16)i;
        }
    }
}

// A page shown, on <select> or its first option (the list's fetch started, the host page's settings read the first time)
void ShowPage(Frontend* pFrontend, Page show, int select = -1)
{
    gPage = show;
    gEditing = -1;
    gFirst = 0;
    gNoRoom = false;
    if (show == kListPage)
    {
        net::FetchServerList();
    }
    if (show == kHostPage && gMaps.empty())
    {
        gMaps.push_back("");
        gMapTitles.push_back("All in turn");
        gMapPlayers.push_back(1);
        for (const net::MapFiles& m : net::DataMaps())
        {
            gMaps.push_back(m.name);
            gMapTitles.push_back(net::MapTitle(m.name));
            gMapPlayers.push_back(std::min(m.players, net::kMaxPlayers));
            gMapPlayers[0] = std::max(gMapPlayers[0], gMapPlayers.back());
        }
        const std::string map = Load("HostMap");
        for (size_t i = 0; i < gMaps.size(); i++)
        {
            gMap = gMaps[i] == map ? i : gMap;
        }
        const int players = atoi(Load("HostPlayers").c_str());
        gPlayers = players >= 1 && players <= net::kMaxPlayers ? players : gMapPlayers[gMap];
        gBots = std::max(0, std::min(gPlayers - 1, atoi(Load("HostBots").c_str())));
        gTitle = Load("HostTitle");
        gTitle = Upper((gTitle.empty() ? gName + "'s game" : gTitle).substr(0, MaxLength(kGameName)));
        gPublic = Load("HostPublic") != "0";
        const int mode = atoi(Load("HostMode").c_str());
        gMode = mode >= 1 && mode <= 3 ? mode : 1;
    }
    pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = 0;
    Refresh(pFrontend);
    if (select >= 0)
    {
        Select(pFrontend, select);
    }
    else if (show == kAddressPage || show == kPasswordPage)
    {
        gEditing = show == kAddressPage ? kAddressField : kPasswordField;
        gBefore = Field(gEditing);
    }
    else if (show == kHostPage)
    {
        Select(pFrontend, kStart);
    }
}

// Left (-1) or right (1) on a host page's value: a map's players are its own, the bots leave the host a place
void Change(int id, int step)
{
    if (id == kMap)
    {
        gMap = (gMap + gMaps.size() + step) % gMaps.size();
        gPlayers = gMapPlayers[gMap];
    }
    else if (id == kPlayers)
    {
        gPlayers = (gPlayers + net::kMaxPlayers - 1 + step) % net::kMaxPlayers + 1;
    }
    else if (id == kVisibility)
    {
        gPublic = !gPublic;
    }
    else if (id == kMode)
    {
        gMode = (gMode + 2 + step) % 3 + 1;
    }
    else
    {
        gBots = (gBots + gPlayers + step) % gPlayers;
    }
    gBots = std::min(gBots, gPlayers - 1);
    snd1.mObjectType = step > 0 ? 2 : 1;
}

// --- Joins and their failures

void Fail(const std::string& title, const std::string& text, const std::vector<int>& actions, const std::string& hint = "")
{
    gError = Error{title.substr(0, 60), text.substr(0, 200), hint, actions}; // a server's reason or name can be long
    if (gFrom == kListPage)
    {
        const std::vector<int>::iterator browse = std::find(gError.actions.begin(), gError.actions.end(), (int)kBrowse);
        if (browse != gError.actions.end())
        {
            gError.actions.erase(browse); // BACK goes to the list already
        }
    }
    gQuick = gJoining = gStarting = false;
    if (gHosting)
    {
        net::StopHost();
    }
    gHosting = false;
    gPage = kErrorPage;
    SDL_Log("Network page: %s: %s", title.c_str(), text.c_str());
}

// Another build's game: the version it needs, without the commit ("0.2.0 1a2b3c4d5e" needs 0.2.0)
std::string NeedsVersion(const net::ListedGame& g)
{
    return "Needs " + net::Printable(g.version.substr(0, g.version.find(' ')));
}

void OtherVersion(const std::string& title)
{
    Fail("Joining " + title, "This game runs a different build: both players need the same one.", {kBack});
}

// The password page for gTarget: asked first, or again after a wrong one
void AskPassword(bool wrong)
{
    SDL_Log("Network page: %s", wrong ? "wrong password, asked again" : "password asked");
    gWrongPassword = wrong;
    gPassword = wrong ? "" : gTarget.password;
    gJoining = false;
    gPage = kPasswordPage;
    gEditing = kPasswordField;
    gBefore = gPassword;
}

// A join that failed with <error>: the page that says why, by what the netcode said
void JoinFailed(const std::string& error)
{
    const std::string title = "Joining " + Title(gTarget);
    const std::string run = "the server runs reG2 ";
    const int kind = NetMenu_RejectKind();
    if (kind == net::Reject::kPasswordNeeded || (kind == net::Reject::kWrongPassword && error == "wrong password"))
    {
        AskPassword(kind == net::Reject::kWrongPassword);
    }
    else if (kind == net::Reject::kWrongPassword)
    {
        Fail(title, "Too many wrong passwords. Try again in a minute.", {kTryAgain, kBack});
    }
    else if (error.find("server is full") != std::string::npos)
    {
        Fail(title, "This game is full.", {kBrowse, kBack});
    }
    else if (!error.compare(0, run.size(), run))
    {
        OtherVersion(Title(gTarget));
    }
    else
    {
        SDL_Log("Network page: couldn't join: %s", error.c_str());
        Fail(title, "Couldn't join this game.", {kTryAgain, kBack});
    }
}

void BeginJoin(const Target& t)
{
    gTarget = t;
    gPage = kProgressPage;
    std::string error;
    gJoining = NetMenu_Join(t.address, t.password, gName, &error);
    NetMenu_SetHost(gHosting);
    if (!gJoining)
    {
        JoinFailed(error);
    }
}

// A listed game at its address, its password asked first if it has one
void JoinListed(const net::ListedGame& g)
{
    Target t;
    t.title = g.name;
    t.address = g.address;
    gTarget = t;
    if (!g.sameBuild)
    {
        Fail("Joining " + Title(t), NeedsVersion(g) + ".", {kBrowse, kBack});
    }
    else if (g.max > 0 && g.players >= g.max)
    {
        Fail("Joining " + Title(t), "This game is full (" + std::to_string(g.players) + "/" + std::to_string(g.max) + ").", {kBrowse, kBack});
    }
    else if (g.password)
    {
        AskPassword(false);
    }
    else
    {
        BeginJoin(t);
    }
}

void StartHosting()
{
    Save();
    net::HostSettings settings;
    settings.map = gMaps.empty() ? "" : gMaps[gMap];
    settings.players = gPlayers;
    settings.bots = gBots;
    settings.title = gTitle;
    settings.listed = gPublic;
    settings.password = gHostPassword;
    settings.gameType = gMode;
    gFrom = kHostPage;
    std::string error;
    gHosting = gStarting = net::StartHost(settings, &error);
    gHostStartMs = SDL_GetTicks();
    gPage = kProgressPage;
    if (!gStarting)
    {
        SDL_Log("Network page: the game didn't start: %s", error.c_str());
        Fail("Host a game", "Your game didn't start.", {kRetryHost, kBack});
    }
}

void HostFailed(const std::string& ended)
{
    if (ended.find("can't listen on ports") != std::string::npos)
    {
        Fail("Host a game", "Your game didn't start: ports 27920 to 27929 are all in use on this computer.", {kRetryHost, kBack},
             "Close other games hosted on this computer, then retry.");
    }
    else
    {
        SDL_Log("Network page: the game didn't start: %s", ended.c_str());
        Fail("Host a game", "Your game didn't start.", {kRetryHost, kBack});
    }
}

// Our server: its port, then whether players can reach it, then the join. Not reachable from the internet, the page
// waits on PLAY so its host reads why
void PlayHosted()
{
    gStarting = false;
    Target t;
    t.address = "127.0.0.1:" + std::to_string(net::GetHostStatus().port);
    t.title = gTitle;
    t.password = gHostPassword;
    BeginJoin(t);
}

void PollHost()
{
    static Uint64 sCheckedMs; // the result shown this long before the join, to be read
    const net::HostStatus host = net::GetHostStatus();
    if (!host.running)
    {
        HostFailed(host.ended);
        return;
    }
    const bool checked = host.port && host.Checked();
    if (checked && !sCheckedMs)
    {
        sCheckedMs = SDL_GetTicks();
        const net::HostReach reach = net::GetHostReach(host, false);
        SDL_Log("Network page: hosted game: %s. %s", reach.lan.c_str(), reach.internet.c_str());
    }
    sCheckedMs = checked ? sCheckedMs : 0;
    const bool late = SDL_GetTicks() > gHostStartMs + kHostCheckMs;
    if ((checked && host.coordinator != "unreachable" && SDL_GetTicks() > sCheckedMs + 1500) || (host.port && late && !checked))
    {
        PlayHosted();
    }
}

// Quick play's rule: of the games this build can join that answered a ping with room, the one with the most players,
// then the lowest ping; none: the list
void PollQuick(Frontend* pFrontend)
{
    net::PollServerList();
    if (net::ServerListState() == net::kFetching)
    {
        return;
    }
    const std::vector<net::ListedGame>& games = net::ServerList();
    gQuickFetchedMs = gQuickFetchedMs ? gQuickFetchedMs : SDL_GetTicks();
    bool pinging = false;
    for (const net::ListedGame& g : games)
    {
        pinging = pinging || g.pingMs < 0;
    }
    if (pinging && SDL_GetTicks() < gQuickFetchedMs + 1500)
    {
        return;
    }
    gQuick = false;
    const net::ListedGame* best = NULL;
    for (const net::ListedGame& g : games)
    {
        if (g.sameBuild && !g.password && g.pingMs >= 0 && g.players < g.max &&
            (!best || g.players > best->players || (g.players == best->players && g.pingMs < best->pingMs)))
        {
            best = &g;
        }
    }
    SDL_Log("Network page: quick play: %s", best ? best->name.c_str() : "no game to join");
    if (best)
    {
        JoinListed(*best);
        return;
    }
    gPage = kListPage; // the fetch just done
    gNoRoom = !games.empty();
    gFirst = 0;
    pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = 0;
}

// The server welcomed us: the game's network start (as -N does before the frontend), then the frontend boots it
void StartGame(Frontend* pFrontend)
{
    bStartNetworkGame = 1;
    if (!Start_NetworkGame(gHInstance))
    {
        bStartNetworkGame = 0;
        NetMenu_Cancel();
        Fail("Joining " + Title(gTarget), "The network game didn't start.", {kTryAgain, kBack});
        return;
    }
    pFrontend->mMenuScreen = RedBar_16;
    pFrontend->mState = FrontendState::Booting_Map_2;
}

void Cancel()
{
    SDL_Log("Network page: cancelled");
    NetMenu_Cancel();
    if (gHosting)
    {
        net::StopHost();
    }
    gQuick = gJoining = gStarting = gHosting = false;
}

void PollJoin(Frontend* pFrontend)
{
    if (gStarting)
    {
        PollHost();
    }
    else if (gQuick)
    {
        PollQuick(pFrontend);
    }
    else if (gJoining)
    {
        std::string error;
        const int result = NetMenu_Poll(&error);
        if (result > 0)
        {
            gJoining = false;
            gHosting = false; // the game's end stops our server (LeaveNetworkGame)
            StartGame(pFrontend);
        }
        else if (result < 0)
        {
            gJoining = false;
            if (gHosting)
            {
                HostFailed(error);
            }
            else
            {
                JoinFailed(error);
            }
        }
    }
}

// --- Discord's line: its key where there are pictures, then its text

struct DiscordLine
{
    f32 keySize;
    s32 textX, right;
};

DiscordLine Discord()
{
    DiscordLine line;
    line.keySize = PortPrompts::Available() ? PortPrompts::Size(10) : 0;
    line.textX = kLeft + (line.keySize > 0 ? (s32)PortPrompts::Width(PortPrompts::kDiscord, line.keySize) + 5 : 0);
    line.right = line.textX + Width(kDiscordText, gFrontendFont7);
    return line;
}

// --- The early multiplayer notice

enum NoticeButton
{
    kNoticeOk,
    kNoticeDiscord,
    kNoticeGitHub,
    kNoticeButtons,
};
const char* const kNoticeLabels[kNoticeButtons] = {"OK", "Discord", "GitHub"};

// The notice's box in the middle, short of Android's touch BACK, OK and d-pad: its text, buttons and hint
struct NoticeBox
{
    f32 left, top, right, bottom;
    s32 textY, buttonsY, hintY, buttonHeight;
    f32 buttonLeft[kNoticeButtons], buttonRight[kNoticeButtons];
    std::vector<std::string> lines;
};

NoticeBox Notice(Frontend* pFrontend)
{
    NoticeBox b;
    const s32 right = std::min(630, Right());
    const s32 width = std::min(440, right - 10);
    b.left = (f32)((10 + right - width) / 2);
    b.right = b.left + (f32)width;
    b.lines = Wrap(kNoticeText, gFrontendFont7, width - 48);
    b.buttonHeight = GetLineSpacingFromFontType(pFrontend->mNormalFont);
    const s32 height = 22 + kSmallStep * (s32)b.lines.size() + 16 + b.buttonHeight + 20 + 16 + 12;
    s32 top = 240 - height / 2;
#if defined(SDL_PLATFORM_ANDROID)
    // Above the touch d-pad, whose top is about the left stick's
    top = std::max(4, std::min(top, (s32)PortTouch::LeftStickTop() - 16 - height));
#endif
    b.top = (f32)top;
    b.bottom = b.top + (f32)height;
    b.textY = (s32)b.top + 22;
    b.buttonsY = b.textY + kSmallStep * (s32)b.lines.size() + 16;
    b.hintY = b.buttonsY + b.buttonHeight + 20;
    const f32 gap = 40;
    f32 total = gap * (kNoticeButtons - 1);
    f32 widths[kNoticeButtons];
    for (int i = 0; i < kNoticeButtons; i++)
    {
        widths[i] = (f32)std::max(Width(kNoticeLabels[i], pFrontend->mNormalFont), Width(kNoticeLabels[i], pFrontend->mSelectedFont));
        total += widths[i];
    }
    f32 x = (b.left + b.right - total) / 2;
    for (int i = 0; i < kNoticeButtons; i++)
    {
        b.buttonLeft[i] = x;
        b.buttonRight[i] = x + widths[i];
        x += widths[i] + gap;
    }
    return b;
}

// The button under the pointer, or -1
int NoticeButtonAt(const NoticeBox& b, f32 x, f32 y)
{
    for (int i = 0; i < kNoticeButtons; i++)
    {
        if (x >= b.buttonLeft[i] - 6 && x < b.buttonRight[i] + 6 && y >= b.buttonsY - 8 && y < b.buttonsY + b.buttonHeight + 8)
        {
            return i;
        }
    }
    return -1;
}

void NoticeEnter(int button)
{
    snd1.mObjectType = 5;
    if (button == kNoticeOk)
    {
        gNotice = false;
        SDL_Log("Network page: notice closed");
        return;
    }
    SDL_Log("Network page: notice opens %s", kNoticeLabels[button]);
    SDL_OpenURL(button == kNoticeDiscord ? kDiscordUrl : kIssuesUrl);
}

// The notice takes the page's input: arrows, the d-pad or the pointer select a button, Enter, the pad's A or a click
// on it presses it; Esc, the pad's B or the right button closes it. A click elsewhere does nothing.
void NoticeInput(Frontend* pFrontend)
{
    pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = gNoticeOption;
    const NoticeBox b = Notice(pFrontend);
    f32 x;
    f32 y;
    bool clicked;
    const bool pointer = PortOptionsMenu::PagePointer(&x, &y, &clicked);
    const int pointed = pointer ? NoticeButtonAt(b, x, y) : -1;
    if (pointed >= 0 && pointed != gNoticeButton)
    {
        snd1.mObjectType = pointed < gNoticeButton ? 1 : 2;
        gNoticeButton = pointed;
    }
    const int step = pFrontend->mLeftPressed || pFrontend->mUpPressed ? -1 : pFrontend->mRightPressed || pFrontend->mDownPressed ? 1 : 0;
    if (pFrontend->mEscapePressed)
    {
        gNotice = false;
        snd1.mObjectType = 6;
        SDL_Log("Network page: notice closed");
    }
    else if (pointer && clicked)
    {
        // A click on the page's options under the notice is the frontend's Enter: only the buttons count
        if (pointed >= 0)
        {
            NoticeEnter(pointed);
        }
    }
    else if (pFrontend->mReturnPressed)
    {
        NoticeEnter(gNoticeButton);
    }
    else if (step)
    {
        gNoticeButton = (gNoticeButton + step + kNoticeButtons) % kNoticeButtons;
        snd1.mObjectType = step < 0 ? 1 : 2;
    }
}

// --- Input

// Pointing in a box selects its option, a click enters it, as the other options (OriginalPageMouse); with <again>
// only a click on the option already selected enters it (a list's row: a tap selects, a second one joins)
void PointerSelects(Frontend* pFrontend, u16 option, f32 left, f32 top, f32 right, f32 bottom, bool again)
{
    f32 x;
    f32 y;
    bool clicked;
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    if (!PortOptionsMenu::PagePointer(&x, &y, &clicked) || x < left || x >= right || y < top || y >= bottom)
    {
        return;
    }
    if (page.mCurrentOptionIdx != option)
    {
        snd1.mObjectType = option < page.mCurrentOptionIdx ? 1 : 2;
        page.mCurrentOptionIdx = option;
    }
    pFrontend->mReturnPressed = pFrontend->mReturnPressed || (clicked && (!again || option == gLastOption));
}

// The list's selection <step> games up or down, the rows scrolled along, REFRESH after the last game; <scroll>
// scrolls them under it (the wheel)
void ListMove(MenuPage& page, int step, int scroll)
{
    const int games = (int)net::ServerList().size();
    const int shown = std::min(games - (int)gFirst, kRows);
    const bool refresh = page.mCurrentOptionIdx >= shown;
    int at = refresh ? (step > 0 ? -1 : games) : (int)gFirst + page.mCurrentOptionIdx;
    if (step && !refresh && (at + step < 0 || at + step >= games))
    {
        page.mCurrentOptionIdx = (u16)shown;
        snd1.mObjectType = step < 0 ? 1 : 2;
        return;
    }
    if (step)
    {
        at += step;
        gFirst = at < (int)gFirst ? at : at >= (int)gFirst + kRows ? at - kRows + 1 : gFirst;
    }
    else
    {
        gFirst = (size_t)std::max(0, std::min((int)gFirst + scroll, games - kRows));
        if (refresh)
        {
            page.mCurrentOptionIdx = (u16)std::min(games - (int)gFirst, kRows);
            return;
        }
        at = std::max((int)gFirst, std::min(at, (int)gFirst + kRows - 1));
    }
    page.mCurrentOptionIdx = (u16)(at - (int)gFirst);
    snd1.mObjectType = step < 0 || scroll < 0 ? 1 : 2;
}

void Escape(Frontend* pFrontend);

// Enter on an option
void Enter(Frontend* pFrontend, int id)
{
    snd1.mObjectType = 5;
    switch (id)
    {
        case kQuickPlay:
            gFrom = kMainPage;
            gQuick = true;
            gQuickFetchedMs = 0;
            gPage = kProgressPage;
            net::FetchServerList();
            break;
        case kJoinAddress:
            gFrom = kAddressPage;
            ShowPage(pFrontend, kAddressPage);
            break;
        case kBrowse:
        case kRefresh:
            gFrom = kListPage;
            ShowPage(pFrontend, kListPage);
            break;
        case kHost:
            ShowPage(pFrontend, kHostPage);
            break;
        case kName:
        case kGameName:
        case kAddressField:
        case kPasswordField:
        case kHostPassword:
            gEditing = id;
            gBefore = Field(id);
            if (id == kName && gName == "PLAYER" && !PortMenu::PadMode())
            {
                gName.clear(); // the default isn't a name to keep: typing starts afresh
            }
            break;
        case kVisibility:
        case kMode:
        case kMap:
        case kPlayers:
        case kBots:
            Change(id, 1);
            break;
        case kStart:
        case kRetryHost:
            StartHosting();
            break;
        case kJoin:
            if (!gAddress.empty())
            {
                Save();
                gFrom = kAddressPage;
                Target t;
                t.address = gAddress;
                BeginJoin(t);
            }
            break;
        case kJoinPassword:
            gTarget.password = gPassword;
            BeginJoin(gTarget);
            break;
        case kTryAgain:
        case kReconnect:
            BeginJoin(gTarget);
            break;
        case kPlayHosted:
            PlayHosted();
            break;
        case kHostingHelp:
            SDL_Log("Network page: hosting help");
            SDL_OpenURL(kHostingHelpUrl);
            break;
        case kCancel:
            Cancel();
            ShowPage(pFrontend, gFrom);
            snd1.mObjectType = 6;
            break;
        case kBackToMain:
            ShowPage(pFrontend, kMainPage);
            break;
        case kDiscord:
            SDL_OpenURL(kDiscordUrl);
            break;
        case kBack:
            if (gPage == kMainPage)
            {
                Escape(pFrontend);
                break;
            }
            ShowPage(pFrontend, gPage == kErrorPage || gPage == kPasswordPage ? gFrom : kMainPage);
            snd1.mObjectType = 6;
            break;
        default:
            if (id >= kRow && gFirst + (id - kRow) < net::ServerList().size())
            {
                gFrom = kListPage;
                JoinListed(net::ServerList()[gFirst + id - kRow]);
            }
            break;
    }
}

// Escape: back a page, or out of the multiplayer pages
void Escape(Frontend* pFrontend)
{
    snd1.mObjectType = 6;
    if (gPage == kMainPage)
    {
        pFrontend->ChangeMenuPage(MENUPAGE_START_MENU);
        return;
    }
    if (gPage == kProgressPage)
    {
        Cancel();
        ShowPage(pFrontend, gFrom);
        return;
    }
    const int from = gPage == kAddressPage ? kJoinAddress : gPage == kListPage ? kBrowse : gPage == kHostPage ? kHost : -1;
    ShowPage(pFrontend, gPage == kErrorPage || gPage == kPasswordPage ? gFrom : kMainPage, from);
}

// Typing into a field: Enter keeps it (the address's joins), Esc gives back what it was
void Type(Frontend* pFrontend, const bool* pressed)
{
    const int id = gEditing;
    if (PortMenu::PadMode())
    {
        for (int k : {DIK_UP, DIK_DOWN, DIK_LEFT, DIK_RIGHT, DIK_DELETE})
        {
            if (pressed[k])
            {
                PadKey(id, k);
            }
        }
    }
    for (const char typed : port_TakeTyped())
    {
        if (typed == '\r')
        {
            Field(id) = Field(id).empty() && id != kHostPassword ? gBefore : Field(id);
            gEditing = -1; // the on-screen keyboard closed
            Save();
            return;
        }
        typed == '\b' ? Erase(id) : Add(id, typed);
    }
    for (int k = 0; k < 256; k++)
    {
        if (pressed[k])
        {
            Paste(id, k);
        }
    }
    if (pressed[DIK_RETURN] || pressed[DIK_NUMPADENTER])
    {
        Field(id) = Field(id).empty() && id != kHostPassword ? gBefore : Field(id);
        gEditing = -1;
        Save();
        snd1.mObjectType = 5;
        if (id == kAddressField || id == kPasswordField)
        {
            Enter(pFrontend, id == kAddressField ? kJoin : kJoinPassword);
        }
    }
    else if (pressed[DIK_ESCAPE])
    {
        Field(id) = gBefore;
        gEditing = -1;
        snd1.mObjectType = 6;
    }
}

// The picture beside the main menu (UpdateMenuScreen knows three options) and beside ours: the options' one
void Picture(Frontend* pFrontend)
{
    const u16 option = pFrontend->mMenuPagesArray[MENUPAGE_START_MENU].mCurrentOptionIdx;
    if (pFrontend->mCurrentPageIdx == kPage && gPage == kProgressPage && gJoining && NetMenu_JoinStep() == 2)
    {
        pFrontend->mMenuScreen = BonusAC_3; // the download screen: the bonus page's payphones (frontend/2_Bonus1.tga)
    }
    else if (pFrontend->mCurrentPageIdx == kPage || (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU && option == 2))
    {
        pFrontend->mMenuScreen = Options_0;
    }
    else if (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU && option == 3)
    {
        pFrontend->mMenuScreen = Quit_2;
    }
}

bool Input(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU)
    {
        if (pFrontend->mMenuPagesArray[MENUPAGE_START_MENU].mCurrentOptionIdx == 2 && pFrontend->mReturnPressed)
        {
            pFrontend->ChangeMenuPage(kPage);
            ShowPage(pFrontend, kMainPage);
            snd1.mObjectType = 5;
            gNotice = true;
            gNoticeButton = kNoticeOk;
            gNoticeOption = pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx;
            return true;
        }
        return false;
    }
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return false;
    }
    // A pad types with its d-pad (PadKey), no on-screen keyboard then
    port_SetTyping(gEditing >= 0 && (!SDL_HasScreenKeyboardSupport() || !PortMenu::PadMode()));
    bool pressed[256];
    for (int k = 0; k < 256; k++)
    {
        const bool down = (pFrontend->mKeys[k] & 0x80) != 0;
        pressed[k] = down && !(gPrevKeys[k] & 0x80);
        gPrevKeys[k] = pFrontend->mKeys[k];
    }
    if (gNotice)
    {
        NoticeInput(pFrontend);
        Refresh(pFrontend);
        return true;
    }
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    if (gPage == kListPage)
    {
        net::PollServerList();
        gFirst = gFirst < net::ServerList().size() ? gFirst : 0;
        Refresh(pFrontend);
    }
    for (size_t i = 0; i < gScreen.options.size() && gEditing < 0; i++)
    {
        const int id = gScreen.options[i].id;
        const f32 y = (f32)gScreen.ys[i];
        if (id >= kRow)
        {
            PointerSelects(pFrontend, (u16)i, kLeft - 4.0f, y - 4, (f32)Right(), y + kRowStep - 4, true);
        }
        else if (id == kAddressField || id == kPasswordField)
        {
            PointerSelects(pFrontend, (u16)i, kLeft - 4.0f, y, (f32)Right(), y + 24, false);
        }
        else if (id == kDiscord)
        {
            // The small font's letters are 4 to 12 under its y
            PointerSelects(pFrontend, (u16)i, kLeft - 4.0f, y - 2, Discord().right + 4.0f, y + 18, false);
        }
    }
    bool handled = true;
    const int id = SelectedId(pFrontend);
    if (gPage == kProgressPage)
    {
        PollJoin(pFrontend);
        if (gPage == kProgressPage && pFrontend->mEscapePressed)
        {
            Escape(pFrontend);
        }
        else if (gPage == kProgressPage && pFrontend->mReturnPressed && id >= 0)
        {
            Enter(pFrontend, id);
        }
        else
        {
            handled = false; // up and down: the game's
        }
    }
    else if (gEditing >= 0)
    {
        Type(pFrontend, pressed);
    }
    else if (gPage == kHostPage && (id == kVisibility || (id >= kMode && id <= kBots)) && (pFrontend->mLeftPressed || pFrontend->mRightPressed))
    {
        Change(id, pFrontend->mRightPressed ? 1 : -1);
    }
    else if (gPage == kListPage && (id >= kRow || (id == kRefresh && !net::ServerList().empty())) &&
             (pFrontend->mUpPressed || pFrontend->mDownPressed || pFrontend->mLeftPressed || pFrontend->mRightPressed))
    {
        // The wheel up is right (OriginalPageMouse): earlier games
        ListMove(page, pFrontend->mUpPressed ? -1 : pFrontend->mDownPressed ? 1 : 0, pFrontend->mRightPressed ? -1 : pFrontend->mLeftPressed ? 1 : 0);
    }
    else if (gPage == kListPage && pressed[DIK_F5])
    {
        ShowPage(pFrontend, kListPage);
    }
    else if (pFrontend->mReturnPressed && id >= 0)
    {
        Enter(pFrontend, id);
    }
    else if (pFrontend->mEscapePressed)
    {
        Escape(pFrontend);
    }
    else
    {
        handled = false; // up and down: the game's
    }
    gLastOption = gPage == kListPage ? page.mCurrentOptionIdx : -1;
    Refresh(pFrontend);
    return handled;
}

// --- Drawing

void Rect(f32 left, f32 top, f32 right, f32 bottom, u32 rgb, u32 alpha = 0xFF)
{
    const f32 xyuv[24] = {left, top, 0, 0, right, top, 0, 0, right, bottom, 0, 0, left, top, 0, 0, right, bottom, 0, 0, left, bottom, 0, 0};
    const u32 rgba = ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16) | alpha << 24;
    const u32 colours[6] = {rgba, rgba, rgba, rgba, rgba, rgba};
    port_DrawPicture(-1, 0, 0, NULL, xyuv, colours, 6, true);
}

// Text in the small font, right-aligned on <x> if <right>, in a font remap (-1: none; 10 red, 15 yellow)
void Small(const std::string& text, s32 x, s32 y, bool right, s32 remap = -1)
{
    wchar_t wide[50];
    std::string t = text;
    for (char& c : t)
    {
        c = c == '-' ? ' ' : c; // the small font has no '-', and draws ':' as ';'
    }
    for (size_t colon; (colon = t.find(": ")) != std::string::npos;)
    {
        t[colon] = '.';
    }
    SetText(wide, t);
    x -= right ? Frontend::GetMaxTextWidth(wide, gFrontendFont7) : 0;
    if (remap >= 0)
    {
        DrawString(wide, x, y, gFrontendFont7, 1, palette_types_enum::font_remaps_8, (u16)remap, 0, 0);
    }
    else
    {
        DrawStringDefaultPalette(wide, x, y, gFrontendFont7, 1);
    }
}

void Normal(const std::string& text, s32 x, s32 y, u16 font, bool right = false, s32 scale = 1)
{
    wchar_t wide[50];
    SetText(wide, text);
    DrawStringDefaultPalette(wide, right ? x - Frontend::GetMaxTextWidth(wide, font) : x, y, font, scale);
}

// A field (the address, a password) in its box, its start cut where it's too long, with the cursor while it's typed into
void DrawField(Frontend* pFrontend, int id, s32 y, bool selected)
{
    f32 top = (f32)y;
#if defined(SDL_PLATFORM_ANDROID)
    // The on-screen keyboard covers the frame's lower half: the field typed into shows above the logo
    top = gEditing == id && SDL_ScreenKeyboardShown(port_MainSDLWindow()) ? 16.0f : top;
#endif
    const f32 left = kLeft - 4.0f, right = (f32)Right(), bottom = top + 24;
    Rect(left, top, right, bottom, gEditing == id ? 0xFFFFFF : selected ? 0xA0A0A0 : 0x686868);
    Rect(left + 1, top + 1, right - 1, bottom - 1, 0x141414);
    const std::string cursor = gEditing == id && (gBlink / 8) % 2 ? "_" : "";
    std::string text = Field(id);
    std::string shown = text + cursor;
    const u16 font = pFrontend->mNormalFont;
    while (text.size() > 1 && Width(shown, font) > right - 4 - (kLeft + 3))
    {
        text.erase(0, 1);
        shown = ".." + text + cursor;
    }
    Normal(shown, kLeft + 3, (s32)top - 1, font);
}

// A padlock left of a game with a password: its shackle and body
void DrawLock(s32 x, s32 y, bool selected)
{
    const u32 colour = selected ? 0xFFFFFF : 0xB0B0B0;
    Rect(x + 1.0f, y + 2.0f, x + 7.0f, y + 4.0f, colour);
    Rect(x + 1.0f, y + 2.0f, x + 3.0f, y + 8.0f, colour);
    Rect(x + 5.0f, y + 2.0f, x + 7.0f, y + 8.0f, colour);
    Rect((f32)x, y + 7.0f, x + 8.0f, y + 14.0f, colour);
}

// The list's games on their rows: a lock if it has a password, name and players, then the map, mode and ping, or why it
// can't be joined (the row dimmed)
void DrawList(Frontend* pFrontend)
{
    const MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    const std::vector<net::ListedGame>& games = net::ServerList();
    const s32 right = Right() - 4;
    for (int r = 0; r < kRows && gFirst + r < games.size(); r++)
    {
        const net::ListedGame& g = games[gFirst + r];
        const s32 y = gScreen.blockY + r * kRowStep;
        const bool selected = page.mCurrentOptionIdx == r;
        const u16 font = selected ? pFrontend->mSelectedFont : pFrontend->mNormalFont;
        const std::string players = std::to_string(g.players) + "/" + std::to_string(g.max);
#if defined(SDL_PLATFORM_ANDROID)
        const bool below = true; // a phone's narrow list: the players go on the second line, the name gets the width
#else
        const bool below = false;
#endif
        if (!below)
        {
            Normal(players, right, y, font, true);
        }
        const std::string whole = g.name.empty() ? "?" : g.name;
        std::string name = whole;
        const s32 nameLeft = kLeft + (g.password ? 14 : 0);
        const s32 room = right - (below ? 0 : Width(players, font) + 12) - nameLeft;
        while (name.size() > 1 && Width(name + (name.size() < whole.size() ? ".." : ""), font) > room)
        {
            name.pop_back();
        }
        if (g.password)
        {
            DrawLock(kLeft, y + 3, selected);
        }
        Normal(name + (name.size() < whole.size() ? ".." : ""), nameLeft, y, font);
        const bool full = g.max > 0 && g.players >= g.max;
        const std::string state = !g.sameBuild ? NeedsVersion(g) : full ? "Full" : g.pingMs < 0 ? "?" : std::to_string(g.pingMs) + " ms";
        const s32 stateLeft = right - Width(state, gFrontendFont7) - (below ? Width(players, gFrontendFont7) + 10 : 0);
        if (below)
        {
            Small(players, stateLeft, y + 19, false, selected ? 10 : -1);
        }
        // The map and the mode, the map alone when both don't fit, the map cut when it doesn't
        const s32 whereRoom = stateLeft - 10 - (kLeft + 3);
        std::string where = g.map + (g.mode.empty() ? "" : ", " + g.mode);
        if (Width(where, gFrontendFont7) > whereRoom)
        {
            where = g.map;
            while (where.size() > 1 && Width(where + "..", gFrontendFont7) > whereRoom)
            {
                where.pop_back();
            }
            where += where.size() < g.map.size() ? ".." : "";
        }
        Small(where, kLeft + 3, y + 19, false, selected ? 10 : -1);
        // Green, yellow, red by the ping (the small font's remaps)
        const s32 colour = g.pingMs < 0 ? -1 : g.pingMs < 80 ? 14 : g.pingMs < 150 ? 15 : 10;
        Small(state, right, y + 19, true, !g.sameBuild || full ? -1 : colour);
        if (!g.sameBuild || full)
        {
            Rect(kLeft - 4.0f, (f32)y, right + 4.0f, y + kRowStep - 2.0f, 0, 0x90);
        }
    }
}

// The pad's typing keys, in the hint's place while a field is typed into with it
void DrawPadHints()
{
    Small("Up and down  change the letter", kLeft, kHintY - 15, false);
    Small("Right  next letter    left  erase", kLeft, kHintY, false);
    f32 x = kLeft;
    const struct
    {
        PortPrompts::Glyph mGlyph;
        const char* mText;
        const char* mKey;
    } kKeys[2] = {{PortPrompts::kPadSouth, "Keep", "A  keep"}, {PortPrompts::kPadEast, "Cancel", "B  cancel"}};
    for (const auto& key : kKeys)
    {
        const bool glyphs = PortPrompts::Available();
        if (glyphs)
        {
            const f32 size = PortPrompts::Size(16);
            PortPrompts::Draw(key.mGlyph, x, kHintY + 15 + 8.0f, size, 0xFFFFFF, false);
            x += PortPrompts::Width(key.mGlyph, size) + 5;
        }
        const std::string text = glyphs ? key.mText : key.mKey;
        Small(text, (s32)x, kHintY + 15, false);
        x += Width(text, gFrontendFont7) + 16;
    }
}

// The notice's keys at y, centred on the box: what selects and what closes in the current input
void DrawNoticeHint(const NoticeBox& b, s32 y)
{
    const bool pad = PortMenu::PadMode();
#if defined(SDL_PLATFORM_ANDROID)
    if (!pad)
    {
        Small("Tap a button", (s32)((b.left + b.right) / 2) - Width("Tap a button", gFrontendFont7) / 2, y, false, 8);
        return;
    }
#endif
    const struct
    {
        PortPrompts::Glyph mGlyph;
        const char* mText;
        const char* mKey;
    } keys[2] = {{pad ? PortPrompts::kPadSouth : PortPrompts::kKeyEnter, "Select", pad ? "A  select" : "Enter  select"},
                 {pad ? PortPrompts::kPadEast : PortPrompts::kKeyEscape, "Close", pad ? "B  close" : "Esc  close"}};
    const bool glyphs = PortPrompts::Available();
    const f32 size = PortPrompts::Size(16);
    f32 widths[2];
    f32 total = 24;
    for (int i = 0; i < 2; i++)
    {
        widths[i] = glyphs ? PortPrompts::Width(keys[i].mGlyph, size) + 5 + Width(keys[i].mText, gFrontendFont7) : Width(keys[i].mKey, gFrontendFont7);
        total += widths[i];
    }
    f32 x = (b.left + b.right - total) / 2;
    for (int i = 0; i < 2; i++)
    {
        if (glyphs)
        {
            PortPrompts::Draw(keys[i].mGlyph, x, y + 8.0f, size, 0xFFFFFF, false);
            Small(keys[i].mText, (s32)(x + PortPrompts::Width(keys[i].mGlyph, size) + 5), y, false, 8);
        }
        else
        {
            Small(keys[i].mKey, (s32)x, y, false, 8);
        }
        x += widths[i] + 24;
    }
}

// The notice over the page, dimmed behind it: the frontend's yellow and fonts, its buttons as the menus' options
void DrawNotice(Frontend* pFrontend)
{
    const NoticeBox b = Notice(pFrontend);
    Rect(0, 0, 640, 480, 0, 0xC0);
    Rect(b.left, b.top, b.right, b.bottom, 0);
    s32 y = b.textY;
    for (const std::string& line : b.lines)
    {
        Small(line, (s32)((b.left + b.right) / 2) - Width(line, gFrontendFont7) / 2, y, false);
        y += kSmallStep;
    }
    for (int i = 0; i < kNoticeButtons; i++)
    {
        const u16 font = i == gNoticeButton ? pFrontend->mSelectedFont : pFrontend->mNormalFont;
        Normal(kNoticeLabels[i], (s32)((b.buttonLeft[i] + b.buttonRight[i]) / 2) - Width(kNoticeLabels[i], font) / 2, b.buttonsY, font);
    }
    DrawNoticeHint(b, b.hintY);
}

// Over the page the game drew: the title, the text, the page's own drawing, the values and the hint
void DrawPage(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return;
    }
    const Screen& s = gScreen;
    const MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    const u16 normal = pFrontend->mNormalFont;
    s32 lift = 0;
#if defined(SDL_PLATFORM_ANDROID)
    // The on-screen keyboard covers the frame's lower half: the instruction moves up under the logo, with the cells
    lift = (gPage == kAddressPage || gPage == kPasswordPage) && SDL_ScreenKeyboardShown(port_MainSDLWindow()) ? 25 : 0;
#endif
    Small(s.title, kLeft, kTitleY - lift, false, 15);
    s32 y = kTopY - lift;
    for (const std::string& line : TextLines(s.text))
    {
        if (line[0] == '=')
        {
            // A progress bar: "=<percent>"
            const f32 right = (f32)Right(), fill = kLeft + (right - kLeft) * std::min(100, std::max(0, atoi(line.c_str() + 1))) / 100.0f;
            Rect((f32)kLeft, y + 3.0f, right, y + 15.0f, 0x404040);
            Rect((f32)kLeft, y + 3.0f, fill, y + 15.0f, 0x30C030);
        }
        else if (strchr("+>-", line[0]))
        {
            // A step: a green mark done, a blinking yellow one under way, a dim one to come
            const u32 mark = line[0] == '+' ? 0x30C030 : line[0] == '>' ? ((gBlink / 10) % 2 ? 0xE0C000 : 0x806000) : 0x404040;
            Rect(kLeft + 1.0f, y + 6.0f, kLeft + 9.0f, y + 14.0f, mark);
            Small(line.substr(1), kLeft + 18, y + 2, false);
            if (line[0] == '-')
            {
                Rect(kLeft + 16.0f, (f32)y, (f32)Right(), y + 17.0f, 0, 0x90);
            }
        }
        else
        {
            Small(line, kLeft, y, false);
        }
        y += LineHeight(line);
    }
    for (size_t i = 0; i < s.options.size(); i++)
    {
        const Option& o = s.options[i];
        const bool selected = page.mCurrentOptionIdx == i;
        if (o.id == kAddressField || o.id == kPasswordField)
        {
            DrawField(pFrontend, o.id, s.ys[i], selected);
        }
        else if (o.id == kDiscord)
        {
            const DiscordLine line = Discord();
            if (line.keySize > 0)
            {
                PortPrompts::Draw(PortPrompts::kDiscord, kLeft, kDiscordY + 8.0f, line.keySize, 0xFFFFFF, false);
            }
            Small(kDiscordText, line.textX, kDiscordY, false, selected ? 10 : -1);
        }
        else if (o.id == kName || o.id == kGameName || o.id == kHostPassword || !o.value.empty())
        {
            // A value too wide beside its label in the normal font goes in the small one
            const std::string cursor = gEditing == o.id ? ((gBlink / 8) % 2 ? "_" : " ") : "";
            const u16 font = selected ? pFrontend->mSelectedFont : normal;
            const s32 room = Right() - 4 - kLeft - Width(o.label, font) - 16;
            if (Width(o.value + cursor, font) <= room)
            {
                Normal(o.value + cursor, Right() - 4, s.ys[i], font, true);
            }
            else
            {
                Small(o.value + cursor, Right() - 4, s.ys[i] + 4, true, selected ? 10 : -1);
            }
        }
    }
    if (gPage == kListPage)
    {
        DrawList(pFrontend);
    }
    if (gEditing >= 0 && PortMenu::PadMode())
    {
        DrawPadHints();
    }
    else
    {
        // Above Discord's line on the main page, however many lines it takes
        const std::vector<std::string> hint = Wrap(s.hint, gFrontendFont7, std::min(kHintWidth, Right() - kLeft));
        s32 hintY = gPage == kMainPage ? std::min(kHintY, kDiscordY - 6 - kSmallStep * (s32)hint.size()) : kHintY;
        for (const std::string& line : hint)
        {
            Small(line, kLeft, hintY, false, 15);
            hintY += kSmallStep;
        }
    }
    if (gNotice)
    {
        DrawNotice(pFrontend);
    }
}

void Setup(Frontend* pFrontend)
{
    // The main menu: "Multiplayer" after options, quit moved down a line
    MenuPage& main = pFrontend->mMenuPagesArray[MENUPAGE_START_MENU];
    main.mOptionsArray[3] = main.mOptionsArray[2];
    main.mOptionsArray[3].mYPos += 20;
    main.mOptionStates[3] = main.mOptionStates[2];
    MenuItem& item = main.mOptionsArray[2];
    const wchar_t* pName = PortSettings::Translate(L"MULTIPLAYER");
    size_t n = 0;
    for (; pName[n] && n < 49; n++)
    {
        item.mOptionNameStr[n] = pName[n];
    }
    item.mOptionNameStr[n] = 0;
    item.mMenuPageTarget = kPage;
    main.mNumberOfOptions = 4;
    // BETA after it, as the build without network play has SOON (port/src/options_menu.cpp)
    MenuElement& beta = main.mElementsArray[main.mNumberOfElements++];
    beta.mElementType = STRING_TEXT_1;
    SetText(beta.mElementNameStr, "Beta");
    beta.mXpos = item.mXPos + Frontend::GetMaxTextWidth(item.mOptionNameStr, pFrontend->mNormalFont) + 10;
    beta.mYpos = item.mYPos + 3;
    beta.mIsItDisplayed = 1;
    beta.mFontType = gFrontendFont7;
    beta.mFontPalette = 15; // the small font's yellow

    static bool loaded;
    if (!loaded)
    {
        loaded = true;
        const std::string address = Load("ServerAddress");
        gAddress = address.empty() ? gAddress : address;
        gName = NetMenu_DefaultName().empty() ? Load("PlayerName") : NetMenu_DefaultName(); // --name, else the saved one
    }
    gName = Upper(gName.empty() ? "PLAYER" : gName);
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    page.mNumberOfElements = 0; // DrawPage draws the text
    page.mCurrentOptionIdx = 0;
    page.mDefaultOptionIdx = 0;
    Refresh(pFrontend);
}
} // namespace

// A network game ended (LeaveNetworkGame): <why> it did, "" when the player left
void NetMenu_SetStatus(const std::string& why)
{
    gEditing = -1;
    gHosting = gJoining = gStarting = gQuick = false;
    gFrom = kMainPage;
    gPage = kMainPage;
    if (why.empty())
    {
        return;
    }
    const std::string title = gTarget.title.empty() ? "Multiplayer" : gTarget.title;
    if (why == "the server closed")
    {
        Fail(title, "The host ended the game.", {kBrowse, kBackToMain});
    }
    else if (why.compare(0, 11, "map error: ") == 0)
    {
        SDL_Log("Network page: left the game: %s", why.c_str());
        Fail(title, "This server's map has an error: " + why.substr(11) + ".", {kBrowse, kBackToMain});
    }
    else if (why == "the game crashed")
    {
        Fail("Multiplayer", "The game crashed. The details are in its log.", {kBackToMain});
    }
    else if (why == "your game stopped")
    {
        Fail(title, "Your game stopped.", {kRetryHost, kBackToMain});
    }
    else
    {
        // The client's own sentences are shown; anything else is a server's or a check's raw text, for the log only
        const bool own = why == "kicked by vote" || why == "a player took your slot" || why == "the server put us out" ||
                         why == "the server was restarted" || why == "the server has us back as another player";
        SDL_Log("Network page: left the game: %s", why.c_str());
        Fail(title, why == "lost the server" ? "Connection lost." : own ? Upper(why.substr(0, 1)) + why.substr(1) + "." : "Couldn't join this game.",
             {kReconnect, kBackToMain});
    }
}

void NetMenu_Rejoining(const std::string& address, const std::string& error)
{
    SDL_Log("Network page: rejoining %s once its map is here", address.c_str());
    gEditing = -1;
    gTarget.address = address; // its title kept, if the game had one
    gPage = kProgressPage;
    gJoining = error.empty();
    if (!gJoining)
    {
        JoinFailed(error);
    }
}

int NetMenu_Page()
{
    return kPage;
}

bool NetMenu_Typing()
{
    return gEditing >= 0;
}

void NetMenu_Install()
{
    // No game transport in a browser yet: there the main menu keeps the game's three options
#if !defined(SDL_PLATFORM_EMSCRIPTEN)
    gPortFrontendSetup = Setup;
    gPortFrontendInput = Input;
    gPortFrontendDraw = DrawPage;
    gPortFrontendScreen = Picture;
#endif
}
