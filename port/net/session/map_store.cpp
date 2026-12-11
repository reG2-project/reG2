// port/net: see map_store.hpp.
#include "map_store.hpp"
#include "../core/map_check.hpp"
#include "../core/protocol.hpp"
#include <algorithm>
#include <limits.h>
#undef remove // the port's (compat/crt.hpp), a macro: std::filesystem's takes paths of our own
#include <filesystem>
#include <map>
#include <stdio.h>

namespace fs = std::filesystem;

namespace
{
struct Known
{
    uint64_t size = 0;
    fs::file_time_type time;
    net::Sha256 hash;
    std::string problem; // a cached file's map check
};
std::map<std::string, Known>& KnownFiles()
{
    static std::map<std::string, Known> sKnown;
    return sKnown;
}

std::string CacheDir(const net::Sha256& hash)
{
    return "cache/maps/" + hash.Hex();
}

bool ReadAll(const std::string& path, std::vector<uint8_t>& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        return false;
    }
    out.clear();
    uint8_t buffer[1 << 16];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0 && out.size() <= net::kMaxMapFileBytes)
    {
        out.insert(out.end(), buffer, buffer + n);
    }
    fclose(f);
    return true;
}

std::string CheckFile(int kind, const std::vector<uint8_t>& data)
{
    return kind == net::kMapGmp ? net::CheckGmp(data.data(), data.size())
           : kind == net::kMapSty ? net::CheckSty(data.data(), data.size())
                                  : net::CheckScr(data.data(), data.size());
}

// <path>'s hash (and map check for <kind> >= 0), read again only once it changed; false: no such file
bool Look(const std::string& path, int kind, Known* out)
{
    std::error_code ec;
    char real[PATH_MAX];
    const fs::path host = port_resolve_path(path.c_str(), real);
    const uint64_t size = fs::file_size(host, ec);
    if (ec)
    {
        return false;
    }
    const fs::file_time_type time = fs::last_write_time(host, ec);
    Known& k = KnownFiles()[path + (kind >= 0 ? "#checked" : "")];
    if (k.size == size && k.time == time && !k.hash.Empty())
    {
        *out = k;
        return true;
    }
    std::vector<uint8_t> data;
    if (!ReadAll(path, data))
    {
        return false;
    }
    k.size = size;
    k.time = time;
    k.hash = net::HashBytes(data.data(), data.size());
    k.problem = kind >= 0 ? CheckFile(kind, data) : "";
    *out = k;
    return true;
}

// Its use, for the least recently used cleanup: a file's time, as Windows sets no directory's
void Touch(const std::string& path)
{
    std::error_code ec;
    fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
}
} // namespace

bool net::FindMapFiles(const MapManifest& m, std::string paths[kMapFileKinds], std::vector<FileFetch::Want>* lacking, std::string* error)
{
    bool all = true;
    for (int kind = 0; kind < kMapFileKinds; kind++)
    {
        const MapFile& f = m.files[kind];
        paths[kind].clear();
        Known k;
        // "./data/": the player's own file, past a redirect to a cached one (port_redirect_data)
        const std::string own = "./data/" + f.name;
        if (Look(own, -1, &k) && k.size == f.size && k.hash == f.hash)
        {
            paths[kind] = own;
            continue;
        }
        const std::string dir = CacheDir(f.hash);
        const std::string cached = dir + "/file";
        if (Look(cached, kind, &k))
        {
            if (k.hash == f.hash && k.problem.empty())
            {
                paths[kind] = cached;
                Touch(cached);
                continue;
            }
            if (error && error->empty())
            {
                *error = "the cached " + f.name + (k.hash != f.hash ? " was damaged" : " failed the map check: " + k.problem);
            }
            std::error_code ec;
            fs::remove(cached, ec);
        }
        all = false;
        if (lacking)
        {
            std::error_code ec;
            const uint64_t part = fs::file_size(dir + "/part", ec);
            FileFetch::Want w;
            w.hash = f.hash;
            w.size = f.size;
            w.have = !ec && part <= f.size ? (uint32_t)part : 0;
            lacking->push_back(w);
        }
    }
    return all;
}

bool net::AppendToCache(const Sha256& hash, uint32_t offset, const uint8_t* data, size_t size)
{
    const std::string dir = CacheDir(hash);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string part = dir + "/part";
    uint64_t had = fs::file_size(part, ec);
    had = ec ? 0 : had;
    if (offset > had)
    {
        return false;
    }
    if (offset < had)
    {
        fs::resize_file(part, offset, ec); // what came after <offset> comes again
    }
    FILE* f = fopen(part.c_str(), offset ? "ab" : "wb");
    if (!f)
    {
        return false;
    }
    const bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

std::string net::FinishCachedFile(const MapManifest& m, int kind)
{
    const MapFile& f = m.files[kind];
    const std::string dir = CacheDir(f.hash);
    std::vector<uint8_t> data;
    std::string problem;
    if (!ReadAll(dir + "/part", data) || data.size() != f.size)
    {
        problem = "data/" + f.name + " came incomplete";
    }
    else if (HashBytes(data.data(), data.size()) != f.hash)
    {
        problem = "data/" + f.name + " came with another SHA-256 than the server announced";
    }
    else
    {
        problem = CheckFile(kind, data);
        problem = problem.empty() ? problem : "the server's " + f.name + " failed the map check: " + problem;
    }
    std::error_code ec;
    if (!problem.empty())
    {
        fs::remove(dir + "/part", ec);
        return problem;
    }
    fs::rename(dir + "/part", dir + "/file", ec);
    return ec ? "can't write cache/maps: " + ec.message() : "";
}

void net::PruneMapCache(const std::set<std::string>& keep)
{
    struct Entry
    {
        fs::path dir;
        fs::file_time_type time;
        uint64_t bytes;
    };
    std::vector<Entry> entries;
    uint64_t total = 0;
    std::error_code ec;
    for (fs::directory_iterator it("cache/maps", ec), end; !ec && it != end; it.increment(ec))
    {
        Entry e{it->path(), fs::file_time_type::min(), 0};
        for (const char* name : {"file", "part"})
        {
            std::error_code none;
            const uint64_t n = fs::file_size(it->path() / name, none);
            const fs::file_time_type time = fs::last_write_time(it->path() / name, none);
            e.bytes += none ? 0 : n;
            e.time = !none && time > e.time ? time : e.time;
        }
        total += e.bytes;
        if (!keep.count(it->path().filename().string()))
        {
            entries.push_back(e);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (size_t i = 0; i < entries.size() && total > kMapCacheBytes; i++)
    {
        std::error_code none;
        fs::remove_all(entries[i].dir, none);
        total -= entries[i].bytes;
        printf("net: map cache: removed %s (%llu KB), the least recently used\n", entries[i].dir.string().c_str(),
               (unsigned long long)(entries[i].bytes >> 10));
    }
}

namespace
{
std::string gMapError;
}

void net::NoteMapError(const char* what)
{
    gMapError = gMapError.empty() ? what : gMapError;
}

std::string net::TakeMapError()
{
    std::string e;
    e.swap(gMapError);
    return e;
}

void net::UseMapFiles(const MapManifest* m, const std::string paths[kMapFileKinds])
{
    port_clear_redirects();
    for (int kind = 0; m && kind < kMapFileKinds; kind++)
    {
        if (paths[kind].compare(0, 6, "cache/") == 0)
        {
            port_redirect_data(m->files[kind].name.c_str(), paths[kind].c_str());
        }
    }
}
