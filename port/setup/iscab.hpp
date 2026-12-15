// InstallShield cabinets (data1.hdr and its dataN.cab volumes), version 6 and newer, as in
// the GTA2 freeware installer: the built-in alternative to unshield, which needs only zlib.
// Format notes: compressed files are chunks of raw deflate, each with a u16 length; every file
// is checked against its expanded size and MD5.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class IsCabinet
{
public:
    struct File
    {
        std::string mDirectory; // as stored, backslash separated; empty for the root
        std::string mName;
        uint64_t mSize;
    };

    ~IsCabinet();

    // Reads data1.hdr; the volumes are the data<N>.cab files in the same folder. NULL with
    // *pError set when the header can't be read or the cabinet version is older than 6.
    static std::unique_ptr<IsCabinet> Open(const std::string& hdrPath, std::string* pError);

    // The extractable files (invalid and empty descriptors are left out).
    const std::vector<File>& Files() const
    {
        return mFiles;
    }

    // Writes file i to path (created or replaced), after checking its size and MD5.
    bool Save(size_t i, const std::string& path, std::string* pError);

private:
    struct Impl;
    IsCabinet();
    std::unique_ptr<Impl> mImpl;
    std::vector<File> mFiles;
};
