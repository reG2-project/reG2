// The game side of port/net/tests/fuzz_net.cpp: every engine:: function the session calls, doing nothing (the
// fuzzer reaches the session's own code, not the game's), the transports the session creates (fuzz_net.cpp's), and
// the fields schema.cpp gets from the game files, from testdata/net_schema.txt (port/net/scripts/dump_schema.sh).
#include "engine/engine.hpp"
#include "engine/internal.hpp"
#include "engine/dev/dev.hpp"
#include "engine/dev/comfort.hpp"
#include "maps.hpp"
#include "session/upnp.hpp"
#include "Source/ObjectDefinitions.hpp"
#include "Source/gtx_0x106C.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>
#include <type_traits>
#undef fopen // the compat layer's port_fopen, defined here

gtx_0x106C* gGtx_0x106C; // none: sanitize.cpp checks the remaps and models only with the game's data
ObjectDefinitions* gObjectDefinitions;
s16 gtx_0x106C::GetPaletteBaseOfType(s32 palette_type) const
{
    return 0;
}
int gFuzzPlayers = 4;
net::Transport* FuzzTransport(); // fuzz_net.cpp

FILE* port_fopen(const char* path, const char* mode)
{
    return fopen(path, mode);
}

namespace
{
net::Schema& gDump = *new net::Schema(); // testdata/net_schema.txt, for the process' life

int FieldIndex(const net::EntityType& t, const char* name)
{
    for (size_t i = 0; i < t.fields.size(); i++)
    {
        if (!strcmp(t.fields[i].name, name))
        {
            return (int)i;
        }
    }
    fprintf(stderr, "fuzz: no field %s in %s (testdata/net_schema.txt)\n", name, t.name);
    abort();
}

const char* Keep(const char* name) // for the process' life (never freed: no leak report)
{
    static std::deque<std::string>* sNames = new std::deque<std::string>();
    sNames->push_back(name);
    return sNames->back().c_str();
}

bool LoadSchema(const char* path)
{
    FILE* f = fopen(path, "r");
    if (!f)
    {
        fprintf(stderr, "fuzz: can't read %s\n", path);
        abort();
    }
    char line[256], name[200];
    int bits, isSigned;
    while (fgets(line, sizeof(line), f))
    {
        if (sscanf(line, "type %199s", name) == 1)
        {
            gDump.types.push_back(net::EntityType{Keep(name), {}});
        }
        else if (sscanf(line, "%199s %d %d", name, &bits, &isSigned) == 3 && !gDump.types.empty())
        {
            gDump.types.back().fields.push_back(net::FieldDesc{Keep(name), (uint8_t)bits, isSigned != 0});
        }
    }
    fclose(f);
    return true;
}
const bool gLoaded = LoadSchema(NET_TESTDATA "/net_schema.txt"); // before kPedPhase, which is set from it

// The dump's fields of <type> after <after> and before <before> (NULL: to the end): what a game file appends
void Append(std::vector<net::FieldDesc>& out, int type, const char* after, const char* before)
{
    const net::EntityType& t = gDump.types[type];
    const int to = before ? FieldIndex(t, before) : (int)t.fields.size();
    out.insert(out.end(), t.fields.begin() + FieldIndex(t, after) + 1, t.fields.begin() + to);
}
} // namespace

const int net::engine::kPedPhase = FieldIndex(gDump.types[net::engine::kEntityPed], "phase");

// The game's schema (schema.cpp) as the dump has it, else the dump is stale: port/net/scripts/dump_schema.sh
void FuzzCheckSchema()
{
    const net::Schema& s = net::engine::NetSchema();
    bool same = s.types.size() == gDump.types.size();
    for (size_t k = 0; same && k < s.types.size(); k++)
    {
        same = s.types[k].fields.size() == gDump.types[k].fields.size();
        for (size_t i = 0; same && i < s.types[k].fields.size(); i++)
        {
            const net::FieldDesc &a = s.types[k].fields[i], &b = gDump.types[k].fields[i];
            same = !strcmp(a.name, b.name) && a.bits == b.bits && a.isSigned == b.isSigned;
        }
    }
    if (!same)
    {
        fprintf(stderr, "fuzz: testdata/net_schema.txt isn't schema.cpp's: port/net/scripts/dump_schema.sh\n");
        abort();
    }
}

namespace net
{
std::string MapTitle(const std::string& name)
{
    return name;
}
bool Playable(const std::string& name, const std::string& gmp, const char* then)
{
    return true;
}
int MapOwnPlayers(const std::string& name)
{
    return 0;
}
uint16_t UpnpPort()
{
    return 0;
}
const char* UpnpState(std::string* publicAddress)
{
    return "";
}
uint32_t LocalAddressToward(const RawAddress& to)
{
    return 0;
}
Transport* CreateServerTransport(uint16_t port, uint32_t maxPeers, std::string* error)
{
    return FuzzTransport();
}
Transport* CreateClientTransport(const char* host, uint16_t port, std::string* error)
{
    return FuzzTransport();
}
Transport* CreatePunchTransport(const char* coordinatorHost, uint16_t coordinatorPort, const std::string& code, std::string* error)
{
    return FuzzTransport();
}
Transport* CreateConditioner(Transport* inner, const LinkShape& shape)
{
    return inner;
}

namespace engine
{
bool CarHasPhysics(const EntityState& e)
{
    static const int sCp1X = FieldIndex(gDump.types[kEntityCar], "mCp1.x");
    return e.f[sCp1X] != 0;
}
void CarPhysicsFields(std::vector<FieldDesc>& out) // and CarAiFields': both follow "flags"
{
    Append(out, kEntityCar, "flags", "age");
}
void CarAiFields(std::vector<FieldDesc>& out)
{
}
void PedStateFields(std::vector<FieldDesc>& out)
{
    Append(out, kEntityPed, "state", "phase");
}
void ShotMotionFields(std::vector<FieldDesc>& out)
{
    Append(out, kEntityShot, "born", NULL);
}
Round& CurrentRound()
{
    static Round sRound;
    return sRound;
}
SavedWorld::SavedWorld() : mImpl(nullptr)
{
}
SavedWorld::~SavedWorld()
{
}
void AddChatLine(const std::string& line) {}
void AnchorAttachments() {}
void Apply(const Snapshot& snap) {}
void ApplyScores(const Snapshot& snap) {}
void BuildNavMap(NavMap& out) {}
void Capture(Snapshot& out) {}
int CarModel(const EntityState& e) { return {}; }
bool CarSize(int model, float* pWidth, float* pLength) { return {}; }
void ChangeMap(const std::string& gmp, const std::string& sty, const std::string& scr, int players, int localPlayer, uint32_t tick, uint32_t endTick) {}
void ClientModeFrame() {}
void ComfortClientFrame(uint32_t frame, uint32_t tick, int slot, uint32_t input) {}
void ComfortCorrection(uint32_t id, float blocks, float x, float y) {}
void ComfortServerTick(uint32_t tick) {}
void CompareDivergence(const Snapshot& snap, uint32_t age) {}
void ComparePrediction(const Snapshot& snap) {}
uint32_t DataFileCrc(const std::string& name) { return {}; }
void DebugAnimLog(uint32_t frame) {}
void DebugArm(int player, int weapon, int ammo) {}
void DebugBlast(int player, int tenths) {}
void DebugCar(int player, int model) {}
void DebugCheckDrivers(const char* where, uint32_t snapTick) {}
void DebugCheckGridLists(const char* where, uint32_t snapTick) {}
bool DebugCheckPlayerCars(const char* where) { return {}; }
void DebugCheckShown(const char* where) {}
void DebugCheckStaleLinks(const char* where, uint32_t snapTick) {}
void DebugCheckTurrets(const char* where, uint32_t snapTick) {}
void DebugCheckWeapons(const char* where, uint32_t snapTick) {}
void DebugDeathLog(bool server) {}
void DebugFire(int player) {}
void DebugKill(int victim, int killer) {}
void DebugOwnCarDiff(const Snapshot& snap) {}
void DebugPatients(int player, int count, int fromBlocks) {}
void DebugPhase(int player, int what) {}
std::string DebugPlayerCar(int player, const Snapshot& snap) { return {}; }
void DebugPowerUp(int player, int powerUp) {}
void DebugSelfLog(uint32_t frame) {}
void DebugSetFrame(uint32_t frame) {}
void DebugShot(int player, int model) {}
void DebugSoundChannels(uint32_t frame) {}
void DebugStreak(int player) {}
void DebugTrain(int player, int train) {}
void DebugWanted(int player, int points) {}
bool Differs(const Snapshot& snap) { return {}; }
bool DrawnOffset(uint32_t id, int32_t* dx, int32_t* dy, int32_t* drot) { return {}; }
void DriveLog(bool server) {}
void DriverStats(const Snapshot& snap, int* pSent, int* pDriven, int* pSame) {}
void DumpNavMap(const NavMap& map, const char* path) {}
void DumpPeds(uint32_t tick, bool server) {}
void FireLog(bool server) {}
void FreshScores(int slot) {}
uint32_t GameCycle() { return {}; }
int GameGeneration() { return {}; }
long long GameNowUs() { return {}; }
bool GameRunning() { return true; }
void GangLog(bool server) {}
void GlideDead() {}
void GuardFatalPhases() {}
void GuardPeds() {}
void HoldStep() {}
void InstallSfxLog(bool server) {}
void InstallSpriteCheck() {}
void KeepMapChange(uint32_t tick) {}
void LeaveForMenu() {}
uint32_t LocalInput() { return {}; }
bool MapChangePending() { return {}; }
void MenuKey(uint32_t dik, uint16_t typed) {}
bool MenuOnPlayers() { return {}; }
bool MenuOpen() { return {}; }
std::string MissingMapFile(const std::string& gmp, const std::string& sty, const std::string& scr) { return {}; }
int NetworkWaitMs() { return {}; }
void NeverInGame(int slot) {}
void NewRound() {}
void NoteShownDead() {}
void OfferMenu(int ready, const std::string& vote, const std::string& invite) {}
bool PadMode() { return {}; }
void PedLog(const char* end) {}
int PickupModel(const EntityState& e) { return {}; }
int PlayerAmmo(const EntityState& e, int weapon) { return {}; }
uint32_t PlayerCarId(const EntityState& e) { return {}; }
bool PlayerChat(const EntityState& e, std::string* pLine) { return {}; }
int PlayerCount() { return gFuzzPlayers; }
int PlayerDeaths(const EntityState& e) { return {}; }
uint32_t PlayerDoorCarId(const EntityState& e) { return {}; }
Foci PlayerFoci(int player) { return {}; }
int PlayerFrags(const EntityState& e) { return {}; }
int PlayerHealth(const EntityState& e) { return {}; }
bool PlayerInCar(int player) { return {}; }
int PlayerMoney(const EntityState& e) { return {}; }
std::string PlayerName(int slot) { return {}; }
bool PlayerOf(const EntityState& e, int* pPlayer, uint32_t* pButtons) { return {}; }
int PlayerPoints(const EntityState& e) { return {}; }
bool PlayerPose(int player, float* pX, float* pY, float* pZ, int* pRot) { return {}; }
bool PlayerPosition(int player, float* pX, float* pY) { return {}; }
float PlayerViewRadius(int player) { return {}; }
bool PlayerWasted(int player) { return {}; }
int PlayerWeapon(const EntityState& e) { return {}; }
void PoolUse(int* pCars, int* pPeds, int* pChars) {}
void PoseLog(bool server) {}
bool PoseOf(const EntityState& e, Pose* out) { return {}; }
void Poses(std::vector<Pose>& out) {}
void PrintDivergence() {}
void PrintPredictionStats(uint32_t frame) {}
void PrintReplicaLog() {}
void PrintSoundDiag(const char* when) {}
void PutInGame(int slot, bool freshScore) {}
void PutLocalChat(const LocalChat& chat) {}
void ReplicaPositions(std::vector<ReplicaPos>& out) {}
void ReplicaStats(const Snapshot& snap, int* pCars, int* pPeds, float* pMaxDrift) {}
void ResimFrom(uint32_t tick) {}
void ResimStepStart() {}
void ResimTick(const uint32_t* buttons, int count) {}
bool Restorable(const SavedWorld& in) { return {}; }
void RestoreGame(const SavedWorld& in) {}
void SaveGame(SavedWorld& out, uint32_t tick) {}
bool ScoresHeld() { return {}; }
void SeedRandom(uint32_t seed) {}
bool SetDrawnOffset(uint32_t id, int32_t dx, int32_t dy, int32_t drot, float ease) { return {}; }
void SetFireGuessed(int player, bool guessed) {}
void SetInviteCard(const std::string& code, const std::string& router) {}
void SetNetBanner(const std::string& text) {}
void SetNetPanel(const std::vector<std::string>& lines) {}
void SetNetStatus(const std::string& corner, const std::string& centre) {}
void SetNetWarning(int level) {}
void SetPaceUs(int us) {}
void SetPlayerInput(int player, uint32_t buttons) {}
void SetPlayerName(int slot, const char* name) {}
void SetPlayerTyped(int player, uint32_t buttons, uint16_t typed) {}
void SetPose(const Pose& p) {}
void SetRoundPad(bool results) {}
void SetScoreboard(const Scoreboard* pBoard) {}
void SetServerMarker(int32_t x, int32_t y, int32_t z) {}
void SetSpawnLead(int player, int ticks) {}
void SetSpawnPlayers(int players) {}
void SetStandings(const std::vector<PlayerRow>& rows, int gameType) {}
void SetTickMs(int ms) {}
void ShapeUse(int* pSprites, int* pShapes, int* pUnheld) {}
void ShotLog(bool server) {}
bool ShotNow(const EntityState& e) { return {}; }
void ShotVisFrame() {}
void ShowHudMessage(const char* text) {}
bool SlotInGame(int slot) { return {}; }
int SnapshotGame(const Snapshot& snap) { return {}; }
int SpawnLead(int player) { return {}; }
std::string SpawnStats() { return {}; }
void StackLog(bool server) {}
void StartRandLog() {}
int TagSeconds(int slot) { return {}; }
LocalChat TakeLocalChat() { return {}; }
MenuChoice TakeMenuChoice() { return {}; }
void TakeOutOfGame(int slot) {}
void ThrowLog(bool server, uint32_t snap) {}
void TrafficDriverStats(const Snapshot& snap, int* pSent, int* pSame) {}
void TrainLog(bool server) {}
uint16_t TypedChar(uint32_t buttons) { return {}; }
void WeaponPickups(std::vector<PickupSpot>& out) {}
} // namespace engine
} // namespace net
