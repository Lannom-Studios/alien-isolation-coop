#pragma once
// Builds COOP_VOICE.BNK, the sound bank that plays the partner's voice in the game's own sound engine (wwvoice.h). It
// is made at each start from the banks of the player's own game and goes to coop\gen\data\sound\<language>\.
//
// It has the source of UI.BNK's Audio Input sound, the parameters of an NPC's line, a copy of the NPC dialogue mixer of
// DIALOGUE_M0101.BNK with its falloff, and UI.BNK's Play and Stop actions. A plugin source also needs its settings.
// They are an object of their own (an FxCustom, HIRC type 19) with the same id as the source: without it the sound ends
// as it starts, and the plugin never runs.
//
// The voice goes straight to the master bus. The NPC dialogue's bus lies under the one for all sound effects, where the
// player's volume for effects would scale the voice too, the pause menu would stop it (UI.BNK's MENU_PAUSE pauses that
// bus), and cutscenes and fades would silence it. The partner's position, the walls and doors in between and the rooms'
// reverb don't depend on the bus.
#include "core/base.h"
#include "core/gamedata.h" // MakeFolders

#define WV_RATE 48000
namespace wwbank
{
// ---- a Wwise v88 bank: BKHD, HIRC (u8 type, u32 size, u32 id, body), STID ----
enum
{
    T_SOUND = 2,
    T_ACTION = 3,
    T_EVENT = 4,
    T_RANSEQ = 5,
    T_SWITCH = 6,
    T_MIXER = 7,
    T_LAYER = 9,
    T_ATTEN = 14,
    T_FXSHARE = 18,
    T_FXCUSTOM = 19
};
struct Obj
{
    uint8_t type;
    const uint8_t* body;
    uint32_t len;
};
struct Bank
{
    std::vector<uint8_t> data;
    std::unordered_map<uint32_t, Obj> objs;
    const uint8_t* bkhd = nullptr;
    uint32_t bkhdLen = 0;
};
static uint32_t Fnv1(const char* s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
    {
        h *= 16777619u;
        h ^= (uint8_t)tolower((unsigned char)*s);
    }
    return h;
} // A Wwise ShortID: FNV-1 of the name in lower case
static bool ReadAll(const wchar_t* path, std::vector<uint8_t>& out)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 512ll * 1024 * 1024;
    if (ok)
    {
        out.resize((size_t)sz.QuadPart);
        DWORD rd = 0;
        ok = ReadFile(h, out.data(), (DWORD)out.size(), &rd, nullptr) && rd == out.size();
    }
    CloseHandle(h);
    return ok;
}
static bool Parse(Bank& b)
{
    const uint8_t* d = b.data.data();
    const size_t n = b.data.size();
    size_t o = 0;
    while (o + 8 <= n)
    {
        uint32_t ln;
        memcpy(&ln, d + o + 4, 4);
        if (ln > n - o - 8) return false;
        if (!memcmp(d + o, "BKHD", 4))
        {
            b.bkhd = d + o + 8;
            b.bkhdLen = ln;
        }
        else if (!memcmp(d + o, "HIRC", 4))
        {
            size_t p = o + 8;
            const size_t end = p + ln;
            uint32_t cnt;
            if (ln < 4) return false;
            memcpy(&cnt, d + p, 4);
            p += 4;
            for (uint32_t k = 0; k < cnt; k++)
            {
                if (p + 9 > end) return false;
                const uint8_t t = d[p];
                uint32_t sz, id;
                memcpy(&sz, d + p + 1, 4);
                memcpy(&id, d + p + 5, 4);
                if (sz < 4 || sz > end - p - 5) return false;
                b.objs[id] = {t, d + p + 9, sz - 4};
                p += 5 + sz;
            }
        }
        o += 8 + ln;
    }
    return b.bkhd && b.bkhdLen >= 8 && !b.objs.empty();
}
// Where a sound's NodeBaseParams start: its source block comes first. A sound that is too short for any gives its end.
static size_t BaseStart(const Obj& o)
{
    if (o.type != T_SOUND) return 0;
    if (o.len < 32) return o.len;
    uint32_t plugin, stype;
    memcpy(&plugin, o.body, 4);
    memcpy(&stype, o.body + 4, 4);
    size_t p = 16 + (stype != 1 ? 8 : 0) + 1;
    if ((plugin & 0xF) == 2 || (plugin & 0xF) == 5)
    {
        uint32_t ps;
        memcpy(&ps, o.body + p, 4);
        p += 4;
        if (ps > o.len - p) return o.len;
        p += ps;
    }
    return p;
}
// The offset of the parent's id in the NodeBaseParams that start at o. In an object that is too short it can lie past
// the end.
static size_t ParentAt(const Obj& x, size_t o)
{
    if (o + 2 > x.len) return x.len;
    const uint8_t nfx = x.body[o + 1];
    o += 2;
    if (nfx) o += 1 + nfx * 7;
    return o + 4; // After the override of the output bus
}
static uint32_t ParentOf(const Obj& o)
{
    const size_t p = ParentAt(o, BaseStart(o));
    if (p + 4 > o.len) return 0;
    uint32_t v;
    memcpy(&v, o.body + p, 4);
    return v;
}
static void PutObj(std::vector<uint8_t>& out, uint8_t t, uint32_t id, const std::vector<uint8_t>& body)
{
    out.push_back(t);
    const uint32_t sz = (uint32_t)body.size() + 4;
    out.insert(out.end(), (const uint8_t*)&sz, (const uint8_t*)&sz + 4);
    out.insert(out.end(), (const uint8_t*)&id, (const uint8_t*)&id + 4);
    out.insert(out.end(), body.begin(), body.end());
}
static const uint32_t kTplMixer = 0x3345C588u, kAiSound = 0x26AB29F1u, kAiPlay = 0x03549516u, kAiStop = 0x3BD0AD4Fu;
static uint32_t g_playEvt = 0, g_stopEvt = 0, g_bankId = 0;
static bool g_npcBus = false; // coop.ini voice_engine = 2 (read in mode.h): the voice stays on the NPC dialogue's bus
static char g_msg[160] = "";
static int g_written = 0, g_langs = 0;
// The bank for one language, from its NPC dialogue mixer, a line under that, and UI.BNK's Audio Input sound
static bool Build(const Bank& dlg, const Bank& ui, std::vector<uint8_t>& out)
{
    auto it = dlg.objs.find(kTplMixer);
    if (it == dlg.objs.end() || it->second.type != T_MIXER)
    {
        strcpy_s(g_msg, "no NPC dialogue mixer in DIALOGUE_M0101.BNK");
        return false;
    }
    const Obj& mx = it->second;
    size_t po = ParentAt(mx, 0) + 4 + 2; // After the parent and the two priority bytes
    for (const int each : {4, 8}) // The mixer's properties, then its ranged properties
        if (po < mx.len) po += 1 + (1 + each) * mx.body[po];
    if (po + 11 > mx.len || memcmp(mx.body + po, "\x01\x00\x01", 3))
    {
        strcpy_s(g_msg, "the NPC dialogue mixer isn't 3D as expected");
        return false;
    }
    uint32_t atten;
    memcpy(&atten, mx.body + po + 7, 4);
    auto at = dlg.objs.find(atten);
    if (at == dlg.objs.end() || at->second.type != T_ATTEN)
    {
        strcpy_s(g_msg, "the NPC falloff isn't in DIALOGUE_M0101.BNK");
        return false;
    }
    uint32_t nch;
    memcpy(&nch, mx.body + mx.len - 8, 4);
    if (nch != 1)
    {
        strcpy_s(g_msg, "the NPC dialogue mixer's children aren't as expected");
        return false;
    }
    // A line under the mixer: its own parameters inherit the mixer's positioning and sends
    const Obj* line = nullptr;
    for (const auto& kv : dlg.objs)
    {
        if (kv.second.type != T_SOUND) continue;
        uint32_t p = ParentOf(kv.second);
        for (int d = 0; d < 6 && p && p != kTplMixer; d++)
        {
            auto pi = dlg.objs.find(p);
            p = pi == dlg.objs.end() ? 0 : ParentOf(pi->second);
        }
        if (p == kTplMixer)
        {
            line = &kv.second;
            break;
        }
    }
    if (!line)
    {
        strcpy_s(g_msg, "no NPC line under the dialogue mixer");
        return false;
    }
    auto ai = ui.objs.find(kAiSound);
    auto ap = ui.objs.find(kAiPlay);
    auto as = ui.objs.find(kAiStop);
    if (ai == ui.objs.end() || ap == ui.objs.end() || as == ui.objs.end())
    {
        strcpy_s(g_msg, "UI.BNK's audio-input sound isn't as expected");
        return false;
    }
    uint32_t aiPlugin, aiSrc;
    memcpy(&aiPlugin, ai->second.body, 4);
    memcpy(&aiSrc, ai->second.body + 8, 4);
    if (ai->second.len < 32 || aiPlugin != 0x00C80002u || ap->second.len != 14 || as->second.len != 14)
    {
        strcpy_s(g_msg, "UI.BNK's audio-input sound isn't the Audio Input plugin's");
        return false;
    }
    auto fx = ui.objs.find(aiSrc);
    uint32_t fxPlugin = 0; // The settings of the source's plugin, an object with the source's id (164701DC in UI.BNK)
    if (fx != ui.objs.end() && fx->second.len >= 8) memcpy(&fxPlugin, fx->second.body, 4);
    if (fx == ui.objs.end() || fx->second.type != T_FXCUSTOM || fxPlugin != aiPlugin)
    {
        strcpy_s(g_msg, "UI.BNK's audio-input source has no plugin settings as expected");
        return false;
    }
    const uint32_t bank = Fnv1("COOP_VOICE"), mixer = Fnv1("coop_voice_mixer"), sound = Fnv1("coop_voice_sound"),
                   src = Fnv1("coop_voice_source");
    const uint32_t playA = Fnv1("coop_voice_play_action"), stopA = Fnv1("coop_voice_stop_action"),
                   playE = Fnv1("play_coop_voice"), stopE = Fnv1("stop_coop_voice");
    for (uint32_t id : {mixer, sound, src, playA, stopA, playE, stopE})
        if (dlg.objs.count(id) || ui.objs.count(id))
        {
            strcpy_s(g_msg, "an id clash");
            return false;
        }
    std::vector<uint8_t> hirc;
    uint32_t count = 0;
    {
        std::vector<uint8_t> b(at->second.body, at->second.body + at->second.len);
        PutObj(hirc, T_ATTEN, atten, b);
        count++;
    }
    {
        std::vector<uint8_t> b(fx->second.body, fx->second.body + fx->second.len);
        PutObj(hirc, T_FXCUSTOM, src, b);
        count++;
    } // Before the sound, as in UI.BNK
    if (mx.len > 3 && mx.body[1])
    {
        // The mixer's own effects (the NPC dialogue's parametric EQ, which is in every dialogue bank). Wwise shares an
        // object that two banks hold.
        for (int k = 0; k < mx.body[1] && 3 + 7 * k + 5 <= (int)mx.len; k++)
        {
            uint32_t fid;
            memcpy(&fid, mx.body + 3 + 7 * k + 1, 4);
            auto fs = dlg.objs.find(fid);
            if (fs != dlg.objs.end() && fs->second.type == T_FXSHARE)
            {
                std::vector<uint8_t> b(fs->second.body, fs->second.body + fs->second.len);
                PutObj(hirc, T_FXSHARE, fid, b);
                count++;
            }
        }
    }
    { // The sound: the Audio Input's source block, and the line's own parameters with the new mixer as their parent
        const size_t aiBs = BaseStart(ai->second), lnBs = BaseStart(*line);
        std::vector<uint8_t> b(ai->second.body, ai->second.body + aiBs);
        memcpy(&b[8], &src, 4);
        std::vector<uint8_t> base(line->body + lnBs, line->body + line->len);
        const size_t pa = ParentAt(*line, lnBs) - lnBs;
        memcpy(&base[pa], &mixer, 4);
        b.insert(b.end(), base.begin(), base.end());
        PutObj(hirc, T_SOUND, sound, b);
        count++;
    }
    { // The mixer: a copy of the NPC dialogue's, with the sound as its only child and the master bus as its output
        std::vector<uint8_t> b(mx.body, mx.body + mx.len - 8);
        const uint32_t one = 1, master = Fnv1("Master Audio Bus");
        if (!g_npcBus) memcpy(&b[ParentAt(mx, 0) - 4], &master, 4);
        b.insert(b.end(), (const uint8_t*)&one, (const uint8_t*)&one + 4);
        b.insert(b.end(), (const uint8_t*)&sound, (const uint8_t*)&sound + 4);
        PutObj(hirc, T_MIXER, mixer, b);
        count++;
    }
    { // UI.BNK's Play and Stop actions, on the new sound. The last word of the Play action is its bank
        std::vector<uint8_t> p(ap->second.body, ap->second.body + 14);
        memcpy(&p[2], &sound, 4);
        memcpy(&p[10], &bank, 4);
        PutObj(hirc, T_ACTION, playA, p);
        count++;
        std::vector<uint8_t> s(as->second.body, as->second.body + 14);
        memcpy(&s[2], &sound, 4);
        PutObj(hirc, T_ACTION, stopA, s);
        count++;
        const uint32_t one = 1;
        std::vector<uint8_t> e(8);
        memcpy(&e[0], &one, 4);
        memcpy(&e[4], &playA, 4);
        PutObj(hirc, T_EVENT, playE, e);
        count++;
        memcpy(&e[4], &stopA, 4);
        PutObj(hirc, T_EVENT, stopE, e);
        count++;
    }
    out.clear();
    auto sec = [&](const char* tag, const std::vector<uint8_t>& body) {
        out.insert(out.end(), tag, tag + 4);
        const uint32_t l = (uint32_t)body.size();
        out.insert(out.end(), (const uint8_t*)&l, (const uint8_t*)&l + 4);
        out.insert(out.end(), body.begin(), body.end());
    };
    std::vector<uint8_t> bkhd(dlg.bkhd, dlg.bkhd + dlg.bkhdLen);
    memcpy(&bkhd[4], &bank, 4);
    sec("BKHD", bkhd);
    std::vector<uint8_t> h;
    h.insert(h.end(), (const uint8_t*)&count, (const uint8_t*)&count + 4);
    h.insert(h.end(), hirc.begin(), hirc.end());
    sec("HIRC", h);
    std::vector<uint8_t> st;
    const uint32_t one = 1;
    const char* nm = "COOP_VOICE";
    const uint8_t nl = (uint8_t)strlen(nm);
    st.insert(st.end(), (const uint8_t*)&one, (const uint8_t*)&one + 4);
    st.insert(st.end(), (const uint8_t*)&one, (const uint8_t*)&one + 4);
    st.insert(st.end(), (const uint8_t*)&bank, (const uint8_t*)&bank + 4);
    st.push_back(nl);
    st.insert(st.end(), nm, nm + nl);
    sec("STID", st);
    // Read back as a check: the sound is under the mixer and has its source and the settings, and both events are there
    Bank chk;
    chk.data = out;
    if (!Parse(chk) || !chk.objs.count(sound) || ParentOf(chk.objs[sound]) != mixer || !chk.objs.count(playE) ||
        !chk.objs.count(stopE) || !chk.objs.count(src) || chk.objs[src].type != T_FXCUSTOM ||
        memcmp(chk.objs[sound].body + 8, &src, 4))
    {
        strcpy_s(g_msg, "the bank didn't read back");
        return false;
    }
    g_playEvt = playE;
    g_stopEvt = stopE;
    g_bankId = bank;
    return true;
}
// Called from DllMain at each start, before the file calls are redirected to coop\gen\. Makes a bank for each language
// folder. Those that are in place afterwards are added to `ready`, as the paths under which the game asks for them.
static void EnsureAll(const wchar_t* gameDir, std::unordered_set<std::wstring>* ready)
{
    const std::wstring snd = std::wstring(gameDir) + L"DATA\\SOUND\\";
    Bank ui;
    if (!ReadAll((snd + L"UI.BNK").c_str(), ui.data) || !Parse(ui))
    {
        strcpy_s(g_msg, "UI.BNK unreadable");
        return;
    }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((snd + L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        Bank dlg;
        if (!ReadAll((snd + fd.cFileName + L"\\DIALOGUE_M0101.BNK").c_str(), dlg.data) || !Parse(dlg)) continue;
        std::vector<uint8_t> bnk;
        g_langs++;
        if (!Build(dlg, ui, bnk)) continue;
        const std::wstring rel = std::wstring(L"data\\sound\\") + fd.cFileName + L"\\coop_voice.bnk";
        const std::wstring dir = std::wstring(gameDir) + L"coop\\gen\\data\\sound\\" + fd.cFileName,
                           path = dir + L"\\coop_voice.bnk";
        std::vector<uint8_t> have;
        const bool same = ReadAll(path.c_str(), have) && have == bnk;
        if (!same)
        {
            gamedata::MakeFolders(path);
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE) continue;
            DWORD wr = 0;
            const bool ok = WriteFile(f, bnk.data(), (DWORD)bnk.size(), &wr, nullptr) && wr == bnk.size();
            CloseHandle(f);
            if (!ok) continue;
        }
        std::wstring key = rel;
        for (auto& ch : key) ch = (wchar_t)towlower(ch);
        if (ready) ready->insert(key);
        g_written++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (g_written) sprintf_s(g_msg, "built for %d of %d language folders", g_written, g_langs);
}
} // namespace wwbank
