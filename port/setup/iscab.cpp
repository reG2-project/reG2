// InstallShield cabinet reader: see iscab.hpp.
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif

#include "iscab.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

namespace
{
// ----------------------------------------------------------------------------------------------
// MD5 (RFC 1321), written from the RFC description.

class Md5
{
public:
    Md5()
    {
        mState[0] = 0x67452301;
        mState[1] = 0xefcdab89;
        mState[2] = 0x98badcfe;
        mState[3] = 0x10325476;
        mLength = 0;
        mBufferUsed = 0;
    }

    void Update(const void* data, size_t size)
    {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        mLength += size;
        if (mBufferUsed > 0)
        {
            size_t take = 64 - mBufferUsed;
            if (take > size)
            {
                take = size;
            }
            memcpy(mBuffer + mBufferUsed, p, take);
            mBufferUsed += take;
            p += take;
            size -= take;
            if (mBufferUsed < 64)
            {
                return;
            }
            Transform(mBuffer);
            mBufferUsed = 0;
        }
        while (size >= 64)
        {
            Transform(p);
            p += 64;
            size -= 64;
        }
        memcpy(mBuffer, p, size);
        mBufferUsed = size;
    }

    void Final(uint8_t digest[16])
    {
        uint64_t bits = mLength * 8;
        uint8_t pad[72];
        size_t padLen = (mBufferUsed < 56) ? (56 - mBufferUsed) : (120 - mBufferUsed);
        memset(pad, 0, sizeof(pad));
        pad[0] = 0x80;
        for (int i = 0; i < 8; ++i)
        {
            pad[padLen + i] = static_cast<uint8_t>(bits >> (8 * i));
        }
        uint64_t savedLength = mLength;
        Update(pad, padLen + 8);
        mLength = savedLength;
        for (int i = 0; i < 4; ++i)
        {
            for (int b = 0; b < 4; ++b)
            {
                digest[i * 4 + b] = static_cast<uint8_t>(mState[i] >> (8 * b));
            }
        }
    }

private:
    static uint32_t Rotl(uint32_t x, int c)
    {
        return (x << c) | (x >> (32 - c));
    }

    void Transform(const uint8_t block[64])
    {
        static const uint32_t K[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
            0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
            0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
            0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
            0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
            0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
        };
        static const int S[64] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
        };

        uint32_t m[16];
        for (int i = 0; i < 16; ++i)
        {
            m[i] = static_cast<uint32_t>(block[i * 4]) | (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
                (static_cast<uint32_t>(block[i * 4 + 2]) << 16) | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
        }

        uint32_t a = mState[0];
        uint32_t b = mState[1];
        uint32_t c = mState[2];
        uint32_t d = mState[3];
        for (int i = 0; i < 64; ++i)
        {
            uint32_t f;
            int g;
            if (i < 16)
            {
                f = (b & c) | (~b & d);
                g = i;
            }
            else if (i < 32)
            {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) & 15;
            }
            else if (i < 48)
            {
                f = b ^ c ^ d;
                g = (3 * i + 5) & 15;
            }
            else
            {
                f = c ^ (b | ~d);
                g = (7 * i) & 15;
            }
            uint32_t tmp = d;
            d = c;
            c = b;
            b = b + Rotl(a + f + K[i] + m[g], S[i]);
            a = tmp;
        }
        mState[0] += a;
        mState[1] += b;
        mState[2] += c;
        mState[3] += d;
    }

    uint32_t mState[4];
    uint64_t mLength;
    uint8_t mBuffer[64];
    size_t mBufferUsed;
};

// ----------------------------------------------------------------------------------------------
// Little-endian helpers

uint16_t U16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t U32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
        (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t U64(const uint8_t* p)
{
    return static_cast<uint64_t>(U32(p)) | (static_cast<uint64_t>(U32(p + 4)) << 32);
}

// ----------------------------------------------------------------------------------------------
// Streaming reader with 64-bit offsets

class File
{
public:
    File() : mFp(nullptr), mSize(0)
    {
    }

    ~File()
    {
        if (mFp)
        {
            fclose(mFp);
        }
    }

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool Open(const std::string& path)
    {
        mFp = fopen(path.c_str(), "rb");
        if (!mFp)
        {
            return false;
        }
        if (!Seek(0, SEEK_END))
        {
            return false;
        }
        mSize = Tell();
        return Seek(0, SEEK_SET);
    }

    uint64_t Size() const
    {
        return mSize;
    }

    bool Seek(uint64_t pos, int whence = SEEK_SET)
    {
#ifdef _WIN32
        return _fseeki64(mFp, static_cast<__int64>(pos), whence) == 0;
#else
        return fseeko(mFp, static_cast<off_t>(pos), whence) == 0;
#endif
    }

    uint64_t Tell()
    {
#ifdef _WIN32
        return static_cast<uint64_t>(_ftelli64(mFp));
#else
        return static_cast<uint64_t>(ftello(mFp));
#endif
    }

    bool Read(void* dst, size_t size)
    {
        return fread(dst, 1, size, mFp) == size;
    }

    bool ReadAt(uint64_t pos, void* dst, size_t size)
    {
        if (pos > mSize || size > mSize - pos)
        {
            return false;
        }
        return Seek(pos) && Read(dst, size);
    }

    // Reads a NUL-terminated string at the current position (at most maxLen chars).
    bool ReadCString(std::string& out, size_t maxLen)
    {
        out.clear();
        for (;;)
        {
            int c = fgetc(mFp);
            if (c == EOF)
            {
                return false;
            }
            if (c == 0)
            {
                return true;
            }
            if (out.size() >= maxLen)
            {
                return false;
            }
            out.push_back(static_cast<char>(c));
        }
    }

private:
    FILE* mFp;
    uint64_t mSize;
};

// ----------------------------------------------------------------------------------------------
// Stage 2: cabinet

const uint32_t kCabSignature = 0x28635349; // "ISc("
const size_t kDescriptorSize = 0x57;

const uint16_t kFlagSplit = 0x1;
const uint16_t kFlagObfuscated = 0x2;
const uint16_t kFlagCompressed = 0x4;
const uint16_t kFlagInvalid = 0x8;

struct VolumeHeader
{
    bool valid = false;
    uint32_t firstFileIndex = 0;
    uint32_t lastFileIndex = 0;
};

struct CabFile
{
    uint16_t dirIndex = 0;
    std::string name;
    std::string path; // backslash separated, as in the cabinet
    uint16_t flags = 0;
    uint64_t expandedSize = 0;
    uint64_t compressedSize = 0;
    uint64_t dataOffset = 0;
    uint8_t md5[16] = {};
    uint16_t volume = 0;
};

bool CStringAt(const std::vector<uint8_t>& buf, uint64_t off, std::string& out)
{
    if (off >= buf.size())
    {
        return false;
    }
    const uint8_t* p = buf.data() + off;
    const void* nul = memchr(p, 0, buf.size() - static_cast<size_t>(off));
    if (!nul)
    {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(p), static_cast<const uint8_t*>(nul) - p);
    return true;
}

bool ParseHeaderFile(const std::vector<uint8_t>& hdr, std::vector<std::string>& dirs, std::vector<CabFile>& files, std::string& error)
{
    if (hdr.size() < 0x14 || U32(hdr.data()) != kCabSignature)
    {
        error = "data1.hdr: bad cabinet signature";
        return false;
    }
    uint32_t version = U32(hdr.data() + 4);
    unsigned major = 0;
    if ((version >> 24) == 1)
    {
        major = (version >> 12) & 0xF;
    }
    else if ((version >> 24) == 2 || (version >> 24) == 4)
    {
        major = version & 0xFFFF;
        if (major != 0)
        {
            major /= 100;
        }
    }
    if (major < 6)
    {
        error = "unsupported InstallShield cabinet version (need 6 or newer)";
        return false;
    }

    const uint64_t cd = U32(hdr.data() + 0x0C);
    if (cd + 0x30 > hdr.size())
    {
        error = "data1.hdr: cab descriptor out of range";
        return false;
    }
    const uint64_t ft = cd + U32(hdr.data() + cd + 0x0C);
    const uint32_t dirCount = U32(hdr.data() + cd + 0x1C);
    const uint32_t fileCount = U32(hdr.data() + cd + 0x28);
    const uint64_t descBase = ft + U32(hdr.data() + cd + 0x2C);

    if (ft + static_cast<uint64_t>(dirCount) * 4 > hdr.size() || descBase + static_cast<uint64_t>(fileCount) * kDescriptorSize > hdr.size())
    {
        error = "data1.hdr: file table out of range";
        return false;
    }

    dirs.assign(dirCount, std::string());
    for (uint32_t k = 0; k < dirCount; ++k)
    {
        if (!CStringAt(hdr, ft + U32(hdr.data() + ft + 4 * k), dirs[k]))
        {
            error = "data1.hdr: bad directory name offset";
            return false;
        }
    }

    files.clear();
    files.resize(fileCount);
    for (uint32_t i = 0; i < fileCount; ++i)
    {
        const uint8_t* d = hdr.data() + descBase + static_cast<uint64_t>(i) * kDescriptorSize;
        CabFile& f = files[i];
        f.flags = U16(d + 0x00);
        f.expandedSize = U64(d + 0x02);
        f.compressedSize = U64(d + 0x0A);
        f.dataOffset = U64(d + 0x12);
        memcpy(f.md5, d + 0x1A, 16);
        f.volume = U16(d + 0x55);
        if ((f.flags & kFlagInvalid) || f.dataOffset == 0)
        {
            continue; // skipped entries keep an empty path
        }
        std::string name;
        uint16_t dirIndex = U16(d + 0x3E);
        if (!CStringAt(hdr, ft + U32(d + 0x3A), name) || dirIndex >= dirCount)
        {
            error = "data1.hdr: bad file name or directory index";
            return false;
        }
        f.dirIndex = dirIndex;
        f.name = name;
        f.path = dirs[dirIndex].empty() ? name : dirs[dirIndex] + "\\" + name;
        if (f.path.empty())
        {
            error = "data1.hdr: file with empty name";
            return false;
        }
    }
    return true;
}

// Reads the file's data from its volume file, decompresses it, writes it to `out` and checks
// size + MD5.
bool ExtractData(File& vol,
                 const CabFile& f,
                 FILE* out,
                 std::vector<uint8_t>& inBuf,
                 std::vector<uint8_t>& outBuf,
                 z_stream& zs,
                 std::string& error)
{
    if (f.dataOffset > vol.Size() || f.compressedSize > vol.Size() - f.dataOffset)
    {
        error = "data outside its volume";
        return false;
    }
    if (!vol.Seek(f.dataOffset))
    {
        error = "seek failed";
        return false;
    }

    Md5 md5;
    uint64_t written = 0;
    uint64_t remaining = f.compressedSize;

    if (!(f.flags & kFlagCompressed))
    {
        while (remaining > 0)
        {
            size_t n = remaining < inBuf.size() ? static_cast<size_t>(remaining) : inBuf.size();
            if (!vol.Read(inBuf.data(), n))
            {
                error = "read failed";
                return false;
            }
            md5.Update(inBuf.data(), n);
            if (fwrite(inBuf.data(), 1, n, out) != n)
            {
                error = "write failed";
                return false;
            }
            written += n;
            remaining -= n;
        }
    }
    else
    {
        while (remaining > 0)
        {
            uint8_t lenBuf[2];
            if (remaining < 2 || !vol.Read(lenBuf, 2))
            {
                error = "truncated chunk header";
                return false;
            }
            remaining -= 2;
            uint16_t chunkLen = U16(lenBuf);
            if (chunkLen > remaining)
            {
                error = "chunk runs past compressed size";
                return false;
            }
            if (!vol.Read(inBuf.data(), chunkLen))
            {
                error = "read failed";
                return false;
            }
            remaining -= chunkLen;

            // Each chunk is an independent raw deflate stream: start from a fresh state.
            if (inflateReset(&zs) != Z_OK)
            {
                error = "inflateReset failed";
                return false;
            }
            zs.next_in = inBuf.data();
            zs.avail_in = chunkLen;
            for (;;)
            {
                zs.next_out = outBuf.data();
                zs.avail_out = static_cast<uInt>(outBuf.size());
                int r = inflate(&zs, Z_NO_FLUSH);
                size_t produced = outBuf.size() - zs.avail_out;
                if (r != Z_OK && r != Z_STREAM_END && !(r == Z_BUF_ERROR && produced == 0))
                {
                    error = std::string("inflate error: ") + (zs.msg ? zs.msg : "unknown");
                    return false;
                }
                if (produced > 0)
                {
                    md5.Update(outBuf.data(), produced);
                    if (fwrite(outBuf.data(), 1, produced, out) != produced)
                    {
                        error = "write failed";
                        return false;
                    }
                    written += produced;
                    if (written > f.expandedSize)
                    {
                        error = "data larger than its expanded size";
                        return false;
                    }
                }
                if (r == Z_STREAM_END || (zs.avail_in == 0 && zs.avail_out != 0) || produced == 0)
                {
                    break;
                }
            }
        }
    }

    if (written != f.expandedSize)
    {
        error = "size mismatch (got " + std::to_string(written) + ", expected " + std::to_string(f.expandedSize) + ")";
        return false;
    }
    uint8_t digest[16];
    md5.Final(digest);
    if (memcmp(digest, f.md5, 16) != 0)
    {
        error = "MD5 mismatch";
        return false;
    }
    return true;
}

} // namespace

struct IsCabinet::Impl
{
    std::string dir; // folder of data1.hdr, with a trailing separator
    std::vector<CabFile> files; // all descriptors
    std::vector<uint32_t> indices; // Files() -> descriptor index
};

IsCabinet::IsCabinet() : mImpl(new Impl)
{
}

IsCabinet::~IsCabinet()
{
}

std::unique_ptr<IsCabinet> IsCabinet::Open(const std::string& hdrPath, std::string* pError)
{
    std::string error;
    ::File f;
    std::vector<uint8_t> hdr;
    if (!f.Open(hdrPath) || f.Size() > 64u * 1024 * 1024)
    {
        *pError = "Cannot read " + hdrPath;
        return NULL;
    }
    hdr.resize(static_cast<size_t>(f.Size()));
    std::vector<std::string> dirs;
    std::unique_ptr<IsCabinet> cab(new IsCabinet);
    if (!f.ReadAt(0, hdr.data(), hdr.size()) || !ParseHeaderFile(hdr, dirs, cab->mImpl->files, error))
    {
        *pError = error.empty() ? "Cannot read " + hdrPath : error;
        return NULL;
    }
    const size_t slash = hdrPath.find_last_of("/\\");
    cab->mImpl->dir = slash == std::string::npos ? std::string() : hdrPath.substr(0, slash + 1);
    for (uint32_t i = 0; i < cab->mImpl->files.size(); ++i)
    {
        const CabFile& c = cab->mImpl->files[i];
        if (!c.path.empty())
        {
            cab->mFiles.push_back({dirs[c.dirIndex], c.name, c.expandedSize});
            cab->mImpl->indices.push_back(i);
        }
    }
    return cab;
}

bool IsCabinet::Save(size_t i, const std::string& path, std::string* pError)
{
    if (i >= mImpl->indices.size())
    {
        *pError = "No such file in the cabinet";
        return false;
    }
    const CabFile& c = mImpl->files[mImpl->indices[i]];
    if (c.flags & kFlagObfuscated)
    {
        *pError = c.path + ": obfuscated cabinet data is not supported";
        return false;
    }
    if (c.flags & kFlagSplit)
    {
        *pError = c.path + ": files split across volumes are not supported";
        return false;
    }
    ::File vol;
    const std::string volPath = mImpl->dir + "data" + std::to_string(c.volume) + ".cab";
    if (!vol.Open(volPath))
    {
        *pError = "Cannot read " + volPath;
        return false;
    }
    FILE* out = fopen(path.c_str(), "wb");
    if (!out)
    {
        *pError = "Cannot write " + path;
        return false;
    }
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, -15) != Z_OK)
    {
        fclose(out);
        *pError = "zlib could not start";
        return false;
    }
    std::vector<uint8_t> inBuf(1 << 16), outBuf(1 << 17);
    std::string error;
    bool ok = ExtractData(vol, c, out, inBuf, outBuf, zs, error);
    inflateEnd(&zs);
    ok = fclose(out) == 0 && ok;
    if (!ok)
    {
        remove(path.c_str());
        *pError = c.path + ": " + (error.empty() ? "write failed" : error);
    }
    return ok;
}
