// port/net core: see map_files.hpp.
#include "map_files.hpp"
#include "protocol.hpp"

namespace
{
const char* const kExtensions[net::kMapFileKinds] = {".gmp", ".sty", ".scr"};

void WriteHash(net::BitWriter& w, const net::Sha256& h)
{
    w.Bytes(h.b, sizeof(h.b));
}

bool ReadHash(net::BitReader& r, net::Sha256& h)
{
    return r.Bytes(h.b, sizeof(h.b));
}

void WriteName(net::BitWriter& w, const std::string& s)
{
    const size_t n = s.size() < 64 ? s.size() : 64;
    w.VarU((uint32_t)n);
    w.Bytes(s.data(), n);
}

bool ReadName(net::BitReader& r, std::string& s)
{
    const uint32_t n = r.VarU();
    if (n > 64)
    {
        return false;
    }
    s.resize(n);
    return r.Bytes(&s[0], n);
}
} // namespace

net::Sha256 net::MapManifest::Id() const
{
    Sha256Hasher h;
    for (const MapFile& f : files)
    {
        h.Update(f.hash.b, sizeof(f.hash.b));
    }
    return h.Final();
}

uint32_t net::MapManifest::Bytes() const
{
    uint64_t n = 0;
    for (const MapFile& f : files)
    {
        n += f.size;
    }
    return n > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)n;
}

void net::WriteManifest(BitWriter& w, const MapManifest& m)
{
    WriteName(w, m.name);
    WriteName(w, m.title);
    w.Bits(m.players, 8);
    for (const MapFile& f : m.files)
    {
        WriteName(w, f.name);
        w.VarU(f.size);
        WriteHash(w, f.hash);
    }
}

bool net::ReadManifest(BitReader& r, MapManifest& m)
{
    bool ok = ReadName(r, m.name) && ReadName(r, m.title);
    m.players = (uint8_t)r.Bits(8);
    for (MapFile& f : m.files)
    {
        ok = ok && ReadName(r, f.name);
        f.size = r.VarU();
        ok = ok && ReadHash(r, f.hash);
    }
    return ok && !r.Overflow();
}

std::string net::BadManifest(const MapManifest& m)
{
    if (!BareFileName(m.name, ""))
    {
        return "the map's name isn't a plain file name";
    }
    uint64_t total = 0;
    for (int k = 0; k < kMapFileKinds; k++)
    {
        const MapFile& f = m.files[k];
        if (!BareFileName(f.name, kExtensions[k]))
        {
            return std::string("its ") + (kExtensions[k] + 1) + " name isn't a plain file name in data/";
        }
        if (f.size == 0 || f.size > kMaxMapFileBytes)
        {
            return "data/" + Printable(f.name) + " is " + std::to_string(f.size) + " bytes (16 MB at most)";
        }
        total += f.size;
    }
    if (total > kMaxMapBytes)
    {
        return "its files are " + std::to_string(total >> 20) + " MB (32 at most)";
    }
    return "";
}

void net::FileFetch::Start(const std::vector<Want>& files)
{
    mFiles = files;
    mAsked.clear();
    mNext = 0;
    mNextOffset = mFiles.empty() ? 0 : mFiles[0].have;
}

std::vector<std::pair<net::Sha256, uint32_t>> net::FileFetch::NextRequests()
{
    std::vector<std::pair<Sha256, uint32_t>> out;
    while (mAsked.size() < (size_t)kRequestsInFlight && mNext < mFiles.size())
    {
        const Want& f = mFiles[mNext];
        if (mNextOffset >= f.size)
        {
            mNext++;
            mNextOffset = mNext < mFiles.size() ? mFiles[mNext].have : 0;
            continue;
        }
        mAsked.push_back(Asked{f.hash, mNextOffset});
        out.push_back(std::make_pair(f.hash, mNextOffset));
        mNextOffset += f.size - mNextOffset < kChunkBytes ? f.size - mNextOffset : kChunkBytes;
    }
    return out;
}

int net::FileFetch::OnChunk(const Sha256& hash, uint32_t offset, uint32_t size)
{
    if (mAsked.empty() || mAsked.front().hash != hash || mAsked.front().offset != offset)
    {
        return 0;
    }
    for (Want& f : mFiles)
    {
        if (f.hash != hash || f.have != offset)
        {
            continue;
        }
        const uint32_t expected = f.size - offset < kChunkBytes ? f.size - offset : kChunkBytes;
        if (size != expected)
        {
            return size == 0 ? -1 : 0;
        }
        f.have += size;
        mAsked.pop_front();
        return 1;
    }
    return 0;
}

bool net::FileFetch::Done() const
{
    for (const Want& f : mFiles)
    {
        if (f.have < f.size)
        {
            return false;
        }
    }
    return true;
}

bool net::FileFetch::FileDone(const Sha256& hash) const
{
    for (const Want& f : mFiles)
    {
        if (f.hash == hash)
        {
            return f.have >= f.size;
        }
    }
    return false;
}

uint64_t net::FileFetch::Have() const
{
    uint64_t n = 0;
    for (const Want& f : mFiles)
    {
        n += f.have;
    }
    return n;
}

uint64_t net::FileFetch::Total() const
{
    uint64_t n = 0;
    for (const Want& f : mFiles)
    {
        n += f.size;
    }
    return n;
}

void net::ChunkTurns::Configure(uint32_t bytesPerTick, int maxServed)
{
    mBytesPerTick = bytesPerTick;
    mMaxServed = maxServed;
}

bool net::ChunkTurns::Request(uint32_t peer, const Sha256& hash, uint32_t offset)
{
    Queue& q = mQueues[peer];
    if (q.requests.size() >= kMaxQueuedRequests)
    {
        return false;
    }
    q.requests.push_back(std::make_pair(hash, offset));
    return true;
}

void net::ChunkTurns::Forget(uint32_t peer)
{
    mQueues.erase(peer);
    for (size_t i = 0; i < mServed.size(); i++)
    {
        if (mServed[i] == peer)
        {
            mServed.erase(mServed.begin() + (long)i);
            break;
        }
    }
}

std::vector<net::ChunkTurns::Send> net::ChunkTurns::Tick(const std::function<uint32_t(const Sha256&)>& sizeOf)
{
    // Clients waiting their turn come in as others finish
    for (const auto& q : mQueues)
    {
        bool served = false;
        for (uint32_t p : mServed)
        {
            served = served || p == q.first;
        }
        if (!served && (int)mServed.size() < mMaxServed)
        {
            mServed.push_back(q.first);
        }
    }
    const uint64_t cap = 4ull * kChunkBytes + mBytesPerTick; // an idle server doesn't save up a burst
    mBudget = mBudget + mBytesPerTick < cap ? mBudget + mBytesPerTick : cap;
    std::vector<Send> out;
    while (!mServed.empty())
    {
        mTurn %= mServed.size();
        const uint32_t peer = mServed[mTurn];
        Queue& q = mQueues[peer];
        if (q.requests.empty())
        {
            mQueues.erase(peer);
            mServed.erase(mServed.begin() + (long)mTurn);
            continue;
        }
        const std::pair<Sha256, uint32_t> r = q.requests.front();
        const uint32_t size = sizeOf(r.first);
        const uint32_t length = r.second < size ? (size - r.second < kChunkBytes ? size - r.second : kChunkBytes) : 0;
        if (length > mBudget)
        {
            break;
        }
        mBudget -= length;
        q.requests.pop_front();
        out.push_back(Send{peer, r.first, r.second, length});
        mTurn++;
    }
    return out;
}
