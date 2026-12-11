// port/net (port/docs/netcode.md, "Map downloads"): where a client finds a server's map files, data/ or the cache of
// downloaded ones (cache/maps/<sha256>/file in the game folder), and the cache's writing, checks and cleanup
#pragma once
#include "../core/map_files.hpp"
#include <set>
#include <string>
#include <vector>

namespace net
{
const uint64_t kMapCacheBytes = 256ull << 20;

// <m>'s files here: <paths> (data/<name> or the cache's) for each found, <lacking> for the others (with the bytes a
// download already has); true if all were found. A cached file whose hash or map check fails is deleted (<error> says
// why, the first time)
bool FindMapFiles(const MapManifest& m, std::string paths[kMapFileKinds], std::vector<FileFetch::Want>* lacking, std::string* error);
// The cache's partial file of <hash>: <data> added at <offset> (its size so far); false: it can't be written
bool AppendToCache(const Sha256& hash, uint32_t offset, const uint8_t* data, size_t size);
// The part of <m>'s file <kind>, complete: checked (hash, map check), then the cache's file; "" done, else why not (the
// part is deleted)
std::string FinishCachedFile(const MapManifest& m, int kind);
// The least recently used cached files deleted until the cache holds kMapCacheBytes at most, but those of <keep>
void PruneMapCache(const std::set<std::string>& keep);
// The game's opening of data\<name> goes to the cached file for each of <m>'s files found in the cache, until the next
// call; with no manifest (NULL), to data/ again
void UseMapFiles(const MapManifest* m, const std::string paths[kMapFileKinds]);
// A network game's map data errors (port_MapDataError, gPortMapErrorHook): noted as the game runs, the first since the
// last TakeMapError ("": none) for the session to end that map
void NoteMapError(const char* what);
std::string TakeMapError();
} // namespace net
