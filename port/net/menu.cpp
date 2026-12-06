// port/net (port/docs/netcode.md, "Playing"): a network page in the game's frontend. The main menu gets
// "Multiplayer" with a BETA tag (between options and quit); its page takes a server's address and a name, and joins in the
// background (NetMenu_Join, NetMenu_Poll: the menu runs on meanwhile). Once the server welcomes us the network game is
// set up as the command line's --connect does, and the frontend boots it as it boots a level (Booting_Map_2), with
// the game's own network start filling in the session (Start_NetworkGame). The page is one of the frontend's
// unused ones (13); the game draws it, this file takes its input (gPortFrontendInput) and writes its labels. The
// address and the name are kept in gta2_registry.ini, beside the game's own network settings. The page also links to
// the GTA MP Discord, where players meet, and says network play is a work in progress. Its "Host game" shows the host
// page on the same frontend page: a server started as a child process (host.cpp), then joined at 127.0.0.1. Its
// "Server list" shows the coordinator's list there too (server_list.cpp), and the address also takes a game's join code.
#include "core/player_limit.hpp"
#include "host.hpp"
#include "maps.hpp"
#include "net_main.hpp"
#include "server_list.hpp"
#include "port/src/build_id.hpp"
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

EXTERN_GLOBAL(HINSTANCE, gHInstance);
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest);
unsigned short port_TypedChar(int dik); // compat/src/dinput.cpp: the character a key's last press typed, with shift
int port_KeyLetter(int dik); // compat/src/dinput.cpp: the letter a key has in the keyboard's layout, 0 for none
EXTERN_GLOBAL(SoundObject, snd1); // the frontend's sound: 1 up, 2 down, 5 enter, 6 back, 7 a key, 8 a deletion

namespace
{
const u16 kPage = MENUPAGE_13; // 12 is the options's (port/src/options_menu.cpp)
const u16 kNoTarget = 268; // an ENTERABLE option's target the game does nothing for (UpdatePageFromUserInput)
// The status's lines in the small font, under the options down to Discord's line: room for the longest, a refusal
// naming two builds or no answer from a long address
const int kStatusLines = 10;
const s16 kStatusY = 360;
const s32 kStatusBottom = 452;
const int kWarning = kStatusLines; // the element after the status's lines
const char* const kDiscordUrl = "https://discord.gg/BTdbHvQWsd";
const char* const kDiscordText = "Play with us on Discord";
// Discord's line at the bottom, left of the Rockstar logo, in the small font: its key, then its text
const f32 kDiscordX = 300;
const s16 kDiscordY = 456;
// The join page's options, the host page's, then the list page's: Refresh and a row per game shown
enum
{
    kAddress,
    kName,
    kJoin,
    kList,
    kHost,
    kDiscord,
    kJoinOptions
};
enum
{
    kMap,
    kPlayers,
    kBots,
    kPublic,
    kTitle,
    kStart,
    kHostOptions
};
const int kRows = 4; // games shown at once, scrolled by the selection and the wheel
const s16 kRowY = 226;
const s16 kRowStep = 32; // a game's two lines: its name and players in the normal font, its map and ping in the small one
const int kRefresh = 0; // the list page's first option, the games' rows after it
const char* const kPunching = "Its router keeps the port closed: opening a path through it...";

std::string gAddress = "37.120.165.27", gName, gStatus; // the address: the last one joined, the public server the first time
enum Page
{
    kJoinPage,
    kHostPage,
    kListPage,
};
Page gPage = kJoinPage;
std::string gTitle; // the host page's game name
bool gPublic = true; // the host page's: on the server list, with a join code
std::string gCode; // the hosted game's join code, once the coordinator gave it
size_t gFirst; // the list page's first game shown
bool gLookingUp; // the join page's code being looked up
std::vector<std::string> gMaps; // the host page's: "" (every map in turn), then data/'s maps by name (net::DataMaps)
std::vector<std::string> gMapTitles;
std::vector<int> gMapPlayers;
size_t gMap;
int gPlayers = 6, gBots;
bool gStarting; // the host's server started, its port and the router's answer awaited
bool gHosting; // the server is ours: stopped if the join fails or is cancelled
int gEditing = -1; // the field being typed into (kAddress, kName, kTitle), or -1
std::string gBefore; // the field as it was: Esc gives it back
bool gJoining;
unsigned gBlink;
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
    RegSetValueExA(key, "ServerAddress", 0, REG_SZ, (const BYTE*)gAddress.c_str(), (DWORD)gAddress.size() + 1);
    RegSetValueExA(key, "PlayerName", 0, REG_SZ, (const BYTE*)gName.c_str(), (DWORD)gName.size() + 1); // the game's own
    const std::string host[][2] = {{"HostMap", gMaps.empty() ? "" : gMaps[gMap]}, {"HostPlayers", std::to_string(gPlayers)},
                                   {"HostBots", std::to_string(gBots)}, {"HostTitle", gTitle}, {"HostPublic", gPublic ? "1" : "0"}};
    for (const auto& value : host)
    {
        RegSetValueExA(key, value[0].c_str(), 0, REG_SZ, (const BYTE*)value[1].c_str(), (DWORD)value[1].size() + 1);
    }
    RegCloseKey(key);
}

// Into one of the frontend's 50-character labels. By hand, not with the C library's wide functions or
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

// The status in lines that fit right of the picture, left of the Rockstar logo near the bottom and above Discord's line,
// a word wider than a line (an address) cut where it stops fitting; what doesn't fit is left out
std::vector<std::string> StatusLines(const std::string& text, u16 font)
{
    auto width = [font](const std::string& line) {
        wchar_t wide[50];
        SetText(wide, line);
        return Frontend::GetMaxTextWidth(wide, font);
    };
    std::vector<std::string> lines(1);
    const s32 height = GetLineSpacingFromFontType(font);
    size_t at = 0;
    std::string word;
    while (at < text.size() || !word.empty())
    {
        if (word.empty())
        {
            const size_t space = text.find(' ', at);
            word = text.substr(at, space == std::string::npos ? std::string::npos : space - at);
            at = space == std::string::npos ? text.size() : space + 1;
            continue;
        }
        const s32 y = kStatusY + (s32)(lines.size() - 1) * height;
        const s32 room = y + height > 400 ? 250 : 330; // the logo: x 560 and on, from y 400
        const std::string longer = lines.back().empty() ? word : lines.back() + " " + word;
        if (width(longer) <= room)
        {
            lines.back() = longer;
            word.clear();
        }
        else if (lines.back().empty())
        {
            size_t n = word.size() - 1;
            while (n > 1 && width(word.substr(0, n)) > room)
            {
                n--;
            }
            lines.back() = word.substr(0, n);
            word.erase(0, n);
        }
        else if ((int)lines.size() < kStatusLines && y + 2 * height <= kStatusBottom)
        {
            lines.push_back("");
        }
        else
        {
            break;
        }
    }
    return lines;
}

// The character a key types into a field, uppercase as the frontend's fonts draw them: the keyboard
// layout's (the game's own keyboard table has no shift), the keypad's and the space bar's where the layout gives none
char KeyChar(int key)
{
    const unsigned short typed = port_TypedChar(key);
    if (typed && typed < 128)
    {
        return (char)toupper(typed);
    }
    if (key >= DIK_NUMPAD7 && key <= DIK_NUMPAD9)
    {
        return (char)('7' + key - DIK_NUMPAD7);
    }
    if (key >= DIK_NUMPAD4 && key <= DIK_NUMPAD6)
    {
        return (char)('4' + key - DIK_NUMPAD4);
    }
    if (key >= DIK_NUMPAD1 && key <= DIK_NUMPAD3)
    {
        return (char)('1' + key - DIK_NUMPAD1);
    }
    return key == DIK_NUMPAD0 ? '0' : key == DIK_DECIMAL ? '.' : key == DIK_SPACE ? ' ' : 0;
}

std::string& Field(int f)
{
    return gPage == kHostPage ? gTitle : f == kAddress ? gAddress : gName;
}

bool IsField(int option)
{
    return gPage == kHostPage ? option == kTitle : gPage == kJoinPage && (option == kAddress || option == kName);
}

size_t MaxLength()
{
    return gPage == kHostPage ? 20 : gEditing == kAddress ? 40 : 15;
}

// The pad's typing, as the player name's (PortOptionsMenu::UpdateNameEntry): up and down change the last character,
// right adds one, left (and X) removes one
void PadKey(int k, std::string& text, size_t maxLength)
{
    const std::string set = gPage == kHostPage     ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_ "
                            : gEditing == kAddress ? "0123456789.:ABCDEFGHIJKLMNOPQRSTUVWXYZ-"
                                                   : "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    if (k == DIK_LEFT || k == DIK_DELETE)
    {
        if (!text.empty())
        {
            text.erase(text.size() - 1);
            snd1.mObjectType = 8;
        }
        return;
    }
    if (text.empty() || (k == DIK_RIGHT && text.size() < maxLength))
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

// Whether c can go in the field being typed into: what its font has a width for
bool Allowed(char c)
{
    const bool common = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    return common || (gPage == kHostPage ? c == '_' || c == ' ' : gEditing == kAddress ? c == '.' || c == ':' : c == '_');
}

// The system's clipboard with the platform's shortcut (Ctrl, Cmd on macOS, held as the game's keys) and the C and V of
// the keyboard's layout: copy, or paste its first word as typed, the characters the field can't take left out. False
// for another key
bool Clipboard(int k, std::string& text, size_t maxLength)
{
#if defined(SDL_PLATFORM_APPLE)
    const int letter = (gPrevKeys[DIK_LWIN] | gPrevKeys[DIK_RWIN]) & 0x80 ? port_KeyLetter(k) : 0;
#else
    const int letter = (gPrevKeys[DIK_LCONTROL] | gPrevKeys[DIK_RCONTROL]) & 0x80 ? port_KeyLetter(k) : 0;
#endif
    if (letter == 'C')
    {
        SDL_SetClipboardText(text.c_str());
    }
    char* clip = letter == 'V' ? SDL_GetClipboardText() : NULL;
    const char* p = clip;
    while (p && isspace((unsigned char)*p))
    {
        p++;
    }
    for (; p && *p && !isspace((unsigned char)*p) && text.size() < maxLength; p++)
    {
        const char c = (char)toupper((unsigned char)*p);
        text += Allowed(c) ? std::string(1, c) : "";
    }
    snd1.mObjectType = clip && *clip ? 7 : snd1.mObjectType;
    SDL_free(clip);
    return letter == 'C' || letter == 'V';
}

// A key pressed this frame into the field being typed into; Enter keeps it, Esc gives back what it was
void Type(const bool* pressed)
{
    std::string& text = Field(gEditing);
    const size_t maxLength = MaxLength();
    for (int k = 0; k < 256; k++)
    {
        if (!pressed[k])
        {
            continue;
        }
        if (PortMenu::PadMode() && (k == DIK_UP || k == DIK_DOWN || k == DIK_LEFT || k == DIK_RIGHT || k == DIK_DELETE))
        {
            PadKey(k, text, maxLength);
            continue;
        }
        if (k == DIK_RETURN || k == DIK_NUMPADENTER)
        {
            gEditing = -1;
            Save();
            snd1.mObjectType = 5;
            return;
        }
        if (k == DIK_ESCAPE)
        {
            text = gBefore;
            gEditing = -1;
            snd1.mObjectType = 6;
            return;
        }
        if (k == DIK_BACK)
        {
            if (!text.empty())
            {
                text.erase(text.size() - 1);
                snd1.mObjectType = 8;
            }
            continue;
        }
        if (Clipboard(k, text, maxLength))
        {
            continue;
        }
        // The name entry drops what its font has no width for
        const char c = KeyChar(k);
        if (Allowed(c) && text.size() < maxLength)
        {
            text += c;
            snd1.mObjectType = 7;
        }
    }
}

// The page's labels for this frame: the fields' text (and the cursor where one is typed into), the join's state
void Refresh(Frontend* pFrontend)
{
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    ++gBlink; // the cursor's (DrawField)
    const u16 option = page.mCurrentOptionIdx;
    const bool idle = !gStarting && !gJoining && !gLookingUp && gEditing < 0 && gStatus.empty();
    std::string status = gStatus;
    if (gPage == kHostPage)
    {
        SetText(page.mOptionsArray[kMap].mOptionNameStr, "Map");
        SetText(page.mOptionsArray[kPlayers].mOptionNameStr, "Players");
        SetText(page.mOptionsArray[kBots].mOptionNameStr, "Bots");
        SetText(page.mOptionsArray[kPublic].mOptionNameStr, "Public game");
        SetText(page.mOptionsArray[kTitle].mOptionNameStr, "Game name");
        // The join code to share in the largest letters, while the game starts
        SetText(page.mOptionsArray[kStart].mOptionNameStr, !gStarting && !gJoining ? "Start" : gCode.empty() ? "Starting..." : "Code " + gCode);
        status = idle && option == kPublic ? "On the server list, with a code to share. Left and right change it"
                 : idle && option < kPublic ? "Left and right change it"
                                            : status;
    }
    else if (gPage == kListPage)
    {
        const std::vector<net::ListedGame>& games = net::ServerList();
        const net::FetchState state = net::ServerListState();
        SetText(page.mOptionsArray[kRefresh].mOptionNameStr, state == net::kFetching ? "Refreshing..." : "Refresh");
        for (int r = 0; r < kRows && gFirst + r < games.size(); r++)
        {
            // Its name cut to what is left of the players' column
            const net::ListedGame& g = games[gFirst + r];
            wchar_t* label = page.mOptionsArray[kRefresh + 1 + r].mOptionNameStr;
            std::string name = g.name.empty() ? "?" : g.name;
            for (SetText(label, name); name.size() > 1 && Frontend::GetMaxTextWidth(label, pFrontend->mSelectedFont) > 265;)
            {
                name.pop_back();
                SetText(label, name + "..");
            }
        }
        const bool more = games.size() > (size_t)kRows;
        status = !idle                         ? status
                 : state == net::kFetching     ? "Fetching the server list..."
                 : state == net::kUnreachable  ? "Couldn't reach the server list. Games can still be joined by their address."
                 : games.empty()               ? "No public games right now. Host one from the network page."
                 : option == kRefresh && more  ? std::to_string(games.size()) + " games, up and down for more"
                                               : "";
    }
    else
    {
        SetText(page.mOptionsArray[kAddress].mOptionNameStr, "Address or code");
        SetText(page.mOptionsArray[kName].mOptionNameStr, "Name");
        SetText(page.mOptionsArray[kJoin].mOptionNameStr, gLookingUp ? "Looking up..." : gJoining ? "Connecting..." : "Join game");
        SetText(page.mOptionsArray[kList].mOptionNameStr, "Server list");
        SetText(page.mOptionsArray[kHost].mOptionNameStr, "Host game");
        page.mOptionsArray[kDiscord].mOptionNameStr[0] = 0; // the selected font is the normal one's size: drawn by DrawPage
#if defined(SDL_PLATFORM_EMSCRIPTEN) || defined(SDL_PLATFORM_ANDROID)
        page.mOptionsArray[kHost].mOptionNameStr[0] = 0; // no processes for a server to run in (Layout)
#endif
    }
    for (char& c : status)
    {
        c = c == '-' ? ' ' : c; // the small font has no '-' (as the start menu's version)
    }
    const bool hints = gEditing >= 0 && PortMenu::PadMode(); // in the status's place (DrawPadHints)
    const std::vector<std::string> lines = StatusLines(hints ? "" : status, page.mElementsArray[0].mFontType);
    for (int i = 0; i < kStatusLines; i++)
    {
        SetText(page.mElementsArray[i].mElementNameStr, i < (int)lines.size() ? lines[i] : "");
    }
}

// The server welcomed us: the game's network start (as -N does before the frontend), then the frontend boots it
void StartGame(Frontend* pFrontend)
{
    bStartNetworkGame = 1;
    if (!Start_NetworkGame(gHInstance))
    {
        bStartNetworkGame = 0;
        NetMenu_Cancel();
        gStatus = "the network game didn't start";
        return;
    }
    pFrontend->mMenuScreen = RedBar_16;
    pFrontend->mState = FrontendState::Booting_Map_2;
}

// The join page's options or the host page's, where the main menu's and the play page's are: right of the picture, on
// the black. The fields have their value in a box under them (DrawField), the host page's values are right of them
void Layout(Frontend* pFrontend)
{
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    const s16 joinYs[kJoinOptions] = {195, 243, 295, 318, 341, kDiscordY};
    const s16 hostYs[kHostOptions] = {195, 218, 241, 264, 287, 338};
    const size_t games = net::ServerList().size();
    page.mNumberOfOptions = gPage == kHostPage ? kHostOptions
                            : gPage == kJoinPage ? kJoinOptions
                                                 : (u16)(kRefresh + 1 + std::min(games - std::min(gFirst, games), (size_t)kRows));
    for (int i = 0; i < page.mNumberOfOptions; i++)
    {
        MenuItem& item = page.mOptionsArray[i];
        item.mOptionType = ENTERABLE_1;
        item.mXPos = 300;
        item.mYPos = gPage == kHostPage ? hostYs[i] : gPage == kJoinPage ? joinYs[i] : i == kRefresh ? 195 : (s16)(kRowY + (i - 1) * kRowStep);
        item.mMenuPageTarget = kNoTarget;
        item.mIsUnlocked = 1;
        page.mOptionStates[i].mIsOptionUnlocked = 1;
    }
#if defined(SDL_PLATFORM_EMSCRIPTEN) || defined(SDL_PLATFORM_ANDROID)
    if (gPage == kJoinPage)
    {
        page.mOptionsArray[kHost].mIsUnlocked = 0;
        page.mOptionStates[kHost].mIsOptionUnlocked = 0; // skipped by up and down
    }
#endif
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

    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    Layout(pFrontend);
    page.mCurrentOptionIdx = gPage == kHostPage ? kStart : gPage == kJoinPage ? kJoin : kRefresh;
    page.mDefaultOptionIdx = page.mCurrentOptionIdx;
    page.mNumberOfElements = kStatusLines + 1;
    for (int i = 0; i < kStatusLines; i++)
    {
        MenuElement& status = page.mElementsArray[i];
        status.mElementType = STRING_TEXT_1;
        status.mXpos = 300;
        status.mYpos = (s16)(kStatusY + i * GetLineSpacingFromFontType(gFrontendFont7));
        status.mFontType = gFrontendFont7;
        status.mFontPalette = 0xFFFF;
    }
    MenuElement& warning = page.mElementsArray[kWarning];
    warning.mElementType = STRING_TEXT_1;
    warning.mXpos = 300;
    warning.mYpos = 175;
    warning.mFontType = gFrontendFont7;
    warning.mFontPalette = 15; // the small font's yellow
    SetText(warning.mElementNameStr, "Network play is a work in progress");
    static bool loaded;
    if (!loaded)
    {
        loaded = true;
        const std::string address = Load("ServerAddress");
        gAddress = address.empty() ? gAddress : address;
        gName = NetMenu_DefaultName().empty() ? Load("PlayerName") : NetMenu_DefaultName(); // --name, else the saved one
    }
    gName = gName.empty() ? "PLAYER" : gName;
    for (char& c : gName)
    {
        c = (char)toupper((unsigned char)c);
    }
    Refresh(pFrontend);
}

// Discord's line: its key's size, where its text starts and the box the pointer selects it in
struct DiscordLine
{
    f32 mKeySize;
    f32 mTextX;
    f32 mRight;
    f32 mMiddle;
    wchar_t mText[50];
};

DiscordLine Discord()
{
    DiscordLine line;
    SetText(line.mText, kDiscordText);
    line.mKeySize = PortPrompts::Available() ? PortPrompts::Size(10) : 0;
    line.mTextX = kDiscordX + (line.mKeySize > 0 ? PortPrompts::Width(PortPrompts::kDiscord, line.mKeySize) + 5 : 0);
    line.mRight = line.mTextX + Frontend::GetMaxTextWidth(line.mText, gFrontendFont7);
    line.mMiddle = kDiscordY + 8.0f; // the small font's letters: from 4 to 12 under its y
    return line;
}

// A field's box under its label, right of the picture to the frame's edge; its value in the normal font, whose
// letters are 6 to 17 under its y, in the middle
struct FieldBox
{
    s32 mTextX;
    s32 mTextY;
    f32 mLeft;
    f32 mTop;
    f32 mRight;
    f32 mBottom;
};

FieldBox Box(Frontend* pFrontend, int field)
{
    const MenuItem& label = pFrontend->mMenuPagesArray[kPage].mOptionsArray[field];
    FieldBox box;
    box.mTextX = label.mXPos + 3;
    box.mTextY = label.mYPos + 21;
    box.mLeft = label.mXPos - 4.0f;
    box.mTop = label.mYPos + 22.0f;
    box.mRight = 630;
    box.mBottom = label.mYPos + 43.0f;
    return box;
}

// Pointing in a box selects its option, a click enters it, as the other options (OriginalPageMouse)
void PointerSelects(Frontend* pFrontend, MenuPage& page, u16 option, f32 left, f32 top, f32 right, f32 bottom)
{
    f32 x;
    f32 y;
    bool clicked;
    if (!PortOptionsMenu::PagePointer(&x, &y, &clicked) || x < left || x >= right || y < top || y >= bottom)
    {
        return;
    }
    if (page.mCurrentOptionIdx != option)
    {
        snd1.mObjectType = option < page.mCurrentOptionIdx ? 1 : 2;
        page.mCurrentOptionIdx = option;
    }
    pFrontend->mReturnPressed = pFrontend->mReturnPressed || clicked;
}

// The join page, the host page or the list page (its fetch started); the host page's maps are read the first time it
// shows, with its saved settings
void ShowPage(Frontend* pFrontend, Page show)
{
    const bool host = show == kHostPage;
    gPage = show;
    gStatus = "";
    gEditing = -1;
    gFirst = 0;
    if (show == kListPage)
    {
        net::FetchServerList();
    }
    if (host && gMaps.empty())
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
        gTitle = gTitle.empty() ? gName : gTitle;
        gPublic = Load("HostPublic") != "0";
    }
    Layout(pFrontend);
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    page.mCurrentOptionIdx = show == kHostPage ? kStart : show == kJoinPage ? kJoin : kRefresh;
    page.mDefaultOptionIdx = page.mCurrentOptionIdx;
}

// Left (-1) or right (1) on a host page's value: a map's players are its own, the bots leave the host a place
void Change(int option, int step)
{
    if (option == kMap)
    {
        gMap = (gMap + gMaps.size() + step) % gMaps.size();
        gPlayers = gMapPlayers[gMap];
    }
    else if (option == kPlayers)
    {
        gPlayers = (gPlayers + net::kMaxPlayers - 1 + step) % net::kMaxPlayers + 1;
    }
    else if (option == kPublic)
    {
        gPublic = !gPublic;
    }
    else
    {
        gBots = (gBots + gPlayers + step) % gPlayers;
    }
    gBots = std::min(gBots, gPlayers - 1);
    snd1.mObjectType = step > 0 ? 2 : 1;
}

std::string Address(const std::string& host, int port)
{
    return port == net::kDefaultPort ? host : host + ":" + std::to_string(port);
}

void StopHosting(const std::string& status)
{
    if (gHosting)
    {
        net::StopHost();
    }
    gHosting = false;
    gStarting = false;
    gStatus = status;
}

void StartHosting()
{
    if (gName.empty())
    {
        gStatus = "type a name on the join page";
        return;
    }
    Save();
    net::HostSettings settings;
    settings.map = gMaps.empty() ? "" : gMaps[gMap];
    settings.players = gPlayers;
    settings.bots = gBots;
    settings.title = gTitle;
    settings.listed = gPublic;
    gCode.clear();
    std::string error;
    gHosting = gStarting = net::StartHost(settings, &error);
    gStatus = gStarting ? "" : error;
}

// The host's server: its port, then the router's answer, then the join; each step on the page, the addresses to share
// also over the game once it runs
void PollHost()
{
#if defined(SDL_PLATFORM_WINDOWS)
    const std::string firewall = "Windows may ask to let reG2 through its firewall. Allow it. ";
#else
    const std::string firewall;
#endif
    const net::HostStatus host = net::GetHostStatus();
    if (!host.running)
    {
        StopHosting("The server didn't start. " + host.ended);
        return;
    }
    // "code K7Q2MX, <whether players reach it>", or why there is none; on the page as soon as it comes
    gCode = host.coordinator.compare(0, 5, "code ") ? "" : host.coordinator.substr(5, 6);
    if (!host.port || host.upnp.empty() || (gPublic && host.coordinator.empty()))
    {
        gStatus = firewall + (!host.port            ? "Starting the server..."
                              : host.upnp.empty() ? "Server started on port " + std::to_string(host.port) + ". Opening the port on the router..."
                                                  : "Listing the game...");
        return;
    }
    gStarting = false;
    // The page's font has no ':': "<address> port <port>" there, "<address>:<port>" over the game
    const std::string lan = net::LanAddress();
    const std::string port = std::to_string(host.port);
    std::vector<std::string> inGame;
    if (!gCode.empty())
    {
        inGame.push_back("Join code: " + gCode);
    }
    const std::string listed = !gPublic        ? ""
                               : gCode.empty() ? "The server list didn't answer: no join code. "
                                               : "Friends join with the code " + gCode + ", or from the server list. ";
    if (isdigit((unsigned char)host.upnp[0]))
    {
        const std::string open = host.upnp.substr(0, host.upnp.find(' '));
        const size_t colon = open.rfind(':');
        const int outside = atoi(open.c_str() + colon + 1);
        const std::string address = open.substr(0, colon) + (outside == net::kDefaultPort ? "" : " port " + std::to_string(outside));
        const bool privateAddress = host.upnp.find("private") != std::string::npos;
        gStatus = privateAddress
                      ? "The router opened the port, but its address " + address + " is private (another router is in front). Players on the internet may not reach you."
                      : "The router opened the port. Players on the internet join at " + address + ".";
        inGame.push_back((privateAddress ? "Another router may block " : "Players join at ") + Address(open.substr(0, colon), outside));
    }
    else
    {
        gStatus = "No port opened on the router (" + host.upnp + "). For the internet, forward UDP port " + port + " to this machine.";
        inGame.push_back("The router didn't open port " + port);
    }
    gStatus = listed + gStatus;
    if (!lan.empty())
    {
        gStatus += " On your network they join at " + lan + (host.port == net::kDefaultPort ? "" : " port " + port) + ".";
        inGame.push_back("On your network: " + Address(lan, host.port));
    }
    SDL_Log("Network page: hosting on port %d, %s", host.port, gStatus.c_str());
    NetMenu_ShowInGame(inGame);
    std::string error;
    gJoining = NetMenu_Join(Address("127.0.0.1", host.port), gName, &error);
    if (!gJoining)
    {
        StopHosting(error);
    }
}

// A game of the list or a code's: joined at its address if the coordinator reached it, else by its code through the
// coordinator, which opens a path through the host's router (hole punching)
void JoinListed(const net::ListedGame& g)
{
    if (!g.sameBuild)
    {
        gStatus = "This game runs reG2 " + (g.version.empty() ? std::string("of another version") : g.version) + ", you run " + port_BuildId() + ".";
    }
    else if (gName.empty())
    {
        gStatus = "type a name on the network page";
    }
    else
    {
        const bool direct = g.reachable && !g.address.empty();
        std::string error;
        gJoining = direct ? NetMenu_Join(g.address, gName, &error) : NetMenu_JoinCode(g.code, gName, &error);
        gStatus = !gJoining ? error : direct ? "" : kPunching;
    }
}

// The list page's selection <step> games up or down (from Refresh, the last game; past the last, Refresh), the games
// shown scrolled along; <scroll> scrolls them under it (the wheel)
void ListMove(MenuPage& page, int step, int scroll)
{
    const int games = (int)net::ServerList().size();
    int at = page.mCurrentOptionIdx == kRefresh ? -1 : (int)gFirst + page.mCurrentOptionIdx - 1; // -1: Refresh
    if (step)
    {
        at = at + step < -1 ? games - 1 : at + step >= games ? -1 : at + step;
        gFirst = at < 0 ? gFirst : at < (int)gFirst ? at : at >= (int)gFirst + kRows ? at - kRows + 1 : gFirst;
    }
    else
    {
        gFirst = (size_t)std::max(0, std::min((int)gFirst + scroll, games - kRows));
        at = std::max((int)gFirst, std::min(at, (int)gFirst + kRows - 1));
    }
    page.mCurrentOptionIdx = (u16)(at < 0 ? kRefresh : at - (int)gFirst + 1);
    snd1.mObjectType = step < 0 || scroll < 0 ? 1 : 2;
}

bool Input(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx == MENUPAGE_START_MENU)
    {
        // The picture beside the main menu (UpdateMenuScreen knows three options): ours shows the options' one
        const u16 option = pFrontend->mMenuPagesArray[MENUPAGE_START_MENU].mCurrentOptionIdx;
        pFrontend->mMenuScreen = option == 2 ? Options_0 : option == 3 ? Quit_2 : pFrontend->mMenuScreen;
        if (option == 2 && pFrontend->mReturnPressed)
        {
            // Ours too: the game's page change draws a level's picture for a frame (UpdateMenuScreen)
            pFrontend->ChangeMenuPage(kPage);
            ShowPage(pFrontend, kJoinPage);
            pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx = gAddress.empty() ? kAddress : kJoin;
            pFrontend->mMenuScreen = Options_0;
            snd1.mObjectType = 5;
            return true;
        }
        return false;
    }
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return false;
    }
    pFrontend->mMenuScreen = Options_0; // the main menu's picture for "Multiplayer" (the game's: a level's)
    bool pressed[256];
    for (int k = 0; k < 256; k++)
    {
        const bool down = (pFrontend->mKeys[k] & 0x80) != 0;
        pressed[k] = down && !(gPrevKeys[k] & 0x80);
        gPrevKeys[k] = pFrontend->mKeys[k];
    }
    MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    if (gPage == kListPage)
    {
        net::PollServerList();
        gFirst = gFirst < net::ServerList().size() ? gFirst : 0;
        Layout(pFrontend);
        page.mCurrentOptionIdx = std::min<u16>(page.mCurrentOptionIdx, (u16)(page.mNumberOfOptions - 1));
    }
    if (!gJoining && !gStarting && !gLookingUp && gEditing < 0)
    {
        if (gPage == kJoinPage)
        {
            const DiscordLine line = Discord();
            PointerSelects(pFrontend, page, kDiscord, kDiscordX - 4, line.mMiddle - 10, line.mRight + 4, line.mMiddle + 10);
        }
        for (int f = 0; f < page.mNumberOfOptions; f++)
        {
            const s16 y = page.mOptionsArray[f].mYPos;
            if (IsField(f))
            {
                const FieldBox box = Box(pFrontend, f);
                PointerSelects(pFrontend, page, (u16)f, box.mLeft, y, box.mRight, box.mBottom);
            }
            else if (gPage == kListPage && f > kRefresh)
            {
                PointerSelects(pFrontend, page, (u16)f, 296, y - 4, 630, y + kRowStep - 4); // both of a game's lines
            }
        }
    }
    bool handled = true;
    const u16 option = page.mCurrentOptionIdx;
    const bool upOrDown = pFrontend->mUpPressed || pFrontend->mDownPressed;
    if (gStarting)
    {
        PollHost();
        if (gStarting && pFrontend->mEscapePressed)
        {
            StopHosting("cancelled");
            snd1.mObjectType = 6;
        }
    }
    else if (gLookingUp)
    {
        net::ListedGame game;
        std::string machine;
        const net::FetchState state = net::CodeState(&game, &machine);
        if (state != net::kFetching)
        {
            gLookingUp = false;
            gStatus = state == net::kNotFound      ? "No game has the code " + gAddress + ". A code ends with its game."
                      : state == net::kUnreachable ? "Couldn't reach the server list to look up the code."
                                                   : "";
        }
        if ((state == net::kNotFound || state == net::kUnreachable) && !machine.empty())
        {
            // Not a game's code: a machine's name, as on a LAN
            std::string error;
            gJoining = NetMenu_Join(machine, gName, &error);
            gStatus = gJoining ? "" : gStatus;
        }
        else if (state == net::kFetched)
        {
            SDL_Log("Network page: code %s is %s's game at %s", gAddress.c_str(), game.name.c_str(), game.address.c_str());
            JoinListed(game);
        }
        else if (pFrontend->mEscapePressed)
        {
            gLookingUp = false;
            gStatus = "cancelled";
            snd1.mObjectType = 6;
        }
    }
    else if (gJoining)
    {
        std::string error;
        const int result = NetMenu_Poll(&error);
        if (result > 0)
        {
            gJoining = false;
            gHosting = false;
            gStatus = "";
            StartGame(pFrontend);
        }
        else if (result < 0)
        {
            gJoining = false;
            StopHosting(error);
        }
        else if (pFrontend->mEscapePressed)
        {
            NetMenu_Cancel();
            gJoining = false;
            StopHosting("cancelled");
            snd1.mObjectType = 6;
        }
    }
    else if (gEditing >= 0)
    {
        Type(pressed);
    }
    else if (gPage == kHostPage && option <= kPublic && (pFrontend->mLeftPressed || pFrontend->mRightPressed))
    {
        Change(option, pFrontend->mRightPressed ? 1 : -1);
    }
    else if (gPage == kListPage && (upOrDown || ((pFrontend->mLeftPressed || pFrontend->mRightPressed) && option > kRefresh)))
    {
        gStatus = "";
        // The wheel up is right (OriginalPageMouse): earlier games
        ListMove(page, pFrontend->mUpPressed ? -1 : pFrontend->mDownPressed ? 1 : 0, pFrontend->mRightPressed ? -1 : pFrontend->mLeftPressed ? 1 : 0);
        Layout(pFrontend);
    }
    else if (pFrontend->mReturnPressed)
    {
        if (IsField(option))
        {
            gEditing = option;
            gBefore = Field(option);
        }
        else if (gPage == kHostPage && option <= kPublic)
        {
            Change(option, 1);
        }
        else if (gPage == kHostPage)
        {
            StartHosting();
        }
        else if (gPage == kListPage && option == kRefresh)
        {
            gStatus = "";
            if (net::ServerListState() != net::kFetching)
            {
                net::FetchServerList();
            }
        }
        else if (gPage == kListPage)
        {
            gStatus = "";
            JoinListed(net::ServerList()[gFirst + option - 1]);
        }
        else if (option == kHost || option == kList)
        {
            ShowPage(pFrontend, option == kHost ? kHostPage : kListPage);
        }
        else if (option == kDiscord)
        {
            SDL_Log("Network page: opening %s", kDiscordUrl);
            gStatus = SDL_OpenURL(kDiscordUrl) ? "opening discord in your browser" : "couldn't open a browser";
        }
        else if (gAddress.empty() || gName.empty())
        {
            gStatus = gAddress.empty() ? "type the server's address or a game's code" : "type a name";
        }
        else if (net::IsJoinCode(gAddress))
        {
            Save();
            net::LookUpCode(gAddress);
            gLookingUp = true;
            gStatus = "";
        }
        else
        {
            std::string error;
            Save();
            gJoining = NetMenu_Join(gAddress, gName, &error);
            gStatus = gJoining ? "" : error;
        }
        snd1.mObjectType = 5;
    }
    else if (pFrontend->mEscapePressed && gPage != kJoinPage)
    {
        const u16 from = gPage == kHostPage ? kHost : kList;
        ShowPage(pFrontend, kJoinPage);
        page.mCurrentOptionIdx = from;
        snd1.mObjectType = 6;
    }
    else if (pFrontend->mEscapePressed)
    {
        pFrontend->ChangeMenuPage(MENUPAGE_START_MENU);
        pFrontend->mMenuScreen = Options_0; // "Multiplayer" still chosen there
        snd1.mObjectType = 6;
    }
    else
    {
        handled = false; // up and down: the game's
    }
    Refresh(pFrontend);
    return handled;
}

void Rect(f32 left, f32 top, f32 right, f32 bottom, u32 rgb)
{
    const f32 xyuv[24] = {left, top, 0, 0, right, top, 0, 0, right, bottom, 0, 0, left, top, 0, 0, right, bottom, 0, 0, left, bottom, 0, 0};
    const u32 rgba = ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16) | 0xFF000000u;
    const u32 colours[6] = {rgba, rgba, rgba, rgba, rgba, rgba};
    port_DrawPicture(-1, 0, 0, NULL, xyuv, colours, 6, true);
}

// A field's value, its end where it's too long, with the cursor while it's typed into; in its box
void DrawField(Frontend* pFrontend, int field)
{
    const FieldBox box = Box(pFrontend, field);
    const bool selected = pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx == field;
    // Its edge brighter when chosen, white while typed into
    Rect(box.mLeft, box.mTop, box.mRight, box.mBottom, gEditing == field ? 0xFFFFFF : selected ? 0xA0A0A0 : 0x686868);
    Rect(box.mLeft + 1, box.mTop + 1, box.mRight - 1, box.mBottom - 1, 0x141414);
    const std::string cursor = gEditing == field && (gBlink / 8) % 2 ? "_" : "";
    std::string text = Field(field);
    wchar_t wide[50];
    SetText(wide, text + cursor);
    const s32 room = (s32)box.mRight - 4 - box.mTextX;
    const u16 font = pFrontend->mNormalFont;
    while (text.size() > 1 && Frontend::GetMaxTextWidth(wide, font) > room)
    {
        text.erase(0, 1);
        SetText(wide, ".." + text + cursor);
    }
    DrawStringDefaultPalette(wide, box.mTextX, box.mTextY, font, 1);
}

// The pad's typing keys, in the status's place while a field is typed into with it
void DrawPadHints()
{
    if (gEditing < 0 || !PortMenu::PadMode())
    {
        return;
    }
    // The small font draws ':' as ';'
    wchar_t wide[50];
    SetText(wide, "Up and down  change the letter");
    DrawStringDefaultPalette(wide, 300, kStatusY, gFrontendFont7, 1);
    SetText(wide, "Right  next letter    left  erase");
    DrawStringDefaultPalette(wide, 300, kStatusY + 15, gFrontendFont7, 1);
    f32 x = 300;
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
            PortPrompts::Draw(key.mGlyph, x, kStatusY + 30 + 8.0f, size, 0xFFFFFF, false);
            x += PortPrompts::Width(key.mGlyph, size) + 5;
        }
        SetText(wide, glyphs ? key.mText : key.mKey);
        DrawStringDefaultPalette(wide, (s32)x, kStatusY + 30, gFrontendFont7, 1);
        x += Frontend::GetMaxTextWidth(wide, gFrontendFont7) + 16;
    }
}

// Text in the small font, right-aligned on <right> when <right> isn't 0, red when chosen as the selected options and
// yellow for a warning
void Small(const std::string& text, s32 x, s32 y, bool right, bool selected, bool warning = false)
{
    wchar_t wide[50];
    std::string t = text;
    for (char& c : t)
    {
        c = c == '-' ? ' ' : c; // the small font has no '-'
    }
    SetText(wide, t);
    x -= right ? Frontend::GetMaxTextWidth(wide, gFrontendFont7) : 0;
    if (selected || warning)
    {
        DrawString(wide, x, y, gFrontendFont7, 1, palette_types_enum::font_remaps_8, warning ? 15 : 10, 0, 0);
    }
    else
    {
        DrawStringDefaultPalette(wide, x, y, gFrontendFont7, 1);
    }
}

// The list page's games beside their names (the options): players right of the name, then a line under it with the
// map, and the ping, else the host's region, or that it runs another version
void DrawList(Frontend* pFrontend)
{
    const MenuPage& page = pFrontend->mMenuPagesArray[kPage];
    const std::vector<net::ListedGame>& games = net::ServerList();
    for (int r = 0; r < kRows && gFirst + r < games.size(); r++)
    {
        const net::ListedGame& g = games[gFirst + r];
        const s32 y = kRowY + r * kRowStep;
        const bool selected = page.mCurrentOptionIdx == kRefresh + 1 + r;
        wchar_t wide[50];
        SetText(wide, std::to_string(g.players) + "/" + std::to_string(g.max));
        const u16 font = selected ? pFrontend->mSelectedFont : pFrontend->mNormalFont;
        DrawStringDefaultPalette(wide, 626 - Frontend::GetMaxTextWidth(wide, font), y, font, 1);
        Small(g.map, 303, y + 19, false, selected);
        const std::string where = g.pingMs >= 0 ? std::to_string(g.pingMs) + " ms" : g.reachable ? "" : g.region;
        Small(g.sameBuild ? where : "other version", 626, y + 19, true, selected, !g.sameBuild);
    }
}

// Over the page the game drew: the fields' values, and Discord's line, red when chosen as the selected options
void DrawPage(Frontend* pFrontend)
{
    if (pFrontend->mCurrentPageIdx != kPage)
    {
        return;
    }
    DrawPadHints();
    if (gPage == kListPage)
    {
        DrawList(pFrontend);
        return;
    }
    if (gPage == kHostPage)
    {
        DrawField(pFrontend, kTitle);
        const std::string values[4] = {gMaps.empty() ? "" : gMapTitles[gMap], std::to_string(gPlayers), std::to_string(gBots), gPublic ? "Yes" : "No"};
        for (int i = kMap; i <= kPublic; i++)
        {
            wchar_t wide[50];
            SetText(wide, values[i]);
            const MenuItem& label = pFrontend->mMenuPagesArray[kPage].mOptionsArray[i];
            DrawStringDefaultPalette(wide, 626 - Frontend::GetMaxTextWidth(wide, pFrontend->mNormalFont), label.mYPos, pFrontend->mNormalFont, 1);
        }
        return;
    }
    DrawField(pFrontend, kAddress);
    DrawField(pFrontend, kName);
    DiscordLine line = Discord();
    if (line.mKeySize > 0)
    {
        PortPrompts::Draw(PortPrompts::kDiscord, kDiscordX, line.mMiddle, line.mKeySize, 0xFFFFFF, false);
    }
    if (pFrontend->mMenuPagesArray[kPage].mCurrentOptionIdx == kDiscord)
    {
        DrawString(line.mText, (s32)line.mTextX, kDiscordY, gFrontendFont7, 1, palette_types_enum::font_remaps_8, 10, 0, 0);
    }
    else
    {
        DrawStringDefaultPalette(line.mText, (s32)line.mTextX, kDiscordY, gFrontendFont7, 1);
    }
}
} // namespace

void NetMenu_SetStatus(const std::string& status)
{
    gStatus = status;
}

int NetMenu_Page()
{
    return kPage;
}

void NetMenu_Install()
{
    gPortFrontendSetup = Setup;
    gPortFrontendInput = Input;
    gPortFrontendDraw = DrawPage;
}
