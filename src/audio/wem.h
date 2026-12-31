#pragma once
// Decodes the game's own sounds to 16-bit mono PCM: Wwise Vorbis, from DATA\SOUND\<id>.WEM or from inside a sound bank.
//
// Wwise strips from a Vorbis stream what its own player already knows: the headers, the codebooks (replaced by numbers
// into a fixed library) and the window flags of each packet. ToOgg puts them back the way Adam Gashlin's ww2ogg does,
// and stb_vorbis decodes the result.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "packed_codebooks.h"

#pragma warning(push, 0)
#pragma warning(disable : 4244 4245 4456 4457 4701 6001 6011 6385 6386)
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_INTEGER_CONVERSION
#include "stb_vorbis.c"
#undef L
#undef C
#undef R
#pragma warning(pop)

namespace wem
{
using Bytes = std::vector<uint8_t>;

// Vorbis packs its fields from the lowest bit up.
struct BitReader
{
    const uint8_t* data;
    size_t bits;
    size_t at = 0;
    bool ok = true;

    BitReader(const uint8_t* p, size_t bytes) : data(p), bits(bytes * 8) {}

    uint32_t Get(int n)
    {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, at++)
        {
            if (at >= bits)
            {
                ok = false;
                return 0;
            }
            v |= static_cast<uint32_t>((data[at >> 3] >> (at & 7)) & 1) << i;
        }
        return v;
    }
};

struct BitWriter
{
    Bytes out;
    int used = 0; // bits taken of the last byte

    void Put(uint32_t v, int n)
    {
        for (int i = 0; i < n; i++)
        {
            if (used == 0) out.push_back(0);
            out.back() |= static_cast<uint8_t>(((v >> i) & 1) << used);
            used = (used + 1) & 7;
        }
    }
    void PutBytes(const void* p, size_t n)
    {
        for (size_t i = 0; i < n; i++) Put(static_cast<const uint8_t*>(p)[i], 8);
    }
};

// Reads n bits and writes them on unchanged.
inline uint32_t Pass(BitReader& in, BitWriter& out, int n)
{
    const uint32_t v = in.Get(n);
    out.Put(v, n);
    return v;
}

inline int BitLength(uint32_t v)
{
    int n = 0;
    for (; v; v >>= 1) n++;
    return n;
}

// How many values a lookup table of type 1 has: the largest n with n^dimensions <= entries.
inline uint32_t LookupValues(uint32_t entries, uint32_t dimensions)
{
    for (uint32_t n = 1;; n++)
    {
        uint64_t power = 1;
        for (uint32_t i = 0; i < dimensions && power <= entries; i++) power *= n + 1;
        if (power > entries) return n;
    }
}

// One codebook of the library, by number, in the form Vorbis stores it.
inline bool PutCodebook(uint32_t id, BitWriter& out)
{
    const size_t size = sizeof(kPackedCodebooks);
    uint32_t table, begin, end;
    memcpy(&table, kPackedCodebooks + size - 4, 4);
    if (id + 1 >= (size - table) / 4) return false;
    memcpy(&begin, kPackedCodebooks + table + id * 4, 4);
    memcpy(&end, kPackedCodebooks + table + id * 4 + 4, 4);
    BitReader in(kPackedCodebooks + begin, end - begin);

    const uint32_t dimensions = in.Get(4), entries = in.Get(14);
    out.Put(0x564342, 24);
    out.Put(dimensions, 16);
    out.Put(entries, 24);
    if (Pass(in, out, 1)) // the code lengths, in ascending order
    {
        Pass(in, out, 5);
        for (uint32_t k = 0; k < entries && in.ok;) k += Pass(in, out, BitLength(entries - k));
    }
    else
    {
        const int lengthBits = static_cast<int>(in.Get(3));
        const bool sparse = Pass(in, out, 1) != 0;
        if (lengthBits < 1 || lengthBits > 5) return false;
        for (uint32_t k = 0; k < entries && in.ok; k++)
            if (!sparse || Pass(in, out, 1)) out.Put(in.Get(lengthBits), 5);
    }
    const uint32_t lookup = in.Get(1);
    out.Put(lookup, 4);
    if (lookup)
    {
        Pass(in, out, 32);
        Pass(in, out, 32);
        const int valueBits = static_cast<int>(Pass(in, out, 4)) + 1;
        Pass(in, out, 1);
        const uint32_t values = LookupValues(entries, dimensions);
        for (uint32_t k = 0; k < values; k++) Pass(in, out, valueBits);
    }
    return in.ok;
}

struct Format
{
    uint32_t channels, rate, samples, setupAt, audioAt;
    int blockBits[2];
    const uint8_t* data; // the "data" chunk
    uint32_t dataLength;
};

inline bool ReadFormat(const uint8_t* p, size_t size, Format& f)
{
    if (size < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) return false;
    const uint8_t* fmt = nullptr;
    f.data = nullptr;
    for (size_t at = 12; at + 8 <= size;)
    {
        uint32_t length;
        memcpy(&length, p + at + 4, 4);
        if (length > size - at - 8) return false;
        if (!memcmp(p + at, "fmt ", 4) && length == 0x42) fmt = p + at + 8;
        if (!memcmp(p + at, "data", 4))
        {
            f.data = p + at + 8;
            f.dataLength = length;
        }
        at += 8 + length;
    }
    uint16_t codec, channels;
    if (!fmt || !f.data) return false;
    memcpy(&codec, fmt, 2);
    memcpy(&channels, fmt + 2, 2);
    memcpy(&f.rate, fmt + 4, 4);
    memcpy(&f.samples, fmt + 0x18, 4);
    memcpy(&f.setupAt, fmt + 0x28, 4);
    memcpy(&f.audioAt, fmt + 0x2C, 4);
    f.channels = channels;
    f.blockBits[0] = fmt[0x40];
    f.blockBits[1] = fmt[0x41];
    return codec == 0xFFFF && channels >= 1 && channels <= 8 && f.rate >= 8000 && f.rate <= 192000 &&
           f.blockBits[0] >= 6 && f.blockBits[1] <= 13 && f.setupAt < f.dataLength && f.audioAt <= f.dataLength;
}

// The setup header: codebooks by number, and the fields Wwise leaves out (always the same values) put back.
inline bool PutSetup(const Format& f, BitReader& in, BitWriter& out, std::vector<uint8_t>& longBlock)
{
    out.PutBytes("\x05vorbis", 7);
    const uint32_t books = Pass(in, out, 8) + 1;
    for (uint32_t i = 0; i < books; i++)
        if (!PutCodebook(in.Get(10), out)) return false;
    out.Put(0, 6 + 16); // one time domain transform, unused

    const uint32_t floors = Pass(in, out, 6) + 1;
    for (uint32_t i = 0; i < floors; i++)
    {
        out.Put(1, 16);
        const uint32_t partitions = Pass(in, out, 5);
        uint32_t classOf[32], size[16] = {}, classes = 0;
        for (uint32_t j = 0; j < partitions; j++)
        {
            classOf[j] = Pass(in, out, 4);
            if (classOf[j] >= classes) classes = classOf[j] + 1;
        }
        for (uint32_t j = 0; j < classes; j++)
        {
            size[j] = Pass(in, out, 3) + 1;
            const uint32_t subclasses = Pass(in, out, 2);
            if (subclasses) Pass(in, out, 8);
            for (uint32_t k = 0; k < (1u << subclasses); k++) Pass(in, out, 8);
        }
        Pass(in, out, 2);
        const int rangeBits = static_cast<int>(Pass(in, out, 4));
        for (uint32_t j = 0; j < partitions; j++)
            for (uint32_t k = 0; k < size[classOf[j]]; k++) Pass(in, out, rangeBits);
    }

    const uint32_t residues = Pass(in, out, 6) + 1;
    for (uint32_t i = 0; i < residues; i++)
    {
        out.Put(in.Get(2), 16);
        Pass(in, out, 24);
        Pass(in, out, 24);
        Pass(in, out, 24);
        const uint32_t classes = Pass(in, out, 6) + 1;
        Pass(in, out, 8);
        uint32_t cascade[64];
        for (uint32_t j = 0; j < classes; j++)
        {
            cascade[j] = Pass(in, out, 3);
            if (Pass(in, out, 1)) cascade[j] |= Pass(in, out, 5) << 3;
        }
        for (uint32_t j = 0; j < classes; j++)
            for (int k = 0; k < 8; k++)
                if (cascade[j] & (1u << k)) Pass(in, out, 8);
    }

    const uint32_t mappings = Pass(in, out, 6) + 1;
    for (uint32_t i = 0; i < mappings; i++)
    {
        out.Put(0, 16);
        const uint32_t submaps = Pass(in, out, 1) ? Pass(in, out, 4) + 1 : 1;
        if (Pass(in, out, 1)) // channel coupling
        {
            const uint32_t steps = Pass(in, out, 8) + 1;
            const int bits = BitLength(f.channels - 1);
            for (uint32_t j = 0; j < steps && in.ok; j++)
            {
                Pass(in, out, bits);
                Pass(in, out, bits);
            }
        }
        if (Pass(in, out, 2) != 0) return false;
        for (uint32_t j = 0; submaps > 1 && j < f.channels; j++) Pass(in, out, 4);
        for (uint32_t j = 0; j < submaps; j++) Pass(in, out, 24);
    }

    const uint32_t modes = Pass(in, out, 6) + 1;
    for (uint32_t i = 0; i < modes; i++)
    {
        longBlock.push_back(static_cast<uint8_t>(Pass(in, out, 1)));
        out.Put(0, 16);
        out.Put(0, 16);
        Pass(in, out, 8);
    }
    out.Put(1, 1);
    return in.ok;
}

// One packet as an Ogg page of its own; position = how many samples are complete with it. The page checksum stays 0:
// stb_vorbis reads a file from start to end without checking it.
inline bool PutPage(Bytes& ogg, const Bytes& packet, uint64_t position)
{
    const size_t segments = packet.size() / 255 + 1;
    if (segments > 255) return false;
    uint8_t head[27] = {'O', 'g', 'g', 'S', 0, static_cast<uint8_t>(ogg.empty() ? 2 : 0)};
    memcpy(head + 6, &position, 8);
    head[14] = 1;
    head[26] = static_cast<uint8_t>(segments);
    ogg.insert(ogg.end(), head, head + sizeof(head));
    for (size_t i = 0; i + 1 < segments; i++) ogg.push_back(255);
    ogg.push_back(static_cast<uint8_t>(packet.size() % 255));
    ogg.insert(ogg.end(), packet.begin(), packet.end());
    return true;
}

inline bool ToOgg(const Format& f, Bytes& ogg)
{
    BitWriter id, comment, setup;
    id.PutBytes("\x01vorbis", 7);
    id.Put(0, 32);
    id.Put(f.channels, 8);
    id.Put(f.rate, 32);
    for (int i = 0; i < 3; i++) id.Put(0, 32);
    id.Put(f.blockBits[0], 4);
    id.Put(f.blockBits[1], 4);
    id.Put(1, 1);
    comment.PutBytes("\x03vorbis", 7);
    comment.Put(0, 32);
    comment.Put(0, 32);
    comment.Put(1, 1);

    // every packet: its length in two bytes, then its data
    const auto packetAt = [&f](uint32_t at, const uint8_t*& p, uint32_t& length) {
        if (at + 2 > f.dataLength) return false;
        length = f.data[at] | f.data[at + 1] << 8;
        p = f.data + at + 2;
        return at + 2 + length <= f.dataLength;
    };
    const uint8_t* p;
    uint32_t length;
    std::vector<uint8_t> longBlock;
    if (!packetAt(f.setupAt, p, length)) return false;
    BitReader in(p, length);
    if (!PutSetup(f, in, setup, longBlock)) return false;
    if (!PutPage(ogg, id.out, 0) || !PutPage(ogg, comment.out, 0) || !PutPage(ogg, setup.out, 0)) return false;

    const int modeBits = BitLength(static_cast<uint32_t>(longBlock.size()) - 1);
    bool previousLong = false;
    uint64_t position = 0;
    uint32_t previousSize = 0;
    for (uint32_t at = f.audioAt; packetAt(at, p, length); at += 2 + length)
    {
        if (!length) continue;
        BitReader first(p, 1);
        BitWriter out;
        out.Put(0, 1);
        const uint32_t mode = Pass(first, out, modeBits);
        if (mode >= longBlock.size()) return false;
        if (longBlock[mode]) // a long block says whether its neighbours are long too
        {
            const uint8_t* q;
            uint32_t n;
            bool nextLong = false;
            if (packetAt(at + 2 + length, q, n) && n)
            {
                BitReader next(q, 1);
                const uint32_t m = next.Get(modeBits);
                nextLong = m < longBlock.size() && longBlock[m];
            }
            out.Put(previousLong, 1);
            out.Put(nextLong, 1);
        }
        previousLong = longBlock[mode] != 0;
        Pass(first, out, 8 - modeBits);
        out.PutBytes(p + 1, length - 1);
        const uint32_t blockSize = 1u << f.blockBits[previousLong];
        if (previousSize) position += (previousSize + blockSize) / 4; // two neighbouring blocks share half of each
        previousSize = blockSize;
        if (!PutPage(ogg, out.out, position)) return false;
    }
    return true;
}

struct Sound
{
    std::vector<int16_t> pcm; // mono
    int rate = 0;
};

// How much of each channel goes into the mono mix: the plain average for one or two channels; for 5.1 (left, centre,
// right, rear left, rear right, low) the usual stereo mix, folded.
inline float MonoShare(uint32_t channels, uint32_t channel)
{
    static const float k51[6] = {0.17157f, 0.24264f, 0.17157f, 0.12132f, 0.12132f, 0.17157f};
    return channels == 6 ? k51[channel] : 1.0f / static_cast<float>(channels);
}

inline bool Decode(const uint8_t* wem, size_t size, Sound& out)
{
    Format f;
    Bytes ogg;
    if (!ReadFormat(wem, size, f) || f.samples > 48000u * 120 || !ToOgg(f, ogg)) return false;
    int error = 0;
    stb_vorbis* v = stb_vorbis_open_memory(ogg.data(), static_cast<int>(ogg.size()), &error, nullptr);
    if (!v) return false;
    out.pcm.clear();
    out.pcm.reserve(f.samples);
    out.rate = static_cast<int>(f.rate);
    const int channels = static_cast<int>(f.channels);
    std::vector<float> block(4096 * f.channels);
    while (out.pcm.size() < f.samples)
    {
        const int got =
            stb_vorbis_get_samples_float_interleaved(v, channels, block.data(), static_cast<int>(block.size()));
        if (got <= 0) break;
        for (int i = 0; i < got && out.pcm.size() < f.samples; i++)
        {
            float s = 0.0f;
            for (int c = 0; c < channels; c++) s += block[i * channels + c] * MonoShare(f.channels, c);
            const float x = s * 32767.0f;
            out.pcm.push_back(static_cast<int16_t>(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : lrintf(x)));
        }
    }
    stb_vorbis_close(v);
    return !out.pcm.empty();
}

// ---- where the game keeps a sound: a file of its own, inside a sound bank, or inside the dialogue package ----
struct Place
{
    std::string file; // in DATA\SOUND
    uint32_t at, length;
};
using Places = std::unordered_map<uint32_t, Place>;

inline FILE* OpenSound(const std::string& name)
{
    FILE* f = nullptr;
    return fopen_s(&f, ("DATA\\SOUND\\" + name).c_str(), "rb") == 0 ? f : nullptr;
}

// The sounds a bank carries: its DIDX chunk lists them (id, offset, length), its DATA chunk holds them.
inline void IndexBank(const std::string& name, Places& places)
{
    FILE* f = OpenSound(name);
    if (!f) return;
    std::vector<uint32_t> index;
    uint32_t head[2], dataAt = 0;
    for (uint64_t at = 0;
        at < 0x7FFFFFFF && fseek(f, static_cast<long>(at), SEEK_SET) == 0 && fread(head, 4, 2, f) == 2;
        at += 8ull + head[1])
    {
        if (!memcmp(head, "DIDX", 4) && head[1] < (1u << 20))
        {
            index.resize(head[1] / 4);
            if (fread(index.data(), 4, index.size(), f) != index.size()) index.clear();
        }
        if (!memcmp(head, "DATA", 4)) dataAt = static_cast<uint32_t>(at) + 8;
    }
    fclose(f);
    for (size_t i = 0; dataAt && i + 2 < index.size(); i += 3)
        places.insert({index[i], Place{name, dataAt + index[i + 1], index[i + 2]}});
}

// The sounds of a file package: after its header, language map and bank table, a table of {id, block size, length,
// block, language}.
inline void IndexPackage(const std::string& name, Places& places)
{
    FILE* f = OpenSound(name);
    if (!f) return;
    uint32_t head[6], count = 0; // "AKPK", header size, version, sizes of: language map, bank table, sound table
    std::vector<uint32_t> table;
    if (fread(head, 4, 6, f) == 6 && !memcmp(head, "AKPK", 4) && fseek(f, 28 + head[3] + head[4], SEEK_SET) == 0 &&
        fread(&count, 4, 1, f) == 1 && count < 200000)
    {
        table.resize(count * 5);
        if (fread(table.data(), 4, table.size(), f) != table.size()) table.clear();
    }
    fclose(f);
    for (size_t i = 0; i + 4 < table.size(); i += 5)
        places.insert({table[i], Place{name, table[i + 3] * table[i + 1], table[i + 2]}});
}

inline const Places& AllPlaces()
{
    static const Places places = [] {
        Places found;
        std::vector<std::string> languages{"ENGLISH(US)"};
        WIN32_FIND_DATAA entry;
        const HANDLE search = FindFirstFileA("DATA\\SOUND\\*", &entry);
        if (search != INVALID_HANDLE_VALUE)
        {
            do
            {
                if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && entry.cFileName[0] != '.')
                    languages.push_back(entry.cFileName);
            } while (FindNextFileA(search, &entry));
            FindClose(search);
        }
        IndexBank("MOTIONTRACKER.BNK", found);
        for (const std::string& language : languages) IndexBank(language + "\\PLAYER_VOCALISATIONS.BNK", found);
        for (const std::string& language : languages) IndexPackage(language + "_DIALOGUE.PCK", found);
        return found;
    }();
    return places;
}

// The bytes of a sound, by its Wwise id.
inline bool Read(uint32_t id, Bytes& out)
{
    FILE* f = OpenSound(std::to_string(id) + ".WEM");
    long at = 0, length = 0;
    if (f)
    {
        fseek(f, 0, SEEK_END);
        length = ftell(f);
    }
    else
    {
        const auto place = AllPlaces().find(id);
        if (place == AllPlaces().end() || !(f = OpenSound(place->second.file))) return false;
        at = static_cast<long>(place->second.at);
        length = static_cast<long>(place->second.length);
    }
    bool ok = length > 0 && length < 16 * 1024 * 1024 && fseek(f, at, SEEK_SET) == 0;
    if (ok)
    {
        out.resize(static_cast<size_t>(length));
        ok = fread(out.data(), 1, out.size(), f) == out.size();
    }
    fclose(f);
    return ok;
}

// Is the sound there at all? (Looked at once, when the mod starts.)
inline bool Has(uint32_t id)
{
    const std::string path = "DATA\\SOUND\\" + std::to_string(id) + ".WEM";
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES || AllPlaces().count(id) != 0;
}

inline bool Load(uint32_t id, Sound& out)
{
    try
    {
        Bytes bytes;
        return Read(id, bytes) && Decode(bytes.data(), bytes.size(), out);
    }
    catch (const std::exception&) // out of memory
    {
        return false;
    }
}
} // namespace wem
