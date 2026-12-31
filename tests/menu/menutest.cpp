// Tests the multiplayer pages (menu/menu.h) without the game: the mod's own code against a stand-in for the front end's
// movie. The stand-in sits behind the engine's Scaleform calls and has the movie's classes as its scripts define them
// (frontend.menu.Menu, MenuPage and the kinds of MenuItem): what a press does, when a row's box exists, what a
// transition holds up, and which calls play a sound.
//
//  menutest [saves]
//      plays through the pages as a player would and says what is wrong
//      saves: with relay_mission_start = 0 in coop.ini: the missions of the player's own saves instead of every mission
//  menutest pages <texts>
//      prints every page there is, for menu_text.py to measure and draw
//      <texts>: a file with every message of the co-op server and the link, one a line ("err <text>" or "trouble <text>")
#ifndef COOP_BUILD
#define COOP_BUILD 42
#endif
#include "core/base.h"
#include <map>
#include <algorithm>
#include <functional>

static DWORD g_now = 1000;
static DWORD FakeTicks()
{
    return g_now;
}
#define GetTickCount FakeTicks
static bool g_ctrl = false, g_shift = false, g_num = false;
static SHORT FakeKeyState(int k)
{
    return (SHORT)((k == VK_CONTROL && g_ctrl) || (k == VK_SHIFT && g_shift) ? 0x8000 : k == VK_NUMLOCK && g_num);
}
#define GetKeyState FakeKeyState
static bool g_french = false;
static UINT FakeMapKey(UINT c, UINT how) // A US keyboard, or a French one with the hyphen on the 6
{
    return how == MAPVK_VK_TO_CHAR ? (g_french ? (c == '6' ? '-' : 0xE9) : c)
           : c == 0x1E             ? 'A'
           : c == 0x30             ? 'B'
           : c == 0x2E             ? 'C'
           : c == 0x1C             ? VK_RETURN
                                   : 0;
}
#define MapVirtualKeyA FakeMapKey
static std::string g_clip;
static bool g_clipBusy = false; // These stand in for the clipboard. The PC's own is never touched.
static HANDLE ClipGet()
{
    static HGLOBAL s_g = nullptr;
    if (s_g) GlobalFree(s_g);
    s_g = GlobalAlloc(GMEM_MOVEABLE, g_clip.size() + 1);
    memcpy(GlobalLock(s_g), g_clip.c_str(), g_clip.size() + 1);
    GlobalUnlock(s_g);
    return s_g;
}
static HANDLE ClipSet(HANDLE g)
{
    g_clip = (const char*)GlobalLock(g);
    GlobalUnlock(g);
    return g;
}
#define OpenClipboard(w) (!g_clipBusy ? TRUE : FALSE)
#define CloseClipboard() true
#define EmptyClipboard() true
#define IsClipboardFormatAvailable(f) (!g_clip.empty())
#define GetClipboardData(f) ClipGet()
#define SetClipboardData(f, g) ClipSet(g)
#include "net/link.h"
#include "menu/menu.h"

static int g_bad = 0;
static void Bad(const char* fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    printf("!! ");
    vprintf(fmt, a);
    printf("\n");
    va_end(a);
    g_bad++;
}
#define CHECK(ok, ...)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(ok)) Bad(__VA_ARGS__);                                                                                   \
    } while (0)

// ---- the movie ----
struct Obj;
struct Val
{
    int t = 0;
    double n = 0;
    std::string s;
    Obj* o = nullptr;
}; // t: the type as in GFx::Value: 0 undefined, 2 bool, 3 int, 6 string, 8 object
struct Obj
{
    std::string cls;
    std::map<std::string, Val> m;
    std::vector<Val> list;
};
static Val Num(int i)
{
    Val v;
    v.t = 3;
    v.n = i;
    return v;
}
static Val Bool(bool b)
{
    Val v;
    v.t = 2;
    v.n = b;
    return v;
}
static Val Str(const std::string& s)
{
    Val v;
    v.t = 6;
    v.s = s;
    return v;
}
static Val Ref(Obj* o)
{
    Val v;
    if (o)
    {
        v.t = 8;
        v.o = o;
    }
    return v;
}
static Obj* New(const std::string& cls)
{
    Obj* o = new Obj;
    o->cls = cls;
    return o;
}
static Obj *g_menuO, *g_rootO, *g_cur, *g_toShow;
static std::vector<Obj*> g_provider, g_buttons;
static std::map<int, Obj*> g_items, g_pages;
static int g_noPage = 0; // How many more times the menu doesn't find a page
static int g_sel = 0, g_toSel = 0, g_playing = 0, g_autoId = 300, g_live = 0, g_selectSounds = 0, g_acceptSounds = 0,
           g_shows = 0;
static bool g_refreshNeeded = false;
static std::string g_line; // The line under the menu
static bool Is(const Obj* o, const char* cls)
{
    return o->cls == std::string("frontend.menu.") + cls;
}
static bool Option(const Obj* o)
{
    return o->cls.find("MenuItemOption") != std::string::npos;
}
static int IdOf(Obj* o)
{
    Obj* id = o->m["id"].o;
    return id ? (int)id->m["value"].n : -1;
}
static std::string LabelOf(Obj* o, const char* list, int k)
{
    Obj* a = o->m[list].o;
    return a && k >= 0 && k < (int)a->list.size() ? a->list[k].s : "";
}
static void Describe(Obj* o, const std::string& d)
{
    o->m["description"] = Str(d);
    if (g_sel < (int)g_provider.size() && IdOf(g_provider[g_sel]) == IdOf(o)) g_line = d;
}
static void MakeBox(Obj* o) // MenuItemOption.createComponent in the movie
{
    Obj* c = New("box");
    o->m["_c"] = Ref(c);
    c->m["selected"] = Bool(false);
    if (Is(o, "MenuItemOptionOptionStepper"))
        c->m["label"] = Str(LabelOf(o, "labels", (int)o->m["selectedIndex"].n));
    else if (Is(o, "MenuItemOptionCheckBox"))
        c->m["label"] = Str(LabelOf(o, "labels", o->m["_on"].n ? 0 : 1));
    else
    {
        const std::string l = o->m["label"].s;
        c->m["label"] = Str(l.empty() && Is(o, "MenuItemOptionInputMapper") ? "--" : l);
    }
}
static void Select(int k) // Menu.selectedIndex = k in the movie
{
    g_sel = k;
    if (k < (int)g_provider.size())
    {
        g_line = g_provider[k]->m["description"].s;
        g_selectSounds++;
    }
}
static void Show(Obj* page, int sel)
{
    for (Obj* o : g_provider) o->m.erase("_c");
    g_provider.clear();
    g_buttons.clear();
    for (Val& v : page->list) g_provider.push_back(v.o);
    Select(sel);
    g_shows++;
    for (size_t i = 0; i < g_provider.size() && i < 10; i++)
    {
        Obj* b = New("button");
        b->m["data"] = Ref(g_provider[i]);
        b->m["label"] = g_provider[i]->m["name"];
        g_buttons.push_back(b);
        if (Option(g_provider[i]) && !g_provider[i]->m["_c"].o) MakeBox(g_provider[i]);
    }
    if (!g_provider.empty()) Select(min((int)g_provider.size() - 1, g_sel));
}
static void Refresh()
{
    if (g_playing)
        g_refreshNeeded = true;
    else
        Show(g_cur, g_sel);
}
static void* g_movie;
static void PageChanged()
{
    GVal a = GInt(IdOf(g_cur));
    hEICallback(nullptr, nullptr, g_movie, "fe_on_page_changed", (const unsigned char*)&a, 1);
}
static void Go(Obj* page, int sel)
{
    g_cur = page;
    for (Obj* o : g_provider) o->m.erase("_c");
    g_toShow = page;
    g_toSel = sel;
    g_playing = 10;
    PageChanged();
}
static void Back()
{
    Obj* up = g_cur->m["parentItem"].o ? g_cur->m["parentItem"].o->m["ownerPage"].o : nullptr;
    if (g_playing || !up) return;
    int k = 0;
    for (size_t i = 0; i < up->list.size(); i++)
        if (up->list[i].o == g_cur->m["parentItem"].o) k = (int)i;
    Go(up, k);
}
static void Frame()
{
    if (!g_playing || --g_playing) return;
    if (g_toShow)
    {
        Show(g_toShow, g_toSel);
        g_toShow = nullptr;
        g_playing = 10;
        g_refreshNeeded = false;
    }
    else if (g_refreshNeeded)
    {
        g_refreshNeeded = false;
        Refresh();
    }
}
static void MapItems(Obj* page)
{
    for (Val& v : page->list)
    {
        g_items[IdOf(v.o)] = v.o;
        if (v.o->m["page"].o) MapItems(v.o->m["page"].o);
    }
}
static void MapPages(Obj* page)
{
    g_pages[IdOf(page)] = page;
    for (Val& v : page->list)
        if (v.o->m["page"].o) MapPages(v.o->m["page"].o);
}
static Val Get(Obj* o, const std::string& name)
{
    if (name == "component" && Option(o))
    {
        if (!o->m["_c"].o) MakeBox(o);
        return o->m["_c"];
    }
    if (name == "selected" && Is(o, "MenuItemOptionInputMapper"))
        return Bool(o->m["_c"].o && o->m["_c"].o->m["selected"].n);
    if (name == "selected" && Is(o, "MenuItemOptionCheckBox")) return Bool(o->m["_on"].n != 0);
    if (o == g_menuO && name == "selectedIndex") return Num(g_sel);
    const auto it = o->m.find(name);
    return it == o->m.end() ? Val() : it->second;
}
static void Put(Obj* o, const std::string& name, const Val& v)
{
    Obj* box = o->m.count("_c") ? o->m["_c"].o : nullptr;
    if (o == g_menuO && name == "selectedIndex")
        Select((int)v.n);
    else if (name == "description")
        Describe(o, v.s);
    else if (name == "selected" && Is(o, "MenuItemOptionInputMapper"))
    {
        if (box)
        {
            box->m["selected"] = v;
            g_acceptSounds++;
        }
    }
    else if (name == "selected" && Is(o, "MenuItemOptionCheckBox"))
    {
        o->m["_on"] = v;
        if (box) box->m["label"] = Str(LabelOf(o, "labels", v.n ? 0 : 1));
    }
    else if (name == "selectedIndex")
    {
        const int n = o->m["items"].o ? (int)o->m["items"].o->list.size() : 0;
        if (v.n < 0 || v.n >= n) return;
        o->m[name] = v;
        if (box)
        {
            box->m["label"] = Str(LabelOf(o, "labels", (int)v.n));
            if (o->m["descriptions"].o) Describe(o, LabelOf(o, "descriptions", (int)v.n));
        }
    }
    else if (name == "descriptions")
    {
        o->m[name] = v;
        Describe(o, LabelOf(o, "descriptions", (int)o->m["selectedIndex"].n));
    }
    else if (name == "label" && Option(o))
    {
        o->m[name] = v;
        if (box) box->m["label"] = Str(v.s.empty() && Is(o, "MenuItemOptionInputMapper") ? "--" : v.s);
    }
    else
        o->m[name] = v;
}
static bool Call(Obj* o, const std::string& name, const std::vector<Val>& a, Val* res)
{
    if (o->cls == "Array" && name == "push")
    {
        o->list.push_back(a[0]);
        return true;
    }
    if (o->cls == "page")
    {
        if (name == "addItem" || name == "addItemAtIndex")
        {
            a[0].o->m["ownerPage"] = Ref(o);
            o->list.insert(name == "addItem" ? o->list.end() : o->list.begin() + (int)a[1].n, a[0]);
            return true;
        }
        if (name == "removeAllItems")
        {
            for (Val& v : o->list) v.o->m.erase("ownerPage");
            o->list.clear();
            return true;
        }
    }
    if (o == g_menuO)
    {
        if (name == "getItemFromId")
        {
            const auto it = g_items.find((int)a[0].n);
            if (it != g_items.end()) *res = Ref(it->second);
            return true;
        }
        if (name == "getPageFromId" && g_noPage > 0)
        {
            g_noPage--;
            return false;
        }
        if (name == "getPageFromId")
        {
            const auto it = g_pages.find((int)a[0].n);
            if (it != g_pages.end()) *res = Ref(it->second);
            return true;
        }
        if (name == "getButtonAt")
        {
            if (a[0].n < g_buttons.size()) *res = Ref(g_buttons[(int)a[0].n]);
            return true;
        }
        if (name == "rebuildItemMap")
        {
            g_items.clear();
            MapItems(g_menuO->m["rootPage"].o);
            return true;
        }
        if (name == "rebuildPageMap")
        {
            g_pages.clear();
            MapPages(g_menuO->m["rootPage"].o);
            return true;
        }
        if (name == "refresh")
        {
            Refresh();
            return true;
        }
        if (name == "back")
        {
            Back();
            return true;
        }
    }
    Bad("the movie has no %s.%s", o->cls.c_str(), name.c_str());
    return false;
}
// ---- the engine's side of it ----
struct Iface;
static void ToGame(const Val& v, GVal* g);
static Val FromGame(const GVal& g)
{
    Val v;
    v.t = g.type & 0xF;
    if (v.t == 2 || v.t == 3)
        v.n = g.v.i;
    else if (v.t == 5)
    {
        v.t = 3;
        v.n = g.v.d;
    }
    else if (v.t == 6)
        v.s = g.type & 0x40 ? *(const char* const*)g.v.p : g.v.s;
    else if (v.t == 8)
        v.o = (Obj*)g.v.p;
    return v;
}
struct Iface
{ // GFx::Value::ObjectInterface: +0x10 GetMember, +0x14 SetMember, +0x18 Invoke
    virtual void V0() {}
    virtual void V1() {}
    virtual void V2() {}
    virtual void V3() {}
    virtual bool GetMember(void* p, const char* name, GVal* out, int)
    {
        const Val v = Get((Obj*)p, name);
        ToGame(v, out);
        return v.t != 0;
    }
    virtual bool SetMember(void* p, const char* name, const GVal* v, int)
    {
        Put((Obj*)p, name, FromGame(*v));
        return true;
    }
    virtual bool Invoke(void* p, GVal* res, const char* name, const GVal* args, unsigned n, int)
    {
        std::vector<Val> a;
        for (unsigned i = 0; i < n; i++) a.push_back(FromGame(args[i]));
        Val r;
        const bool ok = Call((Obj*)p, name, a, &r);
        if (res) ToGame(r, res);
        return ok;
    }
};
static Iface g_iface;
static void ToGame(const Val& v, GVal* g) // The caller has to free an object or a string, so they are counted
{
    if (g->type & 0x40) Bad("a value was overwritten that had not been freed");
    *g = GVal{};
    g->type = v.t;
    if (v.t == 2 || v.t == 3) g->v.i = (int)v.n;
    if (v.t == 6)
    {
        g->type |= 0x40;
        g->iface = &g_iface;
        g->v.p = new const char*(_strdup(v.s.c_str()));
        g_live++;
    }
    if (v.t == 8)
    {
        g->type |= 0x40;
        g->iface = &g_iface;
        g->v.p = v.o;
        g_live++;
    }
}
static void __fastcall FakeCreate(void*, void*, GVal* out, const char* cls, const GVal* args, unsigned n)
{
    Obj* o = New(cls);
    std::vector<Val> a;
    for (unsigned i = 0; i < n; i++) a.push_back(FromGame(args[i]));
    const std::string c = cls;
    if (c.find("frontend.enum.") == 0)
        o->m["value"] = a[0];
    else if (c.find("frontend.menu.") == 0)
    {
        Obj* id = New("frontend.enum.MenuItemId");
        id->m["value"] = Num(g_autoId++);
        o->m["id"] = Ref(id);
        o->m["name"] = a[0];
        o->m["enabled"] = Bool(true);
        if (Is(o, "MenuItemExpandable"))
        {
            Obj* p = New("page");
            Obj* pid = New("id");
            pid->m["value"] = Num(g_autoId++);
            p->m["id"] = Ref(pid);
            p->m["title"] = a[0];
            p->m["parentItem"] = Ref(o);
            o->m["page"] = Ref(p);
        }
        if (Is(o, "MenuItemOptionButton") || Is(o, "MenuItemOptionInputMapper")) o->m["label"] = a[1];
        if (Is(o, "MenuItemOptionOptionStepper"))
        {
            o->m["items"] = a[1];
            o->m["labels"] = a[2];
            o->m["selectedIndex"] = Num(0);
            CHECK(a[1].o->list.size() == a[2].o->list.size(), "a stepper with %zu options and %zu labels",
                a[1].o->list.size(), a[2].o->list.size());
        }
        if (Is(o, "MenuItemOptionCheckBox"))
        {
            CHECK(a[1].t == 2 && a[1].n, "a yes / no whose first item is not `true`");
            o->m["labels"] = a[2];
            o->m["_on"] = Bool(false);
        }
    }
    else if (c != "Array")
        Bad("no class %s", cls);
    ToGame(Ref(o), out);
}
static void __fastcall FakeDtor(GVal* v, void*)
{
    if ((v->type & 0xF) == 6)
    {
        free(*(void**)v->v.p);
        delete (const char**)v->v.p;
    }
    g_live--;
}
static DWORD FakeThread()
{
    return 1;
}
static void __fastcall FakeHeap(void*, void*) {}
static void __fastcall FakeCapture(void*, void*, DWORD) {}
static void* __fastcall FakeGetHeap(void*, void*)
{
    return nullptr;
}
static void __fastcall FakeTick(void*, void*, float) {}
static void __fastcall FakeLoaded(void*, void*) {}
static void __fastcall FakeCallback(void*, void*, void*, const char*, const unsigned char*, unsigned) {}
static int g_missions = 5;
static std::string g_started;
static void __fastcall FakeMissions(void*, void*)
{
    static const char* const t[] = {"Closing the Book", "Welcome to Sevastopol", "Encounters", "Seegson Communications",
        "The Quarantine", "The Outbreak", "Seegson Synthetics", "Haven", "Beacon", "The Trap", "Hazard Containment",
        "Synthetic Solution", "Consultation", "The Descent", "The Message", "Transmission", "Desolation",
        "Tomorrow, Together"};
    for (int i = 0; i < 24; i++) g_items.erase(100 + i);
    for (int i = 0; i < g_missions; i++)
    {
        Obj* o = New("frontend.menu.MenuItem");
        char b[96];
        sprintf_s(b, "Mission %d", i + 1);
        o->m["name"] = Str(b);
        sprintf_s(b, "MSSV%02d", i + 1);
        o->m["data"] = Str(b);
        sprintf_s(b, "Mission %d - %s", i + 1, t[i % 18]);
        o->m["description"] = Str(b);
        Obj* id = New("id");
        id->m["value"] = Num(100 + i);
        o->m["id"] = Ref(id);
        g_items[100 + i] = o;
    }
}
static void __cdecl FakeDifficulty(int d)
{
    g_started = "difficulty " + std::to_string(d);
}
static void __fastcall FakeNewGame(void*, void*)
{
    g_started += ", new game";
}
static void __fastcall FakeContinue(void*, void*)
{
    g_started = "continue";
}
static void __fastcall FakeCheckpoint(void*, void*, const char* n)
{
    g_started = std::string("checkpoint ") + n;
}
static void __fastcall FakeLevel(void*, void*, const char* n)
{
    g_started += std::string(", level ") + n;
}
static struct
{
    char name[5][0x46];
    uint32_t entry[5][2], list[0x300 / 4], main[64];
    uintptr_t table, tableP, mainP;
} g_game = {{"Production\\Frontend", "Production\\HAB_Airport", "Production\\SCI_Hub", "Production\\BSP_LV426_Pt01",
    "Production\\BSP_Torrens"}};
static void FakeGame() // The game's level list, as missions.h reads it. The rest of the game's root object is empty.
{
    for (uint32_t i = 0; i < 5; i++)
    {
        g_game.entry[i][1] = i;
        g_game.list[0x50 / 4 + i] = (uint32_t)(uintptr_t)g_game.entry[i];
    }
    g_game.list[0x2D0 / 4] = 5;
    g_game.main[0x3C / 4] = (uint32_t)(uintptr_t)g_game.list;
    g_game.table = (uintptr_t)g_game.name;
    g_game.tableP = (uintptr_t)&g_game.table;
    g_game.mainP = (uintptr_t)g_game.main;
}
static struct
{
    void* vt;
    CRITICAL_SECTION cs;
} g_ui;
static void* g_uiPtr = &g_ui;

// ---- the player's side ----
static unsigned char g_feMenu[0x80];
static GVal g_rootVal;
static int g_leaks = 0;
static void NewMovie(bool samePlace = false) // samePlace: at the address that the last one had
{
    static void* vt[64];
    vt[0x6C / 4] = (void*)&FakeCapture;
    vt[0xC0 / 4] = (void*)&FakeGetHeap;
    void** movie = samePlace ? (void**)g_movie : new void*[4];
    movie[0] = vt;
    g_movie = movie;
    g_provider.clear();
    g_buttons.clear();
    g_playing = 0;
    g_toShow = nullptr;
    g_sel = 0;
    g_rootO = New("root");
    g_menuO = New("menu");
    Obj* page = New("page");
    Obj* pid = New("id");
    pid->m["value"] = Num(0);
    page->m["id"] = Ref(pid);
    for (int i = 0; i < 6; i++)
    {
        static const char* const n[] = {"Start Game", "Continue Game", "Load Game", "Survivor mode", "Options", "Exit"};
        static const int ids[] = {3, 4, 5, 13, 20, 21};
        Obj* o = New("frontend.menu.MenuItem");
        o->m["name"] = Str(n[i]);
        Obj* id = New("id");
        id->m["value"] = Num(ids[i]);
        o->m["id"] = Ref(id);
        o->m["enabled"] = Bool(true);
        o->m["description"] = Str(std::string("What ") + n[i] + " does.");
        o->m["ownerPage"] = Ref(page);
        page->list.push_back(Ref(o));
    }
    g_menuO->m["rootPage"] = Ref(page);
    g_rootO->m["menu"] = Ref(g_menuO);
    g_cur = page;
    g_items.clear();
    g_pages.clear();
    MapItems(page);
    MapPages(page);
    Show(page, 0);
    g_rootVal = GVal{};
    g_rootVal.type = 8 | 0x40;
    g_rootVal.iface = &g_iface;
    g_rootVal.v.p = g_rootO;
    *(void**)(g_feMenu + 8) = movie;
    *(GVal**)(g_feMenu + 0x68) = &g_rootVal;
    hFeMovieLoaded(g_feMenu, nullptr);
}
static void Same();
static std::function<void()> g_each; // Called in every pass
static void Pass(int n = 1) // The game's frames, and beside them the mod's main loop (coop.cpp)
{
    static DWORD s_described = 0;
    static long s_ver = -1;
    for (int i = 0; i < n; i++)
    {
        g_now += 16;
        Frame();
        hFeTick(g_feMenu, nullptr, 0.016f);
        if (g_live && !g_leaks++) Bad("%d movie values were not freed", g_live);
        MpHandle();
        if (cooplobby::g_ver != s_ver || (g_menuPage >= MP_PAGE && g_now - s_described >= 100))
        {
            s_ver = cooplobby::g_ver;
            s_described = g_now;
            MpDescribe();
        }
        while (g_menuTail != g_menuHead) g_menuTail++;
        if (g_each) g_each();
    }
}
static Obj* RowNow(int r)
{
    return r < (int)g_provider.size() ? g_provider[r] : nullptr;
}
static std::string NameNow(int r)
{
    return r < (int)g_buttons.size() ? g_buttons[r]->m["label"].s : "";
}
static std::string ValueNow(int r)
{
    Obj* o = RowNow(r);
    return o && o->m.count("_c") && o->m["_c"].o ? o->m["_c"].o->m["label"].s : "";
}
static int Row(const std::string& name)
{
    for (size_t i = 0; i < g_buttons.size(); i++)
        if (NameNow((int)i).find(name) == 0) return (int)i;
    Bad("no row \"%s\"", name.c_str());
    return -1;
}
static void Press(const std::string& name) // Enter on a row
{
    const int r = Row(name);
    if (r < 0) return;
    Select(r);
    Obj* o = g_provider[r];
    if (Is(o, "MenuItemExpandable"))
    {
        if (!g_playing) Go(o->m["page"].o, 0);
    }
    else if (Is(o, "MenuItemOptionInputMapper"))
    {
        Obj* c = o->m["_c"].o;
        c->m["selected"] = Bool(!c->m["selected"].n);
        g_acceptSounds++;
    }
    else if (Is(o, "MenuItemOptionOptionStepper"))
        Put(o, "selectedIndex", Num(((int)o->m["selectedIndex"].n + 1) % (int)o->m["items"].o->list.size()));
    else if (Is(o, "MenuItemOptionCheckBox"))
        Put(o, "selected", Bool(!o->m["_on"].n));
}
static void Type(const char* t)
{
    for (; *t; t++)
    {
        const WPARAM k = (WPARAM)(*t == '-' ? VK_OEM_MINUS : *t);
        CHECK(hWndProc(nullptr, WM_KEYDOWN, k, 1) == 0, "the menu got the key %c", *t);
        Pass();
    }
}
static LRESULT __stdcall MenusKey(HWND, UINT, WPARAM, LPARAM)
{
    return 77;
}
static void Same() // Checks that the open page shows what it is meant to show
{
    const int p = g_menuPage == MP_PAGE_HOST ? 0 : g_menuPage == MP_PAGE_JOIN ? 1 : -1;
    if (p < 0 || g_playing) return;
    const MpPageSpec& s = g_mpPages[p];
    CHECK((int)g_provider.size() == s.n, "page %d has %zu rows, not %d", p, g_provider.size(), s.n);
    CHECK(g_cur->m["title"].s == s.title, "its title is %s, not %s", g_cur->m["title"].s.c_str(), s.title);
    for (int r = 0; r < s.n && r < (int)g_buttons.size(); r++)
    {
        const MpRowSpec& w = s.rows[r];
        const std::string v = w.kind == MP_STEPPER ? g_mpOpts[w.set].label[w.sel]
                              : w.kind == MP_CHECK ? w.sel ? "On" : "Off"
                              : w.kind == MP_TEXT  ? ""
                                                   : w.value;
        CHECK(NameNow(r) == w.text && ValueNow(r) == v, "row %d shows \"%s\" \"%s\", not \"%s\" \"%s\"", r,
            NameNow(r).c_str(), ValueNow(r).c_str(), w.text, v.c_str());
        const std::string d =
            w.kind == MP_STEPPER && g_mpOpts[w.set].desc[w.sel][0] ? g_mpOpts[w.set].desc[w.sel] : w.desc;
        CHECK(RowNow(r)->m["description"].s == d, "row %d says \"%s\", not \"%s\"", r,
            RowNow(r)->m["description"].s.c_str(), d.c_str());
    }
    if (g_sel < (int)g_provider.size())
        CHECK(g_line == g_provider[g_sel]->m["description"].s, "the line under the menu is \"%s\"", g_line.c_str());
}
// Puts this player into a lobby, as RoomPump would.
static void Lobby(bool host, int members, const char* friendName = "Robin")
{
    using namespace cooplobby;
    const bool was = g_st == St::In && g_room.host == host;
    memset(&g_room, 0, sizeof(g_room));
    g_room.phase = coopcloud::PH_ROOM;
    g_room.host = host;
    strcpy_s(g_room.code, "7VE4Y7");
    g_room.partner = members > 1 ? coopcloud::PA_LINKED : coopcloud::PA_NONE;
    sprintf_s(g_hostBuild, "r%u", (unsigned)COOP_BUILD);
    if (!was)
    {
        g_meReady = false;
        strcpy_s(g_mode, "new");
        g_diff = 1;
        g_copiedAt = 0;
    }
    g_st = St::In;
    g_ownerId = 1;
    g_members.clear();
    Member me = {}, him = {};
    me.id = host ? 1 : 2;
    me.me = true;
    me.owner = host;
    me.ready = g_meReady;
    me.save = 1;
    strcpy_s(me.name, "Alex");
    strcpy_s(me.mic, "ok");
    him.id = host ? 2 : 1;
    him.owner = !host;
    him.save = 1;
    strncpy_s(him.name, friendName, _TRUNCATE);
    strcpy_s(him.mic, "ok");
    if (host)
    {
        g_members.push_back(me);
        if (members > 1) g_members.push_back(him);
    }
    else
    {
        g_members.push_back(him);
        g_members.push_back(me);
    }
    InterlockedIncrement(&g_ver);
}
static void NoLobby(cooplobby::St st = cooplobby::St::None, const char* err = "")
{
    using namespace cooplobby;
    g_st = st;
    strcpy_s(g_err, err);
    memset(&g_room, 0, sizeof(g_room));
    g_members.clear();
    g_ownerId = 0;
    InterlockedIncrement(&g_ver);
}

static void Play()
{
    using namespace cooplobby;
    // The Multiplayer item and its pages.
    CHECK(g_mpInjectStep == 1, "the MULTIPLAYER item: step %ld", g_mpInjectStep);
    Pass(5);
    CHECK(NameNow(1) == "Multiplayer", "the second item is %s", NameNow(1).c_str());
    CHECK(hWndProc(nullptr, WM_KEYDOWN, 'A', 1) == 77, "a key was taken outside of the prompt");
    // The microphone's key counts once for each press, and the game gets it too. It is M unless coop.ini names another.
    {
        using namespace coopvoice;
        const long h = g_keyHits;
        CHECK(hWndProc(nullptr, WM_KEYDOWN, 'M', 1) == 77 && hWndProc(nullptr, WM_KEYDOWN, 'M', 1 | 1 << 30) == 77 &&
                  g_keyHits == h + 1,
            "the microphone's key: %ld", g_keyHits - h);
        for (auto& k : {std::pair<const char*, int>("v", 'V'), {"F8", VK_F8}, {"f12", VK_F12}, {"F", 'F'}, {"7", '7'},
                 {"none", 0}, {"0", 0}})
            CHECK(SetKey(k.first) && g_key == k.second, "voice_key = %s is %d", k.first, g_key);
        for (const char* k : {"F13", "F0", "MM", "", "-", "Tab", "F1x9999999"})
        {
            SetKey("M");
            CHECK(!SetKey(k) && g_key == 'M' && !strcmp(g_keyName, "M"), "voice_key = %s was taken: %d", k, g_key);
        }
        SetKey("none");
        CHECK(hWndProc(nullptr, WM_KEYDOWN, 'M', 1) == 77 && g_keyHits == h + 1, "no key: %ld", g_keyHits - h);
        SetKey("M");
    }
    Press("Multiplayer");
    Pass(60);
    CHECK(g_menuPage == MP_PAGE && NameNow(0) == "Host game" && NameNow(1) == "Join game", "MULTIPLAYER has %s, %s",
        NameNow(0).c_str(), NameNow(1).c_str());
    // Below them is a switch: whether the enemies hear the voice chat. It is on until the player turns it off.
    for (const bool on : {false, true})
    {
        const bool was = coopvoice::g_hear && g_hear && ValueNow(Row("Enemies hear voices")) == "On";
        Press("Enemies hear voices");
        Pass(10);
        CHECK(was == !on && coopvoice::g_hear == on && g_hear == on && g_myHear == on &&
                  ValueNow(Row("Enemies hear voices")) == (on ? "On" : "Off"),
            "the enemies' switch: %d, it shows %s", coopvoice::g_hear, ValueNow(Row("Enemies hear voices")).c_str());
    }
    // Host game opens a lobby by itself. There is no server here, so that fails, and "Open a lobby" tries again.
    Press("Host game");
    Pass(2);
    CHECK(g_st == St::Creating, "Host game opened no lobby");
    Pass(60);
    Same();
    CHECK(NameNow(0) == "Opening your lobby...", "it shows %s", NameNow(0).c_str());
    NoLobby(St::Failed, "Could not reach the co-op server. Check your internet connection.");
    Pass(20);
    Same();
    CHECK(g_sel == 0, "the cursor is on row %d", g_sel);
    coopcloud::LeaveRoom();
    Press("Open a lobby");
    Pass(10);
    CHECK(g_st == St::Creating, "Open a lobby did nothing");
    Same();
    // A page that could not be filled is filled a moment later.
    g_noPage = 2;
    NoLobby(St::Failed, "The co-op server is busy.");
    Pass(60);
    Same();
    CHECK(!g_noPage && g_mpApplyFails == 2 && g_mpApplyStep == 1, "after %ld failures the page is at step %ld",
        g_mpApplyFails, g_mpApplyStep);
    g_mpApplyFails = 0;
    // The lobby: the missions come by themselves, and the code can be copied.
    Lobby(true, 1);
    InterlockedExchange(&g_mpWantMissions, 1);
    Pass(20);
    Same();
    CHECK(ValueNow(Row("Lobby code")) == "7VE-4Y7" && g_mpMissionN == 5, "the code is %s, %d missions",
        ValueNow(0).c_str(), g_mpMissionN);
    CHECK(g_mpOpts[SET_CAMPAIGN].n == (g_msHooked ? 20 : 7), "%d choices for the campaign", g_mpOpts[SET_CAMPAIGN].n);
    g_clip.clear();
    Press("Lobby code");
    Pass(10);
    Same();
    CHECK(g_clip == "7VE-4Y7" && ValueNow(0).find("(copied)") != std::string::npos, "copied: \"%s\", it shows %s",
        g_clip.c_str(), ValueNow(0).c_str());
    CHECK(!RowNow(0)->m["_c"].o->m["selected"].n, "the button stays pressed");
    g_clipBusy = true;
    Press("Lobby code");
    Pass(10);
    Same();
    CHECK(g_clip == "7VE-4Y7" && ValueNow(0).find("(not copied)") != std::string::npos, "a busy clipboard: it shows %s",
        ValueNow(0).c_str());
    g_clipBusy = false;
    // The partner comes, talks and gets ready. All of it is written in place: without a sound, and the cursor stays
    // where it is.
    Press("Campaign");
    Pass(10);
    const int row = g_sel, shows = g_shows, sounds = g_selectSounds;
    const long builds = g_mpBuilds;
    Lobby(true, 2);
    Pass(10);
    Same();
    for (int i = 0; i < 30; i++)
    {
        g_mpPartnerTalkMs = i & 1 ? g_now : 0;
        Pass(8);
        Same();
    }
    g_members[1].ready = true;
    InterlockedIncrement(&g_ver);
    Pass(10);
    Same();
    CHECK(ValueNow(Row("Robin")) == "Ready", "the friend is %s", ValueNow(2).c_str());
    CHECK(g_sel == row && g_shows == shows && g_selectSounds == sounds && g_mpBuilds == builds,
        "a friend who comes moves the menu (row %d, %d shows, %d sounds, %ld builds)", g_sel, g_shows - shows,
        g_selectSounds - sounds, g_mpBuilds - builds);
    // Stepping fast, at every pace: the option never goes back by itself.
    for (int gap = 1; gap < 12; gap++)
    {
        const int c = Row("Campaign");
        int last = (int)RowNow(c)->m["selectedIndex"].n;
        bool back = false;
        g_each = [&] {
            const int k = (int)RowNow(c)->m["selectedIndex"].n;
            if (k != last)
            {
                back = true;
                last = k;
            }
        };
        for (int i = 0; i < 9; i++)
        {
            Press("Campaign");
            last = (int)RowNow(c)->m["selectedIndex"].n;
            Pass(gap);
        }
        Pass(30);
        g_each = nullptr;
        CHECK(!back, "with %d frames between the presses the campaign's option jumped back", gap);
        Same();
        CHECK(MpCampSel() == last, "the lobby has choice %d, the menu shows %d", MpCampSel(), last);
    }
    while (ValueNow(Row("Campaign")).find("Mission 2") != 0 && !g_bad)
    {
        Press("Campaign");
        Pass(10);
    }
    CHECK(!strcmp(g_mode, g_msHooked ? "ms:2" : "cp:MSSV02|Mission 2"), "the choice is %s", g_mode);
    Press("Difficulty");
    Pass(10);
    CHECK(g_diff == 2, "the difficulty is %d", g_diff);
    Same();
    Press("Microphone");
    Pass(10);
    CHECK(!coopvoice::MicOn() && ValueNow(Row("Microphone")) == "Off", "the microphone is %s",
        ValueNow(Row("Microphone")).c_str());
    Same();
    Press("Microphone");
    Pass(10);
    CHECK(coopvoice::MicOn(), "it doesn't come on again");
    Press("Ready");
    Pass(10);
    CHECK(g_meReady && ValueNow(Row("Ready")) == "On", "ready: %d, it shows %s", g_meReady,
        ValueNow(Row("Ready")).c_str());
    g_members[0].ready = true;
    Pass(10);
    Same();
    // In a lobby the ways to start a game alone are off in the main menu. The start from the lobby goes through the
    // game's own functions.
    InterlockedExchange(&g_mpLockWant, CAMP_OFF);
    Pass(3);
    CHECK(!g_items[3]->m["enabled"].n && !g_items[4]->m["enabled"].n && g_mpHasSave == 1, "Start Game stays on");
    for (int id = 3; id < 6; id++)
        CHECK(g_items[id]->m["description"].s == MP_WHY_OFF, "item %d doesn't say why it is off: %s", id,
            g_items[id]->m["description"].s.c_str());
    g_items[4]->m["enabled"] = Bool(true);
    Pass(60);
    CHECK(!g_items[4]->m["enabled"].n && g_items[4]->m["description"].s == MP_WHY_OFF,
        "the game has switched Continue Game on, and it stays on"); // The game does so when the options are saved
    InterlockedExchange(&g_mpLockWant, CAMP_FREE);
    Pass(3);
    CHECK(
        g_items[3]->m["enabled"].n && g_items[4]->m["enabled"].n && g_items[5]->m["enabled"].n, "Start Game stays off");
    CHECK(g_items[3]->m["description"].s == "What Start Game does." &&
              g_items[5]->m["description"].s == "What Load Game does.",
        "their own lines: %s", g_items[3]->m["description"].s.c_str());
    for (int now = 0; now < 3; now++)
    {
        // First without a saved game, then with one written in the lobby's last half second, then with one written
        // earlier.
        g_items[5]->m["enabled"] = Bool(false);
        InterlockedExchange(&g_mpLockWant, CAMP_OFF);
        Pass(3);
        if (now) g_items[5]->m["enabled"] = Bool(true);
        if (now == 2)
        {
            Pass(60);
            CHECK(!g_items[5]->m["enabled"].n, "Load Game stays on in the lobby");
        }
        InterlockedExchange(&g_mpLockWant, CAMP_FREE);
        Pass(3);
        CHECK(!!g_items[5]->m["enabled"].n == (now > 0), "Load Game is %s after the lobby (%d)",
            now ? "off, and the game had switched it on," : "on without a saved game", now);
    }
    for (int want : {(int)CAMP_OFF, (int)CAMP_FREE})
    { // The menu can't be reached for a while
        g_items[5]->m["enabled"] = Bool(want == CAMP_OFF);
        g_rootO->m.erase("menu");
        InterlockedExchange(&g_mpLockWant, want);
        Pass(30);
        g_rootO->m["menu"] = Ref(g_menuO);
        Pass(3);
        CHECK(!!g_items[3]->m["enabled"].n == (want == CAMP_FREE),
            "Start Game is %s, and the menu couldn't be reached at first",
            want == CAMP_FREE ? "still off" : "on in a lobby");
    }
    g_items[5]->m["enabled"] = Bool(true);
    strcpy_s(g_mpLaunchCp, "MSSV02");
    InterlockedExchange(&g_mpLaunch, 3);
    Pass(2);
    CHECK(g_started == "checkpoint MSSV02", "started: %s", g_started.c_str());
    g_mpLaunchDiff = 3;
    InterlockedExchange(&g_mpLaunch, 1);
    Pass(2);
    CHECK(g_started == (g_msHooked ? "difficulty 3, level Production\\BSP_Torrens" : "difficulty 3, new game"),
        "a new game started: %s", g_started.c_str()); // It starts as Mission 1, without the brightness screen
    for (int m : {5, 9, 19, 1, 20})
    {
        // A mission from its start (missions.h): the level has the name that the game uses. A mission that doesn't
        // exist starts nothing.
        const long done = g_mpLaunched, failed = g_mpLaunchFaults;
        const bool good = g_msHooked && m > 0 && m < 20;
        g_started.clear();
        g_mpLaunchMs = m;
        InterlockedExchange(&g_mpLaunch, 4);
        Pass(2);
        const std::string want = !good
                                     ? "difficulty 3"
                                     : std::string("difficulty 3, level Production\\") + (m == 5      ? "SCI_Hub"
                                                                                             : m == 9 ? "BSP_LV426_Pt01"
                                                                                                      : "BSP_Torrens");
        CHECK(g_started == want && g_mpLaunched == done + good && g_mpLaunchFaults == failed + !good &&
                  g_msWant == (good && m > 1 ? m : 0),
            "Mission %d started: %s", m, g_started.c_str());
    }
    g_mpLaunchFaults = 0;
    InterlockedExchange(&g_mpLaunch, 2);
    Pass(2);
    CHECK(g_started == "continue" && !g_msWant, "after Continue Mission %ld is still wanted", g_msWant);
    // Leave goes back from the page, once.
    Press("Leave lobby");
    Pass(120);
    CHECK(g_st == St::None && g_menuPage == MP_PAGE, "Leave: state %d, page %d", (int)g_st, g_menuPage - MP_PAGE);
    CHECK(!g_mpBack, "it still wants to go back");
    // Join game: the prompt for a code.
    Press("Join game");
    Pass(60);
    Same();
    CHECK(g_mpPrompt && g_sel == 0 && ValueNow(0) == "_ _ _ - _ _ _", "the prompt: %d, row %d, %s", g_mpPrompt, g_sel,
        ValueNow(0).c_str());
    for (int k : {VK_RETURN, VK_ESCAPE, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_TAB})
        CHECK(hWndProc(nullptr, WM_KEYDOWN, k, 1) == 77, "the menu didn't get the key %d", k);
    CHECK(hWndProc(nullptr, WM_KEYUP, 'A', 1) == 77, "a key's release was taken");
    {
        const long h = coopvoice::g_keyHits;
        Type("M");
        Pass(4);
        CHECK(!strcmp(g_mpTyped, "M") && coopvoice::g_keyHits == h, "M in the prompt: %s, %ld", g_mpTyped,
            coopvoice::g_keyHits - h);
        hWndProc(nullptr, WM_KEYDOWN, VK_BACK, 1);
        Pass(4);
    }
    Type("7VE-4");
    Pass(10);
    Same();
    CHECK(ValueNow(0) == "7 V E - 4 _ _" && g_sel == 0, "typed: %s, row %d", ValueNow(0).c_str(), g_sel);
    Type("O");
    Pass(10);
    CHECK(NameNow(3).find("Codes have no") == 0 && ValueNow(0) == "7 V E - 4 _ _", "an O: %s, %s", NameNow(3).c_str(),
        ValueNow(0).c_str());
    Same();
    hWndProc(nullptr, WM_KEYDOWN, VK_BACK, 1);
    Type("4Y");
    Pass(10);
    CHECK(ValueNow(0) == "7 V E - 4 Y _", "typed: %s", ValueNow(0).c_str());
    Press("Join");
    Pass(10);
    CHECK(g_st == St::None && NameNow(3).find("The code is not") == 0, "half a code: %s", NameNow(3).c_str());
    hWndProc(nullptr, WM_KEYDOWN, VK_NUMPAD7, 1);
    Pass(10);
    Same();
    CHECK(ValueNow(0) == "7 V E - 4 Y 7" && g_sel == 2, "typed: %s, row %d", ValueNow(0).c_str(), g_sel);
    Type("ABC");
    hWndProc(nullptr, WM_KEYDOWN, 'Z', 1 << 30);
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "7VE4Y7") && NameNow(3).find("The code is complete") == 0, "more than six: %s, %s",
        g_mpTyped, NameNow(3).c_str());
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(10);
    CHECK(!g_mpTyped[0], "Delete leaves %s", g_mpTyped);
    for (const char* c = "gh7"; *c; c++)
        CHECK(hWndProc(nullptr, WM_KEYDOWN, VK_PACKET, 1) == 0 && hWndProc(nullptr, WM_CHAR, *c, 1) == 0,
            "the menu got %c from an on-screen keyboard", *c);
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "GH7"), "an on-screen keyboard: %s", g_mpTyped);
    hWndProc(nullptr, WM_KEYDOWN, 'K', 1);
    hWndProc(nullptr, WM_CHAR, 'k', 1);
    hWndProc(nullptr, WM_CHAR, 'k', 1 | 1 << 30);
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "GH7K"), "a key and its character: %s", g_mpTyped);
    CHECK(hWndProc(nullptr, WM_KEYDOWN, VK_OEM_1, 1) == 77 && hWndProc(nullptr, WM_CHAR, 0xE9, 1) == 0,
        "a key that is no letter");
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "GH7K"), "typed: %s", g_mpTyped);
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(4);
    for (int sc : {0x1E, 0x30, 0x2E, 0x1C})
        CHECK(hWndProc(nullptr, WM_KEYDOWN, VK_PROCESSKEY, 1 | sc << 16) == 0, "the menu got an input method's key %X",
            sc); // The keys A, B, C and Enter. The letters come a second time, as characters.
    for (const char* c = "abc"; *c; c++) hWndProc(nullptr, WM_CHAR, *c, 1);
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "ABC"), "an input method: %s", g_mpTyped);
    g_french = true;
    hWndProc(nullptr, WM_KEYDOWN, '6', 1);
    hWndProc(nullptr, WM_CHAR, '-', 1);
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "ABC"), "a French hyphen: %s", g_mpTyped);
    g_shift = true;
    hWndProc(nullptr, WM_KEYDOWN, '6', 1);
    g_shift = false;
    hWndProc(nullptr, WM_KEYDOWN, VK_NUMPAD6, 1);
    hWndProc(nullptr, WM_KEYDOWN, '7', 1);
    g_french = false;
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "ABC667"), "a French 6: %s", g_mpTyped);
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(4);
    g_num = true;
    for (int sc : {0x47, 0x4A, 0x50, 0x53}) hWndProc(nullptr, WM_KEYDOWN, VK_PROCESSKEY, 1 | sc << 16);
    g_num = false;
    hWndProc(nullptr, WM_KEYDOWN, VK_PROCESSKEY, 1 | 0x48 << 16);
    Pass(4); // Those were 7, -, 2 and . on the number pad with an input method, and the up arrow
    CHECK(!strcmp(g_mpTyped, "72"), "the number pad with an input method: %s", g_mpTyped);
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(4);
    // Pasting: a message with a code in it, one without, and a clipboard that another program holds.
    g_ctrl = true;
    g_clip = "hey, it's abc-dfg :)";
    hWndProc(nullptr, WM_KEYDOWN, 'V', 1);
    hWndProc(nullptr, WM_KEYDOWN, 'C', 1);
    g_ctrl = false;
    Pass(10);
    Same();
    CHECK(ValueNow(0) == "A B C - D F G" && g_sel == 2, "pasted: %s, row %d", ValueNow(0).c_str(), g_sel);
    for (auto& c : {std::pair<const char*, const char*>("Pre-set, then ABC-DFG", "ABCDFG"), {"code GHJKMN", "GHJKMN"},
             {" ghjkmn\r\n", "GHJKMN"}, {"its ghj-kmn", "GHJKMN"}, {"https://x.y/abc-defg MNP-QRS", "MNPQRS"},
             {"ABC-DFG-HJK PQR-STU", "ABCDFG"}})
    {
        g_clip = c.first;
        Press("Paste code");
        Pass(4);
        CHECK(!strcmp(g_mpTyped, c.second), "pasted \"%s\": %s", c.first, g_mpTyped);
        hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
        Pass(4);
    }
    for (const char* c : {"come over", "abcdef and more", "ABC-DEFG", "ABCDEFG", "ABC-DE0", ""})
    {
        g_clip = c;
        Press("Paste code");
        Pass(10);
        CHECK(!g_mpTyped[0] && NameNow(3).find("There is no code") == 0, "\"%s\" has the code %s: %s", c, g_mpTyped,
            NameNow(3).c_str());
    }
    g_clip = "ABC-DFG";
    Press("Paste code");
    Pass(4);
    g_clip = "nothing here";
    Press("Paste code");
    Pass(10);
    CHECK(NameNow(3).find("There is no") == 0 && !strcmp(g_mpTyped, "ABCDFG"), "pasted: %s, %s", NameNow(3).c_str(),
        g_mpTyped);
    g_clipBusy = true;
    Press("Paste code");
    Pass(10);
    CHECK(NameNow(3).find("The clipboard can") == 0, "a busy clipboard: %s", NameNow(3).c_str());
    g_clipBusy = false;
    g_clip = "7VE-4Y7";
    g_shift = true;
    hWndProc(nullptr, WM_KEYDOWN, VK_INSERT, 1);
    g_shift = false;
    Pass(10);
    CHECK(!strcmp(g_mpTyped, "7VE4Y7"), "pasted: %s", g_mpTyped);
    // Join and Cancel, then Join again, and it fails: the code is still there, and the message goes away with the next
    // key.
    Press("Join");
    Pass(10);
    CHECK(g_st == St::Joining && NameNow(0) == "Joining lobby 7VE-4Y7...", "joining: %s", NameNow(0).c_str());
    Same();
    CHECK(hWndProc(nullptr, WM_KEYDOWN, 'A', 1) == 77, "a key was taken while joining");
    Press("Cancel");
    Pass(10);
    CHECK(g_st == St::None && g_menuPage == MP_PAGE_JOIN && g_mpPrompt, "Cancel: %d", (int)g_st);
    Same();
    Press("Join");
    Pass(5);
    NoLobby(St::Failed, "There is no lobby with that code. Check it with your friend.");
    Pass(10);
    Same();
    CHECK(NameNow(3).find("There is no lobby") == 0 && ValueNow(0) == "7 V E - 4 Y 7", "a wrong code: %s, %s",
        NameNow(3).c_str(), ValueNow(0).c_str());
    hWndProc(nullptr, WM_KEYDOWN, VK_BACK, 1);
    Pass(10);
    CHECK(g_st == St::None && !strcmp(g_mpTyped, "7VE4Y"), "after a key: %d, %s", (int)g_st, g_mpTyped);
    Type("7A");
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "7VE4Y7"), "changed, and a letter too many: %s", g_mpTyped);
    Press("Join");
    Pass(5);
    NoLobby(St::Failed, "There is no lobby with that code. Check it with your friend.");
    Pass(10);
    Same();
    Type("K");
    Pass(4);
    Same();
    CHECK(g_st == St::None && ValueNow(0) == "K _ _ - _ _ _" && NameNow(3) != "There is no lobby with that code.",
        "a new code after a wrong one: %d, %s", (int)g_st, ValueNow(0).c_str());
    Type("MNPQR");
    Pass(4);
    CHECK(!strcmp(g_mpTyped, "KMNPQR") && g_sel == 2 && NameNow(3) == "Press Enter to join.",
        "the new code: %s, row %d, %s", g_mpTyped, g_sel, NameNow(3).c_str());
    // In the lobby: it is shown on the same page, and the code is forgotten. Leave shows the prompt again.
    Lobby(false, 2);
    Pass(10);
    Same();
    CHECK(g_cur->m["title"].s == "Lobby 7VE-4Y7" && g_sel == 0 && !g_mpPrompt && !g_mpTyped[0], "in: %s, row %d",
        g_cur->m["title"].s.c_str(), g_sel);
    Press("Ready");
    Pass(10);
    CHECK(g_meReady, "a guest can't get ready");
    Press("Leave lobby");
    Pass(20);
    Same();
    CHECK(g_st == St::None && g_menuPage == MP_PAGE_JOIN && g_mpPrompt && ValueNow(0) == "_ _ _ - _ _ _",
        "after Leave: %d, %s", (int)g_st, ValueNow(0).c_str());
    // This player's own lobby is open: the prompt is there all the same, and the code of the own lobby is refused.
    Lobby(true, 1);
    Pass(10);
    Same();
    CHECK(g_mpPrompt && NameNow(3).find("Your own lobby") == 0, "with a lobby open: %s", NameNow(3).c_str());
    Type("7VE4Y7");
    Press("Join");
    Pass(10);
    CHECK(g_st == St::In && NameNow(3).find("That is your own") == 0, "the own code: %s", NameNow(3).c_str());
    Type("ABCDEF");
    CHECK(!strcmp(g_mpTyped, "ABCDEF"), "a new code after the own one: %s", g_mpTyped);
    Press("Join");
    Pass(10);
    CHECK(g_st == St::Joining, "another one's code: %d", (int)g_st);
    Leave();
    Pass(5);
    // The host closes the lobby while this player is on another page: the Join page says so.
    Lobby(false, 2);
    Pass(4);
    Back();
    Pass(60);
    NoLobby(St::Failed, "The host closed the lobby.");
    Pass(10);
    Press("Join game");
    Pass(60);
    Same();
    CHECK(g_mpPrompt && NameNow(3) == "The host closed the lobby.", "closed meanwhile: %s", NameNow(3).c_str());
    Type("A");
    Pass(4);
    CHECK(g_st == St::None && ValueNow(0) == "A _ _ - _ _ _", "after a letter: %s", ValueNow(0).c_str());
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(4);
    // After a level the front end comes back with a new movie, and the pages are put into that one, too.
    g_missions = 0;
    NewMovie();
    InterlockedExchange(&g_mpWantMissions, 1);
    Pass(5);
    CHECK(g_mpMissionN == 5 && !g_mpMissionsMovie, "no missions yet: %d", g_mpMissionN);
    g_missions = 6;
    InterlockedExchange(&g_mpWantMissions, 1);
    Pass(5);
    CHECK(g_mpMissionN == 6 && g_mpMissionsMovie, "the missions: %d", g_mpMissionN);
    NewMovie();
    CHECK(g_mpInjectStep == 1 && !g_menuPage, "the second movie: step %ld", g_mpInjectStep);
    Pass(5);
    CHECK(!g_mpPrompt, "the prompt has the keyboard in the main menu");
    Lobby(true, 2);
    Press("Multiplayer");
    Pass(60);
    Press("Host game");
    Pass(60);
    Same();
    CHECK(g_st == St::In && ValueNow(0) == "7VE-4Y7", "the lobby in the second movie: %s", ValueNow(0).c_str());
    const long had = g_mpInjected;
    hFeMovieLoaded(g_feMenu, nullptr);
    CHECK(g_mpInjectStep == 2 && g_mpInjected == had && g_live == 0, "the same movie again: step %ld", g_mpInjectStep);
    NewMovie(true);
    CHECK(g_mpInjectStep == 1, "a new movie where the old one was: step %ld", g_mpInjectStep);
    Pass(5);
    Press("Multiplayer");
    Pass(60);
    Press("Host game");
    Pass(60);
    Same();
    CHECK(ValueNow(0) == "7VE-4Y7", "the lobby in the third movie: %s", ValueNow(0).c_str());
    // Join game while the partner is in this player's own lobby, and then without a lobby: the last one is offered.
    Back();
    Pass(60);
    Press("Join game");
    Pass(60);
    Same();
    CHECK(NameNow(3).find("Robin is in your lobby") == 0, "a friend in the own lobby: %s", NameNow(3).c_str());
    NoLobby();
    strcpy_s(g_lastCode, "MMMWWW");
    InterlockedIncrement(&g_ver);
    Pass(10);
    Same();
    CHECK(NameNow(3) == "Back to lobby MMM-WWW" && NameNow(4).find("Type your friend's code") == 0,
        "the last lobby: %s, %s", NameNow(3).c_str(), NameNow(4).c_str());
    Press("Back to lobby");
    Pass(5);
    CHECK(g_st == St::Joining && !strcmp(g_joiningName, "MMM-WWW"), "back to it: %d, %s", (int)g_st, g_joiningName);
    Leave();
    g_lastCode[0] = 0;
    Pass(5);
    CHECK(!g_mpApplyFails, "%ld page(s) could not be built (step %ld)", g_mpApplyFails, g_mpApplyStep);
    CHECK(!g_mpCuts, "a text doesn't fit: %s", g_mpCutLast);
    printf("%ld pages built, %ld rows written in place, %ld polls\n", g_mpBuilds, g_mpWrites, g_mpPolls);
}

// ---- every page there is ----
static void PrintPage(const char* what) // Prints the open page as one line of JSON
{
    const auto js = [](const std::string& s) {
        std::string o = "\"";
        for (char c : s)
        {
            if (c == '"' || c == '\\') o += '\\';
            o += c;
        }
        return o + "\"";
    };
    Pass(14);
    Same();
    printf("{\"what\":%s,\"title\":%s,\"cursor\":%d,\"line\":%s,\"cut\":%s,\"rows\":[", js(what).c_str(),
        js(g_cur->m["title"].s).c_str(), g_sel, js(g_line).c_str(), js(g_mpCuts ? g_mpCutLast : "").c_str());
    g_mpCuts = 0;
    g_mpCutLast[0] = 0;
    for (size_t i = 0; i < g_buttons.size(); i++)
    {
        Obj* o = g_provider[i];
        const std::string k = o->cls.substr(o->cls.rfind('.') + 1);
        printf("%s{\"kind\":%s,\"text\":%s,\"value\":%s,\"desc\":%s}", i ? "," : "", js(k).c_str(),
            js(NameNow((int)i)).c_str(), js(ValueNow((int)i)).c_str(), js(o->m["description"].s).c_str());
    }
    printf("]}\n");
}
static void Pages(const char* texts)
{
    using namespace cooplobby;
    const char* const wide = "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW";
    char t[300];
    InterlockedExchange(&g_mpLockWant, CAMP_OFF);
    Pass(3);
    Select(0);
    PrintPage("The main menu, in a lobby");
    InterlockedExchange(&g_mpLockWant, CAMP_FREE);
    Pass(3);
    Select(1);
    PrintPage("The main menu: the Multiplayer item");
    Press("Multiplayer");
    Pass(60);
    PrintPage("Multiplayer");
    for (const char* what : {"Multiplayer: the enemies don't hear", "Multiplayer: the enemies hear"})
    {
        Press("Enemies hear voices");
        PrintPage(what);
    }
    Press("Host game");
    Pass(2);
    coopcloud::LeaveRoom();
    Pass(60);
    PrintPage("Host: opening");
    std::vector<std::string> errs, troubles;
    {
        FILE* f = nullptr;
        char l[500];
        if (fopen_s(&f, texts, "rb") || !f)
        {
            Bad("no file %s", texts);
            return;
        }
        while (fgets(l, sizeof(l), f))
        {
            l[strcspn(l, "\r\n")] = 0;
            if (!strncmp(l, "err ", 4))
                errs.push_back(l + 4);
            else if (!strncmp(l, "trouble ", 8))
                troubles.push_back(l + 8);
        }
        fclose(f);
    }
    for (auto& e : errs)
    {
        NoLobby(St::Failed, e.c_str());
        PrintPage(("Host: failed: " + e).c_str());
    }
    g_missions = 18;
    Lobby(true, 1);
    InterlockedExchange(&g_mpWantMissions, 1);
    Pass(10);
    PrintPage("Host: the lobby, alone");
    g_copiedAt = g_now;
    g_copied = false;
    PrintPage("Host: not copied");
    g_copied = true;
    PrintPage("Host: copied");
    g_copiedAt = 0;
    g_room.partner = coopcloud::PA_CONNECTING;
    PrintPage("Host: the friend is connecting");
    for (const wchar_t* dev :
        {L"", L"Microphone (Yeti Classic)", L"\u041C\u0438\u043A\u0440\u043E\u0444\u043E\u043D (Yeti Classic)",
            L"\u9EA6\u514B\u98CE",
            L"\u041C\u0438\u043A\u0440\u043E\u0444\u043E\u043D WWWWWWWWWW <2- WWWWWWWWWWWWWWWWWWWW & WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW>"})
        for (int m = 0; m < 6; m++)
        {
            coopvoice::SetMicName(dev);
            coopvoice::g_mic = m;
            sprintf_s(t, "Host: alone, the microphone (%.10s): %s", coopvoice::MicName(), coopvoice::MicCode());
            strcpy_s(g_members[0].mic, coopvoice::MicCode());
            Select(Row("Microphone"));
            PrintPage(t);
        }
    coopvoice::SetKey("F12");
    for (int m = 0; m < 2; m++)
    {
        coopvoice::g_mic = m;
        sprintf_s(t, "Host: alone, the microphone and F12: %s", coopvoice::MicCode());
        PrintPage(t);
    }
    coopvoice::SetKey("none");
    PrintPage("Host: alone, the microphone without a key");
    coopvoice::SetKey("M");
    coopvoice::g_micOn = false;
    strcpy_s(g_members[0].mic, "off");
    PrintPage("Host: alone, the microphone: off");
    coopvoice::g_micOn = true;
    coopvoice::g_mic = 1;
    strcpy_s(g_members[0].mic, "ok");
    for (int i = 0; i < g_mpOpts[SET_CAMPAIGN].n; i++)
    {
        Press("Campaign");
        Pass(10);
        sprintf_s(t, "Host: campaign %d", i);
        PrintPage(t);
    }
    for (int i = 0; i < g_mpOpts[SET_DIFF].n; i++)
    {
        Press("Difficulty");
        Pass(10);
        sprintf_s(t, "Host: difficulty %d", i);
        PrintPage(t);
    }
    for (auto& x : troubles)
    {
        strncpy_s(g_room.trouble, x.c_str(), _TRUNCATE);
        PrintPage(("Host: trouble: " + x).c_str());
    }
    g_room.trouble[0] = 0;
    for (const char* name :
        {"Robin", wide,
            "\xD0\x9A\xD0\xBE\xD0\xBC\xD0\xB0\xD0\xBD\xD0\xB4\xD0\xB0 \xE6\xB5\x8B\xE8\xAF\x95\xE7\x94\xA8\xE6\x88\xB7\xE5\x90\x8D\xE5\xAD\x97\xE5\xBE\x88\xE9\x95\xBF\xE5\xBE\x88\xE9\x95\xBF\xE5\xBE\x88\xE9\x95\xBF"})
        for (int host = 1; host >= 0; host--)
        {
            const char* r = host ? "Host" : "Guest";
            const auto page = [&](const char* w) {
                char b[300];
                sprintf_s(b, "%s, with %.12s: %s", r, name, w);
                PrintPage(b);
            };
            const int o = host ? 1 : 0, me = 1 - o;
            Lobby(host != 0, 2, name);
            g_mySave = 1;
            g_meReady = false;
            strcpy_s(g_mode, "new");
            Pass(4);
            g_mpPartnerTalkMs = g_mpMeTalkMs = g_now + 150;
            page("both here, talking");
            g_mpPartnerTalkMs = g_mpMeTalkMs = 0;
            g_meReady = g_members[me].ready = true;
            page("this one is ready");
            g_members[o].ready = true;
            page("both ready");
            g_members[o].ready = false;
            g_members[o].away = true;
            page("the other lost");
            g_members[o].away = false;
            g_meReady = g_members[me].ready = false;
            strcpy_s(g_mode, "cont");
            page("Continue");
            g_members[o].save = 0;
            page("Continue, the other has no save");
            g_mySave = g_members[me].save = 0;
            page("Continue, no save");
            g_mySave = g_members[me].save = g_members[o].save = 1;
            strcpy_s(g_mode, "cp:MSSV05|Mission 5");
            page("a mission of the saves");
            if (name[1] == 'e')
                for (int m = 2; m <= MS_N; m++)
                {
                    sprintf_s(g_mode, "ms:%d", m);
                    g_diff = m % 5;
                    sprintf_s(t, "Mission %d", m);
                    page(t);
                }
            g_diff = 1;
            g_mpPartnerPlaying = true;
            for (const char* lv : {"BSP_TORRENS", "HAB_AIRPORT", "TECH_HUB", "SCI_HUB"})
                for (int save = 1; save >= 0; save--)
                {
                    strcpy_s(g_mpPartnerLevel, lv);
                    g_mySave = save;
                    sprintf_s(t, "the other in %s, save %d", lv, save);
                    page(t);
                }
            g_mpPartnerPlaying = false;
            g_mySave = 1;
            strcpy_s(g_hostBuild, "9999");
            page("another build");
            sprintf_s(g_hostBuild, "%u", (unsigned)COOP_BUILD);
        }
    NoLobby();
    g_mpWantCreate = 0;
    Pass(4);
    Back();
    Pass(60);
    Press("Join game");
    Pass(60);
    PrintPage("Join: the prompt");
    Type("7VE4");
    PrintPage("Join: half typed");
    Type("O");
    PrintPage("Join: an O");
    g_clip = "no";
    Press("Paste code");
    PrintPage("Join: nothing to paste");
    g_clipBusy = true;
    Press("Paste code");
    PrintPage("Join: a busy clipboard");
    g_clipBusy = false;
    Press("Join");
    PrintPage("Join: half a code");
    hWndProc(nullptr, WM_KEYDOWN, VK_DELETE, 1);
    Pass(6);
    Press("Join");
    PrintPage("Join: no code");
    Type("WWWMMMA");
    PrintPage("Join: a letter too many");
    g_mpNote[0] = 0;
    PrintPage("Join: typed");
    strcpy_s(g_lastCode, "MMMWWW");
    PrintPage("Join: with the last lobby");
    for (auto& e : errs)
    {
        NoLobby(St::Failed, e.c_str());
        PrintPage(("Join: failed: " + e).c_str());
    }
    NoLobby();
    g_st = St::Joining;
    strcpy_s(g_joiningName, "MMM-WWW");
    InterlockedIncrement(&g_ver);
    PrintPage("Join: joining");
    g_mpTyped[0] = 0;
    Lobby(true, 1);
    PrintPage("Join: with an own lobby");
    Lobby(true, 2, wide);
    PrintPage("Join: with an own lobby and a friend in it");
    Lobby(true, 1);
    Type("7VE4Y7");
    Press("Join");
    PrintPage("Join: the own code");
    NoLobby();
    g_mpTyped[0] = g_lastCode[0] = 0;
    g_keysOk = false;
    PrintPage("Join: no keyboard");
    Press("Join");
    PrintPage("Join: no keyboard, no code");
    g_keysOk = true;
    // Steam's lobbies (coop_link = steam in coop.ini).
    cooplink::g_cloud = false;
    g_mpNote[0] = 0;
    InterlockedIncrement(&g_ver);
    PrintPage("Steam, Join: nobody");
    for (const char* n : {"Robin", wide})
    {
        Joinable j = {};
        strncpy_s(j.name, n, _TRUNCATE);
        g_joinable.push_back(j);
    }
    InterlockedIncrement(&g_ver);
    PrintPage("Steam, Join: two friends");
    cooplink::g_cloud = true;
}
int main(int argc, char** argv)
{
    g_console = true; // printf goes to the mod's log. With this, the log's lines are printed here.
    const uint32_t at = (uint32_t)(uintptr_t)GetModuleHandleW(nullptr);
    const auto here = [&](const void* p) { return (uint32_t)(uintptr_t)p - at; };
    static AddrPair t[] = {{RVA_GFX_CREATE_OBJECT, here((void*)&FakeCreate)},
        {RVA_GFX_VALUE_DTOR, here((void*)&FakeDtor)}, {RVA_GFX_THREAD_ID, here((void*)&FakeThread)},
        {RVA_GFX_HEAP_ASSIGN, here((void*)&FakeHeap)}, {RVA_UI_MANAGER, here(&g_uiPtr)},
        {0x12F0C88, here(&g_game.mainP)}, {RVA_LEVEL_TABLE, here(&g_game.tableP)},
        {RVA_FE_START_LEVEL, here((void*)&FakeLevel)}, {RVA_FE_UPDATE_MISSIONS, here((void*)&FakeMissions)},
        {RVA_FE_SET_DIFFICULTY, here((void*)&FakeDifficulty)}, {RVA_FE_START_NEW_GAME, here((void*)&FakeNewGame)},
        {RVA_FE_CONTINUE, here((void*)&FakeContinue)}, {RVA_FE_LOAD_CHECKPOINT, here((void*)&FakeCheckpoint)}};
    std::sort(t, t + _countof(t), [](const AddrPair& a, const AddrPair& b) { return a.steam < b.steam; });
    g_addr = t;
    g_addrN = (int)_countof(t);
    InitializeCriticalSection(&g_ui.cs);
    InitializeCriticalSection(&g_mpCs);
    oFeTick = &FakeTick;
    oFeMovieLoaded = &FakeLoaded;
    oEICallback = &FakeCallback;
    oWndProc = &MenusKey;
    g_keysOk = true;
    if (!cooplink::OpenCloud("http://127.0.0.1:9", nullptr))
    {
        puts("no link");
        return 2;
    }
    cooplobby::SetMyName("Alex");
    cooplobby::g_mySave = 1;
    coopvoice::g_mic = coopvoice::MIC_WORKS;
    FakeGame();
    g_msHooked = argc < 2 || strcmp(argv[1], "saves");
    NewMovie();
    if (argc > 2 && !strcmp(argv[1], "pages"))
        Pages(argv[2]);
    else
        Play();
    if (g_addrMissing) Bad("the menu used an address the stand-in doesn't have: 0x%X", (unsigned)g_addrMissing);
    if (argc < 3) printf(g_bad ? "%d thing(s) wrong\n" : "the pages work\n", g_bad);
    fflush(stdout);
    ExitProcess(g_bad ? 1 : 0);
}
