// port/net: see map_fetch.hpp.
#include "map_fetch.hpp"
#include <chrono>
#include <set>
#include <stdio.h>

namespace
{
const long long kStallMs = 120000; // no chunk for this long while asking: the server sends no more

long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string Mb(uint64_t bytes)
{
    char text[32];
    snprintf(text, sizeof(text), "%.1f", bytes / 1048576.0);
    return text;
}
} // namespace

bool net::MapFetch::Start(const MapManifest& m)
{
    mMap = m;
    mError = BadManifest(m);
    mReady = false;
    mActive = false;
    if (!mError.empty())
    {
        mError = "the server's map " + Printable(m.name) + ": " + mError;
        return false;
    }
    std::vector<FileFetch::Want> lacking;
    std::string damaged;
    mReady = FindMapFiles(m, mPaths, &lacking, &damaged);
    if (!damaged.empty())
    {
        printf("net: %s: downloaded again\n", Printable(damaged).c_str());
    }
    if (mReady)
    {
        return true;
    }
    mFetch.Start(lacking);
    mActive = true;
    mChecking = false;
    mLastProgressMs = NowMs();
    printf("net: downloading %s (%s): %s of %s MB to fetch\n", Printable(m.name).c_str(), m.Id().Hex().substr(0, 12).c_str(),
           Mb(mFetch.Total() - mFetch.Have()).c_str(), Mb(mFetch.Total()).c_str());
    mChecking = mFetch.Done(); // parts already whole: only their checks
    mCheckWait = 1;
    return true;
}

void net::MapFetch::Stop()
{
    mActive = false;
}

void net::MapFetch::Fail(const std::string& why)
{
    mError = why;
    mActive = false;
    printf("net: the download of %s failed: %s\n", Printable(mMap.name).c_str(), Printable(why).c_str());
}

void net::MapFetch::Pump(Transport* transport)
{
    if (mActive && mChecking && mCheckWait-- <= 0)
    {
        mChecking = false;
        OnChunkDone();
        return;
    }
    if (mChecking)
    {
        return;
    }
    if (!mActive || !transport)
    {
        return;
    }
    if (NowMs() - mLastProgressMs > kStallMs)
    {
        Fail("the server sent no more of the map");
        return;
    }
    for (const std::pair<Sha256, uint32_t>& r : mFetch.NextRequests())
    {
        BitWriter w;
        WriteFileRequest(w, r.first, r.second);
        transport->Send(0, kChannelDownload, w.Data().data(), w.ByteCount(), true);
    }
}

void net::MapFetch::OnChunk(BitReader& r)
{
    FileChunk c;
    if (!mActive || !ReadFileChunk(r, c))
    {
        return;
    }
    const int taken = mFetch.OnChunk(c.hash, c.offset, (uint32_t)c.data.size());
    if (taken < 0)
    {
        Fail("the server doesn't send its maps");
        return;
    }
    if (!taken)
    {
        return; // a request of a download stopped earlier
    }
    if (!AppendToCache(c.hash, c.offset, c.data.data(), c.data.size()))
    {
        Fail("can't write to cache/maps in the game folder");
        return;
    }
    mLastProgressMs = NowMs();
    mChecking = mFetch.Done();
    mCheckWait = 1;
}

void net::MapFetch::OnChunkDone()
{
    for (int kind = 0; mActive && kind < kMapFileKinds; kind++)
    {
        const MapFile& f = mMap.files[kind];
        if (mFetch.FileDone(f.hash) && mPaths[kind].empty())
        {
            const std::string problem = FinishCachedFile(mMap, kind);
            if (!problem.empty())
            {
                Fail(problem);
                return;
            }
            mPaths[kind] = "cache/maps/" + f.hash.Hex() + "/file";
        }
    }
    if (mActive && mFetch.Done())
    {
        mActive = false;
        std::string error;
        mReady = FindMapFiles(mMap, mPaths, NULL, &error);
        if (!mReady)
        {
            Fail(error.empty() ? "the map's files went missing" : error);
            return;
        }
        std::set<std::string> keep;
        for (const MapFile& f : mMap.files)
        {
            keep.insert(f.hash.Hex());
        }
        PruneMapCache(keep);
        printf("net: downloaded %s\n", Printable(mMap.name).c_str());
    }
}

net::MapFetch::State net::MapFetch::Progress() const
{
    State s;
    s.active = mActive;
    s.checking = mChecking;
    s.title = Printable(mMap.title.empty() ? mMap.name : mMap.title);
    s.have = mFetch.Have();
    s.total = mFetch.Total();
    return s;
}
