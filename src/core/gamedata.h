#pragma once
// Builds the files the co-op mode needs from the player's own copy of the game.
//
// The mod ships none of the game's files. It ships recipes (coop\recipes\): for each file a list of steps (copy this
// range of your original, copy this range of the partner's body, write these bytes) with the SHA-1 of the original and
// of the result. The results go to coop\gen\, from where files.h hands them to the game. The game's own files are never
// changed.
//
//   animation.recipe    the animation file, with the partner's movements added
//   ellen\, taylor\     the partner's body: Ellen Ripley from the Crew Expendable DLC, or Taylor from the base game for
//                       players without it. body.src lists where in the game's files the model, its textures and its
//                       shaders are. GLOBAL.recipe adds the textures to the ones every level shares, <LEVEL>.recipe
//                       the rest to one level, with its co-op script.
//
// The animation file and the textures are built at the first start, a level when the game first loads it. A stamp
// beside each result (its SHA-1, size and time) tells later starts that it is current. All or nothing: a level with one
// file that can't be built is left as it is, and loads without the partner's body.
//
// docs/recipes.md has the files' formats.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace gamedata
{
// ---- SHA-1 (FIPS 180-1) ----
struct Sha1
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    uint64_t length = 0;
    uint8_t buffer[64];
    uint32_t used = 0;

    static uint32_t Rotate(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }

    void Block(const uint8_t* p)
    {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = static_cast<uint32_t>(p[4 * i]) << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = Rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++)
        {
            uint32_t f, k;
            if (i < 20)
            {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            }
            else if (i < 40)
            {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            }
            else if (i < 60)
            {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            }
            else
            {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            const uint32_t t = Rotate(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = Rotate(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    void Add(const void* data, size_t n)
    {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        length += n;
        while (n)
        {
            if (!used && n >= 64)
            {
                Block(p);
                p += 64;
                n -= 64;
                continue;
            }
            buffer[used++] = *p++;
            n--;
            if (used == 64)
            {
                Block(buffer);
                used = 0;
            }
        }
    }
    void Finish(uint8_t out[20])
    {
        const uint64_t bits = length * 8;
        const uint8_t one = 0x80, zero = 0;
        Add(&one, 1);
        while (used != 56) Add(&zero, 1);
        uint8_t end[8];
        for (int i = 0; i < 8; i++) end[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        Add(end, 8);
        for (int i = 0; i < 20; i++) out[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
    }
    static void Of(const void* data, size_t n, uint8_t out[20])
    {
        Sha1 s;
        s.Add(data, n);
        s.Finish(out);
    }
};

// ---- files ----
constexpr DWORD kWindow = 4u << 20; // how much is read or written at a time

struct Memory // zeroed pages; null if there are none to be had
{
    uint8_t* p = nullptr;
    size_t size = 0;

    explicit Memory(size_t n) : size(n)
    {
        if (n) p = static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    }
    ~Memory()
    {
        if (p) VirtualFree(p, 0, MEM_RELEASE);
    }
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
};

struct File
{
    HANDLE h = INVALID_HANDLE_VALUE;

    File() = default;
    explicit File(const std::wstring& path, bool write = false)
    {
        h = write ? CreateFileW(
                        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)
                  : CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                        FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    }
    ~File() { Close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
    void Close()
    {
        if (*this) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    bool ReadAt(uint64_t offset, void* out, DWORD n) const
    {
        LARGE_INTEGER at;
        at.QuadPart = static_cast<LONGLONG>(offset);
        DWORD got = 0;
        return SetFilePointerEx(h, at, nullptr, FILE_BEGIN) && ReadFile(h, out, n, &got, nullptr) && got == n;
    }
};

struct FileState
{
    bool there = false;
    uint64_t size = 0, time = 0;

    explicit FileState(const std::wstring& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) ||
            (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            return;
        there = true;
        size = static_cast<uint64_t>(a.nFileSizeHigh) << 32 | a.nFileSizeLow;
        time = static_cast<uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime;
    }
};

inline bool ReadAll(const std::wstring& path, std::vector<uint8_t>& out)
{
    const FileState state(path);
    const File f(path);
    if (!f || !state.there || !state.size || state.size > (64u << 20)) return false;
    out.resize(static_cast<size_t>(state.size));
    return f.ReadAt(0, out.data(), static_cast<DWORD>(out.size()));
}

inline void MakeFolders(const std::wstring& file) // every folder of a full path that ends in a file name
{
    for (size_t i = file.find(L'\\', 3); i != std::wstring::npos; i = file.find(L'\\', i + 1))
        CreateDirectoryW(file.substr(0, i).c_str(), nullptr);
}

// One copy of the game at a time builds in a folder; a second one waits, then finds the files there.
struct FolderLock
{
    HANDLE mutex;
    bool mine = false, late = false; // late: the other copy still held it after three minutes

    explicit FolderLock(const std::wstring& folder)
    {
        uint32_t h = 2166136261u;
        for (const wchar_t c : folder) h = (h ^ static_cast<uint32_t>(towlower(c == L'/' ? L'\\' : c))) * 16777619u;
        wchar_t name[48];
        swprintf_s(name, L"Local\\coop_build_%08X", h);
        mutex = CreateMutexW(nullptr, FALSE, name);
        if (!mutex) return;
        const DWORD r = WaitForSingleObject(mutex, 180000);
        mine = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
        late = r == WAIT_TIMEOUT;
    }
    ~FolderLock()
    {
        if (mine) ReleaseMutex(mutex);
        if (mutex) CloseHandle(mutex);
    }
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
};

// ---- recipes ----
struct Cursor // reads a file's fields in order; `ok` goes false past the end
{
    const uint8_t* p;
    size_t left;
    bool ok = true;

    const uint8_t* Take(uint64_t n)
    {
        if (n > left) ok = false;
        if (!ok) return nullptr;
        const uint8_t* at = p;
        p += n;
        left -= static_cast<size_t>(n);
        return at;
    }
    template <class T> T Get()
    {
        T v{};
        if (const uint8_t* at = Take(sizeof(T))) memcpy(&v, at, sizeof(T));
        return v;
    }
    void Hash(uint8_t out[20])
    {
        if (const uint8_t* at = Take(20)) memcpy(out, at, 20);
    }
    std::wstring Path() // a plain path below the game's folder
    {
        const uint16_t n = Get<uint16_t>();
        const uint8_t* at = Take(n);
        std::wstring s;
        if (at) s.assign(at, at + n);
        if (s.empty() || s.size() > 200 || s[0] == L'\\' || s.find(L"..") != std::wstring::npos) ok = false;
        for (const wchar_t c : s)
            if (c < 32 || c > 126 || c == L'/' || c == L':') ok = false;
        return s;
    }
};

inline bool Intact(
    const std::vector<uint8_t>& file, const char* magic) // the right kind of file, with the right SHA-1 at its end
{
    uint8_t sha[20];
    if (file.size() < 64 || memcmp(file.data(), magic, 8)) return false;
    Sha1::Of(file.data(), file.size() - 20, sha);
    return !memcmp(sha, file.data() + file.size() - 20, 20);
}

struct Step
{
    uint8_t kind, zero[3]; // 1 the original, 2 the body, 3 the recipe's own bytes
    uint32_t length;
    uint64_t offset;
};
static_assert(sizeof(Step) == 16, "as in the file");

struct Output
{
    std::wstring path; // below the game's folder
    uint64_t originalSize, size, ownBytes;
    uint8_t originalSha[20], sha[20];
    uint32_t steps;
    const uint8_t *step, *own;
};

struct Recipe
{
    std::vector<uint8_t> file;
    std::vector<Output> outputs;
    uint64_t bodySize = 0;
    uint8_t bodySha[20];

    bool Load(const std::wstring& path)
    {
        if (!ReadAll(path, file) || !Intact(file, "AICOOP02")) return false;
        Cursor c{file.data() + 8, file.size() - 28};
        const uint32_t count = c.Get<uint32_t>();
        bodySize = c.Get<uint64_t>();
        c.Hash(bodySha);
        for (uint32_t i = 0; i < count && c.ok; i++)
        {
            Output o;
            o.path = c.Path();
            o.originalSize = c.Get<uint64_t>();
            c.Hash(o.originalSha);
            o.size = c.Get<uint64_t>();
            c.Hash(o.sha);
            o.steps = c.Get<uint32_t>();
            o.ownBytes = c.Get<uint32_t>();
            o.step = c.Take(static_cast<uint64_t>(o.steps) * sizeof(Step));
            o.own = c.Take(o.ownBytes);
            outputs.push_back(o);
        }
        return c.ok && !c.left && !outputs.empty();
    }
};

// ---- the partner's body: pieces of the game's own files ----
struct Body
{
    const char* folder;
    struct Source
    {
        std::wstring path;
        uint64_t size;
    };
    struct Piece
    {
        uint32_t source, length;
        uint64_t offset;
    };
    std::vector<Source> sources;
    std::vector<Piece> pieces;
    uint64_t size = 0;

    bool Load(const std::wstring& game)
    {
        std::vector<uint8_t> file;
        if (!ReadAll(game + L"coop\\recipes\\" + std::wstring(folder, folder + strlen(folder)) + L"\\body.src", file) ||
            !Intact(file, "AIBODY01"))
            return false;
        Cursor c{file.data() + 8, file.size() - 28};
        const uint32_t version = c.Get<uint32_t>(), files = c.Get<uint32_t>(), count = c.Get<uint32_t>();
        size = c.Get<uint64_t>();
        c.Take(20); // its SHA-1: every recipe names it too
        for (uint32_t i = 0; i < files && c.ok; i++)
        {
            Source s;
            s.path = c.Path();
            s.size = c.Get<uint64_t>();
            sources.push_back(s);
        }
        for (uint32_t i = 0; i < count && c.ok; i++) pieces.push_back(c.Get<Piece>());
        return c.ok && !c.left && version == 1;
    }
    // does this game have the body's files? (their sizes; what is read is checked by its SHA-1)
    bool There(const std::wstring& game) const
    {
        for (const Source& s : sources)
            if (FileState(game + s.path).size != s.size) return false;
        return !sources.empty();
    }
    bool Read(const std::wstring& game, uint8_t* out) const
    {
        uint64_t at = 0;
        for (uint32_t i = 0; i < sources.size(); i++)
        {
            const File f(game + sources[i].path);
            at = 0;
            for (const Piece& p : pieces)
            {
                if (at + p.length > size || p.source >= sources.size()) return false;
                if (p.source == i && !f.ReadAt(p.offset, out + at, p.length)) return false;
                at += p.length;
            }
        }
        return at == size;
    }
};

// ---- building ----
enum Result
{
    kLater, // a level nobody has loaded yet
    kBuilt,
    kCurrent,
    kGameChanged, // the player's file isn't the original
    kModDamaged, // a recipe is missing or broken
    kNoRoom, // the disk is full
    kFailed, // another program holds a file, or memory ran out: the next start tries again
};

struct Group // one recipe
{
    std::string name; // "ANIMATION", "GLOBAL" or the level
    std::wstring recipe;
    volatile long result = kLater; // set last
    int files = 0, built = 0;
    DWORD ms = 0;
    std::string message; // what went wrong
    std::unordered_set<std::wstring> served; // the files of coop\gen\ the game gets, lowercase
    Result ahead = kLater; // for a level that isn't built yet: why it will fail (Look)
    std::string aheadMessage;

    bool Good() const { return result == kBuilt || result == kCurrent; }
    long Now() const { return result == kLater ? ahead : result; }
};

struct State
{
    std::wstring game; // the game's folder, with its closing backslash
    std::vector<Group> groups;
    int level = 0; // where the levels begin in `groups`
    const Body* body = nullptr;
    Body bodies[2] = {{"ellen"}, {"taylor"}};
    std::string passedOver; // why the first choice of a body wasn't taken, for the log
    bool tooFull = false; // the disk has no room for the levels still to be built
    CRITICAL_SECTION lock;
    DWORD ms = 0;
};
inline State& g_state = *new State; // (never destroyed: the game still opens files while it ends)
inline __declspec(thread) bool t_building = false; // this thread is building: the files it opens are not the game's

inline std::string Text(const char* format, ...)
{
    char s[400];
    va_list args;
    va_start(args, format);
    _vsnprintf_s(s, _TRUNCATE, format, args);
    va_end(args);
    return s;
}

inline std::wstring OutputPath(const Output& o)
{
    return g_state.game + L"coop\\gen\\" + o.path;
}
inline std::wstring StampPath(const Output& o)
{
    return OutputPath(o) + L".stamp";
}

inline std::string Stamp(const Output& o, const FileState& state)
{
    std::string hex;
    for (const uint8_t b : o.sha) hex += Text("%02x", b);
    return Text("AICOOP %s %llu %llu\n", hex.c_str(), static_cast<unsigned long long>(state.size),
        static_cast<unsigned long long>(state.time));
}
inline bool IsCurrent(const Output& o)
{
    const FileState state(OutputPath(o));
    std::vector<uint8_t> stamp;
    return state.there && state.size == o.size && ReadAll(StampPath(o), stamp) &&
           std::string(stamp.begin(), stamp.end()) == Stamp(o, state);
}

inline bool DiskFull(DWORD error)
{
    return error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL;
}

// One file, from its recipe: written beside its place, checked, then moved there.
inline Result Build(const Output& o, const uint8_t* body, uint64_t bodySize, std::string& message)
{
    const std::wstring original = g_state.game + o.path, out = OutputPath(o), beside = out + L".building";
    const FileState state(original);
    if (state.size != o.originalSize)
    {
        message = Text("your game's %ls has %llu bytes instead of %llu", o.path.c_str(),
            static_cast<unsigned long long>(state.size), static_cast<unsigned long long>(o.originalSize));
        return kGameChanged;
    }
    const File in(original);
    if (!in)
    {
        message = Text("your game's %ls can't be read (error %lu)", o.path.c_str(), GetLastError());
        return kFailed;
    }
    const Memory window(kWindow); // small steps are gathered here
    if (!window.p)
    {
        message = "out of memory";
        return kFailed;
    }
    MakeFolders(beside);
    File file(beside, true);
    DWORD error = file ? 0 : GetLastError(), held = 0; // error: the first one that stopped the writing
    Sha1 sha;
    uint64_t total = 0;
    bool readable = true, sound = true;
    const auto flush = [&] {
        DWORD done = 0;
        if (!held || error) return;
        sha.Add(window.p, held);
        total += held;
        if (!WriteFile(file.h, window.p, held, &done, nullptr))
            error = GetLastError();
        else if (done != held)
            error = ERROR_DISK_FULL;
        held = 0;
    };
    for (uint32_t i = 0; i < o.steps && readable && !error; i++)
    {
        Step s;
        memcpy(&s, o.step + i * sizeof(Step), sizeof(Step));
        const uint64_t limit = s.kind == 1 ? o.originalSize : s.kind == 2 ? bodySize : s.kind == 3 ? o.ownBytes : 0;
        if (s.offset > limit || s.length > limit - s.offset)
        {
            sound = false;
            break;
        }
        const uint8_t* from = s.kind == 2 ? body + s.offset : o.own + s.offset;
        for (uint32_t done = 0; done < s.length && readable && !error;)
        {
            const DWORD n = s.length - done < kWindow ? s.length - done : kWindow;
            if (held + n > kWindow) flush();
            if (error) break;
            if (s.kind != 1)
                memcpy(window.p + held, from + done, n);
            else if (!in.ReadAt(s.offset + done, window.p + held, n))
                readable = false;
            held += n;
            done += n;
        }
    }
    flush();
    // The file has to be on the disk before its name and its stamp are. Otherwise a power cut could leave a file with
    // the right size and time, but with holes in it.
    if (!error && !FlushFileBuffers(file.h) && DiskFull(GetLastError())) error = ERROR_DISK_FULL;
    file.Close();
    uint8_t got[20];
    sha.Finish(got);
    if (error || !sound || !readable || total != o.size || memcmp(got, o.sha, 20))
    {
        DeleteFileW(beside.c_str());
        if (error)
            message = Text("coop\\gen\\%ls couldn't be written (error %lu)", o.path.c_str(), error);
        else
            message = sound ? Text("your game's %ls isn't the original", o.path.c_str()) : "its recipe is damaged";
        return error ? DiskFull(error) ? kNoRoom : kFailed : sound ? kGameChanged : kModDamaged;
    }
    for (int tries = 0; !MoveFileExW(beside.c_str(), out.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        tries++)
    {
        error = GetLastError();
        // A virus scanner may hold a new file for a moment.
        if (tries < 50 && (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED))
        {
            Sleep(100);
            continue;
        }
        message = Text("coop\\gen\\%ls couldn't be put in place (error %lu)", o.path.c_str(), error);
        DeleteFileW(beside.c_str());
        return DiskFull(error) ? kNoRoom : kFailed;
    }
    const std::string stamp = Stamp(o, FileState(out));
    const File note(StampPath(o), true);
    DWORD done = 0;
    if (note) WriteFile(note.h, stamp.data(), static_cast<DWORD>(stamp.size()), &done, nullptr);
    return kBuilt;
}

// Everything one recipe makes. A file that is there already and current stays.
inline Result Ensure(Group& g)
{
    const FolderLock one(g_state.game);
    if (one.late)
    {
        g.message = "another copy of the game is still building";
        return kFailed;
    }
    Recipe recipe;
    if (!recipe.Load(g.recipe))
    {
        g.message = "its recipe is missing or damaged";
        return kModDamaged;
    }
    g.files = static_cast<int>(recipe.outputs.size());
    std::vector<const Output*> missing;
    for (const Output& o : recipe.outputs)
        if (!IsCurrent(o)) missing.push_back(&o);

    Result result = missing.empty() ? kCurrent : kBuilt;
    if (!missing.empty())
    {
        const Memory body(static_cast<size_t>(recipe.bodySize));
        if (recipe.bodySize)
        {
            uint8_t sha[20] = {};
            if (!body.p)
            {
                g.message = "out of memory";
                return kFailed;
            }
            if (!g_state.body || g_state.body->size != recipe.bodySize || !g_state.body->Read(g_state.game, body.p))
                result = kGameChanged;
            else
                Sha1::Of(body.p, body.size, sha);
            if (memcmp(sha, recipe.bodySha, 20)) result = kGameChanged;
            if (result != kBuilt) g.message = "the partner's body couldn't be read from your game's files";
        }
        for (const Output* o : missing)
        {
            if (result != kBuilt) break;
            result = Build(*o, body.p, body.size, g.message);
            g.built += result == kBuilt;
        }
    }
    if (result == kFailed) return result; // What is finished stays for the next start.
    if (result != kBuilt && result != kCurrent) // none of it, then
    {
        for (const Output& o : recipe.outputs)
        {
            DeleteFileW(OutputPath(o).c_str());
            DeleteFileW(StampPath(o).c_str());
        }
        return result;
    }
    for (const Output& o : recipe.outputs)
    {
        std::wstring key = o.path;
        for (wchar_t& c : key) c = static_cast<wchar_t>(towlower(c));
        g.served.insert(key);
    }
    return result;
}

inline void EnsureNow(Group& g)
{
    const DWORD t0 = GetTickCount();
    Result r = kFailed;
    t_building = true;
    try
    {
        r = Ensure(g);
    }
    catch (const std::exception&)
    {
        g.message = "out of memory";
    }
    t_building = false;
    g.ms = GetTickCount() - t0;
    InterlockedExchange(&g.result, r);
}

// A look at a level when the mod starts, so that a changed game shows in the menu and not in the middle of a mission:
// the recipe, and the sizes of the game's own files. Returns the number of bytes that are still to be built.
inline uint64_t Look(Group& g)
{
    Recipe recipe;
    uint64_t bytes = 0;
    if (!recipe.Load(g.recipe))
    {
        g.ahead = kModDamaged;
        g.aheadMessage = "its recipe is damaged";
        return 0;
    }
    for (const Output& o : recipe.outputs)
    {
        if (IsCurrent(o)) continue;
        bytes += o.size;
        if (g.ahead != kLater || FileState(g_state.game + o.path).size == o.originalSize) continue;
        g.ahead = kGameChanged;
        g.aheadMessage = Text("your game's %ls isn't the original", o.path.c_str());
    }
    return bytes;
}

// The start, before the game opens its files. choice: "taylor" to try her first; otherwise Ellen, and Taylor if this
// game doesn't have her.
inline void Start(const wchar_t* game, const char* choice, std::unordered_set<std::wstring>& ready)
{
    State& s = g_state;
    const DWORD t0 = GetTickCount();
    s.game = game;
    InitializeCriticalSection(&s.lock);
    const std::wstring recipes = s.game + L"coop\\recipes\\";
    const auto folder = [&](const Body& b) {
        return recipes + std::wstring(b.folder, b.folder + strlen(b.folder)) + L"\\";
    };
    s.groups.push_back({"ANIMATION", recipes + L"animation.recipe"});
    EnsureNow(s.groups[0]);

    const int first = _stricmp(choice, "taylor") ? 0 : 1;
    for (int i = 0; i < 2; i++) // the first one that this game has and whose textures go in
    {
        Body& b = s.bodies[first ^ i];
        const bool loaded = b.Load(s.game);
        if (!loaded) s.passedOver += Text(" %s: body.src is missing or damaged.", b.folder);
        if (!loaded || !b.There(s.game)) continue;
        s.body = &b;
        s.groups.resize(1);
        s.groups.push_back({"GLOBAL", folder(b) + L"GLOBAL.recipe"});
        EnsureNow(s.groups[1]);
        if (s.groups[1].Good()) break;
        s.passedOver += Text(" %s: %s.", b.folder, s.groups[1].message.c_str());
    }
    s.level = static_cast<int>(s.groups.size());
    WIN32_FIND_DATAW entry;
    const HANDLE search = s.level == 2 && s.groups[1].Good()
                              ? FindFirstFileW((folder(*s.body) + L"*.recipe").c_str(), &entry)
                              : INVALID_HANDLE_VALUE;
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            const std::wstring file = entry.cFileName;
            std::string name;
            for (size_t i = 0; i + 7 < file.size(); i++) name += static_cast<char>(file[i]);
            if (name != "GLOBAL") s.groups.push_back({name, folder(*s.body) + file});
        } while (FindNextFileW(search, &entry));
        FindClose(search);
    }
    for (int i = 0; i < s.level; i++)
        if (s.groups[i].Good()) ready.insert(s.groups[i].served.begin(), s.groups[i].served.end());
    uint64_t bytes = 0;
    ULARGE_INTEGER room;
    for (size_t i = s.level; i < s.groups.size(); i++) bytes += Look(s.groups[i]);
    s.tooFull = GetDiskFreeSpaceExW(s.game.c_str(), &room, nullptr, nullptr) && room.QuadPart < bytes;
    s.ms = GetTickCount() - t0;
}

// Does coop\gen\ have this file of a level? (lowercase, below the game's folder; any thread.) The first file of a level
// the game asks for builds that level, on the thread that loads it. Any other thread waits for that.
inline bool LevelServed(const std::wstring& key)
{
    constexpr wchar_t levels[] = L"data\\env\\production\\";
    constexpr size_t from = _countof(levels) - 1;
    if (t_building || key.compare(0, from, levels)) return false;
    const std::wstring level = key.substr(from, key.find(L'\\', from) - from);
    for (size_t i = g_state.level; i < g_state.groups.size(); i++)
    {
        Group& g = g_state.groups[i];
        if (level.size() != g.name.size() ||
            _wcsicmp(level.c_str(), std::wstring(g.name.begin(), g.name.end()).c_str()))
            continue;
        if (g.result == kLater)
        {
            EnterCriticalSection(&g_state.lock);
            if (g.result == kLater) EnsureNow(g);
            LeaveCriticalSection(&g_state.lock);
        }
        return g.Good() && g.served.count(key) != 0;
    }
    return false;
}
} // namespace gamedata
