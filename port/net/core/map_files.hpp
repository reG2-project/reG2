// port/net core (port/docs/netcode.md, "Map downloads"): a map as its files' contents, what a server announces and a
// client finds or downloads; and the transfer's plain logic, a client's requests and a server's turns
#pragma once
#include "bitstream.hpp"
#include "sha256.hpp"
#include <deque>
#include <functional>
#include <map>
#include <stdint.h>
#include <string>
#include <vector>

namespace net
{
const uint32_t kMaxMapFileBytes = 16u << 20; // a downloaded file, at most
const uint32_t kMaxMapBytes = 32u << 20; // a map's three files
const uint32_t kChunkBytes = 16u << 10; // a kMsgFileChunk's data, at most
const int kRequestsInFlight = 4; // a client's requests waiting for their chunk
const size_t kMaxQueuedRequests = 8; // a server keeps this many of a client's requests, ignores more

enum MapFileKind
{
    kMapGmp,
    kMapSty,
    kMapScr,
    kMapFileKinds
};

struct MapFile
{
    std::string name; // in data/, a bare name (BareFileName)
    uint32_t size = 0;
    Sha256 hash;
    bool operator==(const MapFile& o) const { return name == o.name && size == o.size && hash == o.hash; }
};

struct MapManifest
{
    std::string name; // data/<name>.mmp on the server
    std::string title; // as players know it (MapTitle)
    uint8_t players = 0; // the players it is made for (MapOwnPlayers), shown
    MapFile files[kMapFileKinds];
    Sha256 Id() const; // the SHA-256 of the three files' SHA-256s
    uint32_t Bytes() const;
    bool operator==(const MapManifest& o) const
    {
        return name == o.name && title == o.title && players == o.players && files[0] == o.files[0] && files[1] == o.files[1] && files[2] == o.files[2];
    }
};

void WriteManifest(BitWriter& w, const MapManifest& m);
bool ReadManifest(BitReader& r, MapManifest& m);
// "" if a client may look for or download <m>'s files: bare names, sizes within the caps; else what is wrong
std::string BadManifest(const MapManifest& m);

// A client's download of some files (by hash, with their size), each from the bytes it has already: the requests to
// send next and the chunks that came, checked against what was asked
class FileFetch
{
  public:
    struct Want
    {
        Sha256 hash;
        uint32_t size = 0, have = 0;
    };
    void Start(const std::vector<Want>& files);
    // Requests to send now (hash and offset), kRequestsInFlight at most outstanding
    std::vector<std::pair<Sha256, uint32_t>> NextRequests();
    // A chunk: 1 taken (append <size> bytes to that file), 0 not one we asked for, -1 the server can't send it
    int OnChunk(const Sha256& hash, uint32_t offset, uint32_t size);
    bool Done() const;
    bool FileDone(const Sha256& hash) const;
    uint64_t Have() const;
    uint64_t Total() const;

  private:
    std::vector<Want> mFiles;
    struct Asked
    {
        Sha256 hash;
        uint32_t offset;
    };
    std::deque<Asked> mAsked; // in the order sent: the server answers in that order
    size_t mNext = 0; // the file being asked for
    uint32_t mNextOffset = 0;
};

// A server's turns at sending chunks: each client's requests kept in order, a budget of bytes filled every tick and
// spent on at most <maxServed> clients at once, round robin
class ChunkTurns
{
  public:
    void Configure(uint32_t bytesPerTick, int maxServed);
    bool Request(uint32_t peer, const Sha256& hash, uint32_t offset); // false: dropped (queue full)
    void Forget(uint32_t peer);
    // This tick's chunks to send: (peer, hash, offset, length); <sizeOf> gives a file's size by hash (0: unknown,
    // answered with an empty chunk)
    struct Send
    {
        uint32_t peer;
        Sha256 hash;
        uint32_t offset, length;
    };
    std::vector<Send> Tick(const std::function<uint32_t(const Sha256&)>& sizeOf);
    size_t Waiting() const { return mQueues.size(); }

  private:
    struct Queue
    {
        std::deque<std::pair<Sha256, uint32_t>> requests;
    };
    std::map<uint32_t, Queue> mQueues;
    std::vector<uint32_t> mServed; // the clients being served, in arrival order
    uint32_t mBytesPerTick = 0;
    int mMaxServed = 4;
    uint64_t mBudget = 0;
    size_t mTurn = 0;
};

} // namespace net
