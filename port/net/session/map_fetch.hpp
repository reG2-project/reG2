// port/net (port/docs/netcode.md, "Map downloads"): a client's download of a map's files it lacks, over its
// connection's download channel, into the cache
#pragma once
#include "../core/protocol.hpp"
#include "../transport/transport.hpp"
#include "map_store.hpp"
#include <string>

namespace net
{
class MapFetch
{
  public:
    // <m>'s files looked for, those lacking asked for by Pump; false: <m> is refused (BadManifest: Error() says why)
    bool Start(const MapManifest& m);
    void Stop(); // a download stopped where it is: its part goes on next time
    bool Active() const { return mActive; }
    bool Ready() const { return mReady; } // all of the map's files found
    const std::string& Error() const { return mError; } // failed: why ("" otherwise)
    const MapManifest& Map() const { return mMap; }
    const std::string* Paths() const { return mPaths; } // once Ready (FindMapFiles)
    // The requests due (on kChannelDownload), and a stall's timeout
    void Pump(Transport* transport);
    // A kMsgFileChunk (its type read): written to the cache; the map Ready once its last file is checked
    void OnChunk(BitReader& r);
    // What the download screen shows: the map, the bytes, and the map check once they are all here
    struct State
    {
        bool active = false, checking = false;
        std::string title;
        uint64_t have = 0, total = 0;
        int Percent() const { return total ? (int)(have * 100 / total) : 0; }
    };
    State Progress() const;

  private:
    void Fail(const std::string& why);
    void OnChunkDone(); // the files whose bytes are all here checked and kept
    MapManifest mMap;
    FileFetch mFetch;
    std::string mPaths[kMapFileKinds];
    std::string mError;
    bool mActive = false, mReady = false;
    bool mChecking = false; // all bytes here: the checks run at a later Pump, once a frame showed it
    int mCheckWait = 0;
    long long mLastProgressMs = 0;
};
} // namespace net
