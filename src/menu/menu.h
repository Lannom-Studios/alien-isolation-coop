#pragma once
// The Multiplayer item in the game's main menu, with its two pages, Host game and Join game, and a switch for games
// that this player hosts: whether the enemies hear the voice chat.
//
// The front end is a Scaleform (ActionScript 3) movie, NEWFRONTENDMENU.GFX, which builds its own menu items. After each
// load of the movie this module adds its items to it with the engine's own Scaleform calls. The host gets a lobby code,
// and the friend types or pastes it (lobby.h). Every text is measured against the place it goes to (menu_text.h).
//
// Everything that touches the movie runs on the UI thread. What the pages say and what a press does is decided on the
// main loop's thread.
#include "net/lobby.h"
#include "menu/missions.h"
#include "audio/voice.h"
#include "menu/menu_text.h"

// ---- the hooks ----
// Every call from the movie into the game (ExternalInterface.call, with names such as "fe_on_page_changed") goes
// through one dispatcher, ExternalInterface::Callback (VA 0x83A0A0, __thiscall(EI, movie, name, args, argc), ret 0x10),
// which drops unknown names. The hook on it learns which page is shown and queues the calls for the log. The main loop
// writes them there, because the hooks do no input or output.
//
// The front end's virtual function for a loaded movie (VA 0x841950, vtable 0x01300098 slot 18, __thiscall(menu)) runs
// inside the UI lock, right after the movie's root has been read. The items are added there. The front end's tick (slot
// 27) fills the pages.
//
// In co-op mode the hooks are installed from DllMain, before the front end exists.
#define RVA_EI_CALLBACK 0x43A0A0 // VA 0x83A0A0: ExternalInterface::Callback
#define RVA_FE_MOVIE_LOADED 0x441950 // VA 0x841950: NewFrontendMenu, vtable slot 18 (its movie is loaded)
#define RVA_INVOKE_INT_BOOL 0x42A5F0 // VA 0x82A5F0: the helper menu->Invoke(method, int, bool)
#define RVA_FE_TICK 0x44AFE0 // VA 0x84AFE0: NewFrontendMenu, vtable slot 27: Tick(float dt)
struct MenuCall
{
    char name[48];
    unsigned argc;
    int type;
    int i;
    double d;
    char s[40];
};
static MenuCall g_menuRing[64];
static volatile long g_menuHead = 0, g_menuTail = 0, g_menuDropped = 0, g_menuQuiet = 0;
static volatile long g_feLoads = 0, g_feHelpShown = 0, g_feHelpFaults = 0;
typedef void(__fastcall* tEICallback)(
    void* ei, void* edx, void* movie, const char* name, const unsigned char* args, unsigned argc);
typedef void(__fastcall* tFeMovieLoaded)(void* menu, void* edx);
typedef void(__fastcall* tInvokeIntBool)(void* menu, void* edx, const char* method, int a, int b);
static tEICallback oEICallback = nullptr;
static tFeMovieLoaded oFeMovieLoaded = nullptr;
#define MP_PAGE 0x10000 // the ids of the mod's pages: the engine ignores ids from 300 on (VA 0x805320)
#define MP_PAGE_HOST 0x10001
#define MP_PAGE_JOIN 0x10002
#define MP_ITEM_HEAR 0x10003 // not a page: the switch below them
static volatile int g_menuPage = 0; // the last page the movie reported (fe_on_page_changed)
static volatile long g_mpAttractSwallowed = 0;
static void MpPageEvent(int prev, int id); // a page was entered (defined below)
static int GArgInt(const unsigned char* args) // a number argument, a GFx::Value: int (3), uint (4) or number (5)
{
    int t = *(const int*)(args + 4) & ~0x40;
    return t == 5 ? (int)*(const double*)(args + 8) : *(const int*)(args + 8);
}
// The calls that come by the hundred while a menu is open: questions, the highlight of the item wheel, listeners.
static bool MenuChatter(const char* n)
{
    static const char* const begins[] = {"get_", "is_", "set_stick", "set_last_highlighted", "callback_currently",
        "ColourChanged", "PlaySound", "TranslateString"};
    for (const char* b : begins)
        if (!strncmp(n, b, strlen(b))) return true;
    return strstr(n, "InputListener") || strstr(n, "AnalogueListener") || strstr(n, "AnalogPlayerInput");
}
static void __fastcall hEICallback(
    void* ei, void* edx, void* movie, const char* name, const unsigned char* args, unsigned argc)
{
    bool swallow = false;
    __try
    {
        if (name && args && argc && !strcmp(name, "fe_on_page_changed"))
        {
            int prev = g_menuPage, id = GArgInt(args);
            g_menuPage = id;
            MpPageEvent(prev, id);
        }
        // After 120 s without input the movie asks for the attract video with fe_set_state(2). This is dropped while
        // the player is on one of the mod's pages.
        if (name && args && argc && !strcmp(name, "fe_set_state") && GArgInt(args) == 2 && g_menuPage >= MP_PAGE)
        {
            swallow = true;
            InterlockedIncrement(&g_mpAttractSwallowed);
        }
        if (name && !MenuChatter(name)) // the frequent ones are only counted
        {
            long h = g_menuHead;
            if (h - g_menuTail < 64)
            {
                MenuCall& c = g_menuRing[h & 63];
                strncpy_s(c.name, name, _TRUNCATE);
                c.argc = argc;
                c.type = 0;
                c.s[0] = 0;
                if (args && argc)
                { // GFx::Value: +4 the type (0x40: managed), +8 the value; 2 bool, 3 int, 5 number, 6 string
                    c.type = *(const int*)(args + 4);
                    int t = c.type & ~0x40;
                    if (t == 3 || t == 2)
                        c.i = *(const int*)(args + 8);
                    else if (t == 5)
                        c.d = *(const double*)(args + 8);
                    else if (t == 6)
                    {
                        const char* s = *(const char* const*)(args + 8);
                        if (c.type & 0x40) s = *(const char* const*)s;
                        if (s) strncpy_s(c.s, s, _TRUNCATE);
                    }
                }
                MemoryBarrier();
                g_menuHead = h + 1;
            }
            else
                InterlockedIncrement(&g_menuDropped);
        }
        else
            InterlockedIncrement(&g_menuQuiet);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    if (!swallow) oEICallback(ei, edx, movie, name, args, argc);
}
// ---- the Multiplayer item, added after each load of the front end's movie ----
// The engine's own Scaleform calls are used, as the code at VA 0x8136A0 does to build menu items.
//
// GFx::Value = {ObjectInterface* +0, type +4, value +8, aux +0x10}. The types: 2 bool, 3 int, 4 uint, 5 number, 6
// string, 7 wide string, 8 object, 10 display object; 0x40 is set for a managed value.
//
// The value's interface has these functions, all __thiscall, with isDObj = (type & 0x8F) == 10:
// +0x10  GetMember(pdata, name, Value* out, isDObj)
// +0x14  SetMember(pdata, name, const Value&, isDObj)
// +0x18  Invoke(pdata, Value* result, name, const Value* args, n, isDObj)
// Movie::CreateObject is VA 0xCEFB70, __thiscall(movie, Value* out, class, const Value* args, n).
//
// The calls are made inside the UI lock, with the movie's capture thread and heap assigned to this thread, as in the
// engine's own invoke helpers (VA 0x82A5F0).
static bool SafeRead(uintptr_t addr, uintptr_t* out); // a read guarded against faults (base.h)
struct GVal
{
    void* iface;
    int type;
    union {
        void* p;
        int i;
        double d;
        const char* s;
        const wchar_t* ws;
    } v;
    void* aux;
};
static_assert(sizeof(GVal) == 0x18, "GFx::Value is 0x18 bytes");
#define RVA_GFX_CREATE_OBJECT 0x8EFB70 // VA 0xCEFB70
#define RVA_GFX_VALUE_DTOR 0x10DC60 // VA 0x50DC60
#define RVA_GFX_THREAD_ID 0x8E5DF0 // VA 0xCE5DF0: the thread id that the engine's helpers pass to SetCaptureThread
#define RVA_GFX_HEAP_ASSIGN 0x8E5B30 // VA 0xCE5B30: heap->AssignToCurrentThread()
#define RVA_UI_MANAGER 0x134A78C // VA 0x174A78C: the UIManager*, with its lock at +4
static volatile long g_mpInjected = 0, g_mpInjectFail = 0, g_mpInjectStep = 0;
static volatile bool g_menuInject = true; // coop.ini menu_inject = 0: no item is added, HELP is shown instead
static void* g_mpMovie = nullptr; // the movie that the items were added to
static inline bool GIsDObj(const GVal& v)
{
    return (v.type & 0x8F) == 10;
}
static inline void** GVt(const GVal& v)
{
    return *(void***)v.iface;
}
static bool GGet(const GVal& o, const char* name, GVal* out)
{
    return o.iface && reinterpret_cast<bool(__fastcall*)(void*, void*, void*, const char*, GVal*, int)>(
                          GVt(o)[0x10 / 4])(o.iface, nullptr, o.v.p, name, out, GIsDObj(o));
}
static bool GSetM(const GVal& o, const char* name, const GVal& v)
{
    return o.iface && reinterpret_cast<bool(__fastcall*)(void*, void*, void*, const char*, const GVal*, int)>(
                          GVt(o)[0x14 / 4])(o.iface, nullptr, o.v.p, name, &v, GIsDObj(o));
}
static bool GCall(const GVal& o, const char* name, const GVal* args, unsigned n, GVal* res)
{
    return o.iface &&
           reinterpret_cast<bool(__fastcall*)(void*, void*, void*, GVal*, const char*, const GVal*, unsigned, int)>(
               GVt(o)[0x18 / 4])(o.iface, nullptr, o.v.p, res, name, args, n, GIsDObj(o));
}
static void GNew(GameBase base, void* movie, GVal* out, const char* cls, const GVal* args, unsigned n)
{
    reinterpret_cast<void(__fastcall*)(void*, void*, GVal*, const char*, const GVal*, unsigned)>(
        base + RVA_GFX_CREATE_OBJECT)(movie, nullptr, out, cls, args, n);
}
static void GFree(GameBase base, GVal* v)
{
    if (v->type & 0x40) reinterpret_cast<void(__fastcall*)(GVal*, void*)>(base + RVA_GFX_VALUE_DTOR)(v, nullptr);
    *v = GVal{};
}
static inline GVal GStr(const char* s)
{
    GVal v{};
    v.type = 6;
    v.v.s = s;
    return v;
}
static inline GVal GInt(int i)
{
    GVal v{};
    v.type = 3;
    v.v.i = i;
    return v;
}
static inline GVal GBool(bool b)
{
    GVal v{};
    v.type = 2;
    v.v.i = b ? 1 : 0;
    return v;
}
// Makes an expandable menu item with a page of its own, both with this id. The caller frees the item and the page.
static bool MpExpandable(GameBase base, void* movie, const char* text, const char* desc, int id, GVal* item, GVal* page)
{
    GVal a = GStr(text), iid{}, pid{}, ia = GInt(id);
    GNew(base, movie, item, "frontend.menu.MenuItemExpandable", &a, 1);
    if (!item->iface) return false;
    GNew(base, movie, &iid, "frontend.enum.MenuItemId", &ia, 1);
    if (!iid.iface) return false;
    bool ok = GSetM(*item, "id", iid);
    GFree(base, &iid);
    if (desc) GSetM(*item, "description", GStr(desc));
    if (!ok || !GGet(*item, "page", page) || !page->iface) return false;
    GNew(base, movie, &pid, "frontend.enum.MenuPageId", &ia, 1);
    if (!pid.iface) return false;
    ok = GSetM(*page, "id", pid);
    GFree(base, &pid);
    return ok;
}
static bool MpRow(GameBase base, void* movie, const GVal& page, const char* text) // adds a line of text to a page
{
    GVal a = GStr(text), row{}, res{};
    GNew(base, movie, &row, "frontend.menu.MenuItem", &a, 1);
    if (!row.iface) return false;
    bool ok = GCall(page, "addItem", &row, 1, &res);
    GFree(base, &res);
    GFree(base, &row);
    return ok;
}
static inline bool GIsObj(const GVal& v)
{
    return (v.type & 0x40) && ((v.type & 0x8F) == 8 || (v.type & 0x8F) == 9 || (v.type & 0x8F) == 10) && v.iface;
}
static bool MpAddHear(GameBase base, void* movie, const GVal& page); // adds the switch (defined below)
static int MpInject(void* menu) // 1: added, 2: already there, negative: the step it stopped at (times 100: a fault)
{
    GameBase base = GameHere();
    void* movie = *(void**)((char*)menu + 8);
    GVal* root = *(GVal**)((char*)menu + 0x68);
    if (!movie || !root || !root->iface) return -1;
    CRITICAL_SECTION* lock = (CRITICAL_SECTION*)(*(uintptr_t*)(base + RVA_UI_MANAGER) + 4);
    EnterCriticalSection(lock);
    int step = -2;
    GVal menuObj{}, rootPage{}, mp{}, mpPage{}, host{}, hostPage{}, join{}, joinPage{}, res{};
    __try
    {
        void** mvt = *(void***)movie;
        DWORD tid = reinterpret_cast<DWORD (*)()>(base + RVA_GFX_THREAD_ID)();
        // SetCaptureThread, GetHeap, AssignToCurrentThread: this thread uses the movie and its heap from here on
        reinterpret_cast<void(__fastcall*)(void*, void*, DWORD)>(mvt[0x6C / 4])(movie, nullptr, tid);
        void* heap = reinterpret_cast<void*(__fastcall*)(void*, void*)>(mvt[0xC0 / 4])(movie, nullptr);
        reinterpret_cast<void(__fastcall*)(void*, void*)>(base + RVA_GFX_HEAP_ASSIGN)(heap, nullptr);
        step = -3;
        if (!GGet(*root, "menu", &menuObj) || !menuObj.iface) goto out;
        if (movie == g_mpMovie)
        {
            GVal a = GInt(MP_PAGE);
            if (GCall(menuObj, "getItemFromId", &a, 1, &res) && GIsObj(res))
            {
                step = 2;
                goto out;
            }
            GFree(base, &res);
        } // the item is looked up, because a new movie can have the address of an old one
        step = -4;
        if (!GGet(menuObj, "rootPage", &rootPage) || !rootPage.iface) goto out;
        step = -5;
        if (!MpExpandable(base, movie, "Multiplayer", "Play the campaign with a friend.", MP_PAGE, &mp, &mpPage))
            goto out;
        step = -6;
        if (!MpExpandable(base, movie, "Host game", "Opens a lobby and gives you a code for your friend.", MP_PAGE_HOST,
                &host, &hostPage))
            goto out;
        step = -7;
        if (!MpExpandable(
                base, movie, "Join game", "Enter the code your friend gave you.", MP_PAGE_JOIN, &join, &joinPage))
            goto out;
        step = -8;
        if (!MpRow(base, movie, hostPage, "One moment...") || !MpRow(base, movie, joinPage, "One moment..."))
            goto out; // the next tick fills in the pages' real rows
        step = -9;
        if (!GCall(mpPage, "addItem", &host, 1, &res)) goto out;
        GFree(base, &res);
        step = -10;
        if (!GCall(mpPage, "addItem", &join, 1, &res)) goto out;
        GFree(base, &res);
        MpAddHear(base, movie, mpPage); // the lobby works without it, too
        {
            GVal args[2] = {mp, GInt(1)};
            step = -11;
            if (!GCall(rootPage, "addItemAtIndex", args, 2, &res)) goto out;
            GFree(base, &res);
        }
        step = -12;
        GCall(menuObj, "rebuildItemMap", nullptr, 0, &res);
        GFree(base, &res);
        GCall(menuObj, "rebuildPageMap", nullptr, 0, &res);
        GFree(base, &res);
        GCall(menuObj, "refresh", nullptr, 0, &res);
        GFree(base, &res);
        step = 1;
        g_mpMovie = movie;
    out:;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        step = step * 100;
    } // a fault: the step it happened in, times 100
    __try
    {
        GFree(base, &res);
        GFree(base, &joinPage);
        GFree(base, &join);
        GFree(base, &hostPage);
        GFree(base, &host);
        GFree(base, &mpPage);
        GFree(base, &mp);
        GFree(base, &rootPage);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
    return step;
}

// ---- the two pages ----
// The main loop describes what each page shows (MpDescribe). The front end's tick (vtable slot 27, VA 0x84AFE0,
// __thiscall(menu, float dt), ret 4) makes the movie's pages show it (MpApply) and reads what the player did to their
// rows (MpPoll). No Scaleform value is kept between frames, and nothing here runs inside the movie's own code.
//
// - A press on a plain row never reaches the game. So what can be pressed or set is a kind of row that keeps a state,
//   and all of these are the game's own: "< value >" from the Options page (MenuItemOptionOptionStepper), its yes / no
//   (MenuItemOptionCheckBox), and for buttons the rows of the key bindings (MenuItemOptionInputMapper: a name and a
//   value box; a press selects the row and stays on the page).
// - Every row has an item id of its own. It is found by that id, and a description written on it goes to it alone.
// - A page is rebuilt only when its shape changes: its kinds of rows, its title or a list of options. Everything else
//   is written in place, which neither moves the cursor nor plays a sound. (Menu.refresh sets selectedIndex again, and
//   the setter plays MENU_SELECT every time.)
// - The missions that this machine's saves have reached come from the game's own list of mission checkpoints. The
//   handler of fe_update_mission_checkpoints (VA 0x8465B0) fills the movie's page 9 with items that have ids from 100
//   on and a checkpoint's name as their data. getItemFromId reads them back.
// - A game starts from the UI tick with the game's own routines, without their popups. For a new game or a mission
//   SetDifficulty(d) (VA 0x822F30) comes first, and then missions.h starts the level. If a new game can't start that
//   way, VA 0x8231E0(menu) loads BSP_Torrens. Continue is VA 0x813B60(menu), and a checkpoint from the saves is
//   load_checkpoint(name), VA 0x8055A0(menu, name).
// - In a lobby the main menu's NEW GAME, CONTINUE and LOAD GAME (item ids 3, 4 and 5) are off: nobody starts alone.
enum MpKind
{
    MP_TEXT,
    MP_INFO,
    MP_BUTTON,
    MP_STEPPER,
    MP_CHECK
}; // rows: a line of text; a name and its value; the same, to press; "< option >"; yes or no
enum MpActs
{
    ACT_NONE,
    ACT_COPY,
    ACT_INVITE,
    ACT_LEAVE,
    ACT_OPEN,
    ACT_PASTE,
    ACT_JOIN,
    ACT_BACK,
    ACT_CANCEL,
    ACT_FRIEND
}; // what a button does; ACT_FRIEND + i joins the lobby of the i-th Steam friend
enum MpSets
{
    SET_CAMPAIGN,
    SET_DIFF,
    SET_MIC,
    SET_READY,
    SET_N
}; // what a stepper or a yes / no row sets; the first MP_OPTS of them have a list of options
enum MpModes
{
    PM_NONE,
    PM_OPENING,
    PM_FAILED,
    PM_HOSTING,
    PM_GUEST,
    PM_JOINING,
    PM_PROMPT,
    PM_FRIENDS
}; // what a page is about; when that changes, the cursor goes to the first row
#define MP_PAGES 2 // 0: Host game, 1: Join game
#define MP_ROWS 14
#define MP_OPTS 3
#define MP_OPTS_MAX 26
#define MP_MISSIONS 24
#define MP_PAGE_ROWS 0x11000 // the item ids of the pages' rows start here
#define MP_ROW_ID(p, r) (MP_PAGE_ROWS + (p) * 0x100 + (r))
static const int kMpPageId[MP_PAGES] = {MP_PAGE_HOST, MP_PAGE_JOIN};
struct MpRowSpec
{
    int kind, act, set, sel;
    char text[MT_LINE], value[80], desc[240];
}; // sel: the stepper's option, or 1 for yes
struct MpPageSpec
{
    int mode, n;
    char title[64];
    MpRowSpec rows[MP_ROWS];
};
struct MpOptSet
{
    int n;
    char label[MP_OPTS_MAX][64], desc[MP_OPTS_MAX][240];
};
struct MpMission
{
    char name[48];
    char data[96];
    char desc[112];
}; // one of the game's mission checkpoints
static CRITICAL_SECTION g_mpCs; // guards the next five, which the main loop and the UI tick share
static MpPageSpec g_mpPages[MP_PAGES];
static MpOptSet g_mpOpts[MP_OPTS]; // what the pages are to show
static int g_mpWant[SET_N] = {-1, -1, -1, -1}; // what the player has set in a row, for the main loop (-1: nothing)
static MpMission g_mpMissions[MP_MISSIONS];
static int g_mpMissionN = 0;
static volatile long g_mpVer = 0, g_mpApplied = -1, g_mpApplyFails = 0, g_mpApplyStep = 0, g_mpBuilds = 0,
                     g_mpWrites = 0, g_mpPolls = 0;
static MpPageSpec g_mpShown[MP_PAGES];
static MpOptSet g_mpShownOpts[MP_OPTS];
static bool g_mpShownOk[MP_PAGES] = {false, false}; // what the movie's pages do show (UI thread only)
static volatile long g_mpPress = 0; // the button that was pressed (MpActs)
// Host game was entered from the Multiplayer page: open a lobby. Join game was entered from there: a fresh prompt.
static volatile long g_mpWantCreate = 0, g_mpWantPrompt = 0;
// The main loop's requests to the UI tick: leave the page; put the cursor on this row of the Join game page (-1: none).
static volatile long g_mpBack = 0, g_mpCursor = -1;
static volatile DWORD g_feTickMs = 0; // when the front end last ticked
static volatile long g_mpMissionVer = 0, g_mpWantMissions = 0;
static void* g_mpMissionsMovie = nullptr;
// The start that the UI tick is to run: 1 a new game, 2 Continue, 3 the checkpoint in g_mpLaunchCp, 4 the mission in
// g_mpLaunchMs (0: none).
static volatile long g_mpLaunch = 0;
static int g_mpLaunchDiff = 1, g_mpLaunchMs = 0;
static char g_mpLaunchCp[96] = "";
static volatile long g_mpLaunched = 0, g_mpLaunchFaults = 0;
enum
{
    CAMP_FREE = 0,
    CAMP_OFF = 1,
    CAMP_LOOK = 2,
    CAMP_HOLD = 3
}; // the main menu's campaign items: the game's own; off (in a lobby); the game's own, but read; kept off
static volatile long g_mpLockWant = CAMP_FREE, g_mpLockApplied = -1;
static int g_mpLockSaved = 0; // which items were on (bits 1 << id); g_mpLockApplied: what this movie has (-1: nothing)
static volatile long g_mpHasSave = -1; // this machine has a game to continue: CONTINUE is on (-1: not known yet)
static char g_mpLockDesc[3][240] = {}; // the items' own descriptions, while theirs say why they are off (UI thread)
#define MP_WHY_OFF "You are in a lobby. To play alone, choose Leave lobby under Multiplayer, Host game."
#define RVA_GFX_CREATE_ARRAY 0x8EFB90 // VA 0xCEFB90: Movie::CreateArray(Value* out), thunk to pASMovieRoot vtable +0xBC
#define RVA_FE_SET_DIFFICULTY 0x422F30 // VA 0x822F30 __cdecl(int difficulty): what fe_start_game does first
#define RVA_FE_START_NEW_GAME 0x4231E0 // VA 0x8231E0 __thiscall(menu): hides the menu, loads BSP_Torrens (no popups)
#define RVA_FE_CONTINUE 0x413B60 // VA 0x813B60 __thiscall(menu): what fe_load_current_checkpoint calls
#define RVA_FE_LOAD_CHECKPOINT 0x4055A0 // VA 0x8055A0 __thiscall(menu, const char* name), ret 4: load_checkpoint(name)
#define RVA_FE_UPDATE_MISSIONS 0x4465B0 // VA 0x8465B0 __thiscall(menu): fe_update_mission_checkpoints, fills page 9
typedef void(__fastcall* tFeTick)(void* menu, void* edx, float dt);
static tFeTick oFeTick = nullptr;
static void MpPageEvent(int prev, int id) // a page was entered (UI thread, inside the movie's call: only sets flags)
{
    if (prev != MP_PAGE) return; // only from the Multiplayer page, not on the way back
    if (id == MP_PAGE_HOST)
        InterlockedExchange(&g_mpWantCreate, 1);
    else if (id == MP_PAGE_JOIN)
        InterlockedExchange(&g_mpWantPrompt, 1);
}
// Does what the engine's own helpers do first: takes the UI lock, makes this thread the movie's capture thread and
// assigns the movie's heap to it. Returns true with the lock held (the caller leaves it), false without it.
static bool MpUiBegin(void* menu, GameBase& base, void*& movie, GVal*& root, CRITICAL_SECTION*& lock)
{
    base = GameHere();
    lock = nullptr;
    __try
    {
        movie = *(void**)((char*)menu + 8);
        root = *(GVal**)((char*)menu + 0x68);
        if (!movie || !root || !root->iface) return false;
        lock = (CRITICAL_SECTION*)(*(uintptr_t*)(base + RVA_UI_MANAGER) + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    EnterCriticalSection(lock);
    __try
    {
        void** mvt = *(void***)movie;
        DWORD tid = reinterpret_cast<DWORD (*)()>(base + RVA_GFX_THREAD_ID)();
        reinterpret_cast<void(__fastcall*)(void*, void*, DWORD)>(mvt[0x6C / 4])(movie, nullptr, tid);
        void* heap = reinterpret_cast<void*(__fastcall*)(void*, void*)>(mvt[0xC0 / 4])(movie, nullptr);
        reinterpret_cast<void(__fastcall*)(void*, void*)>(base + RVA_GFX_HEAP_ASSIGN)(heap, nullptr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        LeaveCriticalSection(lock);
        return false;
    }
    return true;
}
static inline int GIntOf(const GVal& v, int dflt) // an int, uint, number or bool value
{
    int t = v.type & ~0x40;
    return t == 3 || t == 4 ? v.v.i : t == 5 ? (int)v.v.d : t == 2 ? (v.v.i ? 1 : 0) : dflt;
}
static void GStrCopy(const GVal& v, char* out, size_t n) // a GFx string (UTF-8 or wide, managed or not) as UTF-8
{
    out[0] = 0;
    int t = v.type & ~0x40;
    __try
    {
        if (t == 6)
        {
            const char* s = v.v.s;
            if (v.type & 0x40) s = s ? *(const char* const*)s : nullptr;
            if (s) strncpy_s(out, n, s, _TRUNCATE);
        }
        else if (t == 7)
        {
            const wchar_t* w = v.v.ws;
            if (v.type & 0x40) w = w ? *(const wchar_t* const*)w : nullptr;
            if (w)
            {
                WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, nullptr, nullptr);
                out[n - 1] = 0;
            }
        } // the call doesn't end a text that is too long for the buffer
        cooplobby::CutWhole(out);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        out[0] = 0;
    }
}
// An ActionScript Array, made through CreateObject or else with Movie::CreateArray.
static bool GNewArray(GameBase base, void* movie, GVal* out)
{
    *out = GVal{};
    GNew(base, movie, out, "Array", nullptr, 0);
    if (GIsObj(*out)) return true;
    GFree(base, out);
    __try
    {
        reinterpret_cast<void(__fastcall*)(void*, void*, GVal*)>(base + RVA_GFX_CREATE_ARRAY)(movie, nullptr, out);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *out = GVal{};
    }
    return GIsObj(*out);
}
static bool GArrayPush(GameBase base, const GVal& arr, const GVal& v)
{
    GVal res{};
    bool ok = GCall(arr, "push", &v, 1, &res);
    GFree(base, &res);
    return ok;
}
// A "< option >" row. Its options have a description each, or else the row's own description is used for all.
static bool MpStepper(GameBase base, void* movie, const MpRowSpec& row, const MpOptSet& o, GVal* item)
{
    GVal items{}, labels{}, descs{};
    bool ok = GNewArray(base, movie, &items) && GNewArray(base, movie, &labels) && GNewArray(base, movie, &descs);
    const bool own = o.desc[0][0] != 0;
    for (int i = 0; i < o.n && ok; i++)
        ok = GArrayPush(base, items, GInt(i)) && GArrayPush(base, labels, GStr(o.label[i])) &&
             GArrayPush(base, descs, GStr(o.desc[i]));
    if (ok)
    {
        GVal a[3] = {GStr(row.text), items, labels};
        GNew(base, movie, item, "frontend.menu.MenuItemOptionOptionStepper", a, 3);
        ok = GIsObj(*item);
    }
    if (ok)
    {
        GSetM(*item, "selectedIndex", GInt(row.sel < 0 ? 0 : row.sel >= o.n ? o.n - 1 : row.sel));
        if (own) GSetM(*item, "descriptions", descs);
    } // in this order, so that the line below the menu is the option's own from the start
    GFree(base, &descs);
    GFree(base, &labels);
    GFree(base, &items);
    return ok;
}
static bool MpCheckBox(GameBase base, void* movie, const MpRowSpec& row, GVal* item) // a "< On >" / "< Off >" row
{
    GVal labels{};
    bool ok = GNewArray(base, movie, &labels) && GArrayPush(base, labels, GStr("On")) &&
              GArrayPush(base, labels, GStr("Off")); // for its values true and false (the game shows its own words)
    if (ok)
    {
        GVal a[3] = {GStr(row.text), GBool(true), labels};
        GNew(base, movie, item, "frontend.menu.MenuItemOptionCheckBox", a, 3);
        ok = GIsObj(*item);
    }
    if (ok) GSetM(*item, "selected", GBool(row.sel != 0));
    GFree(base, &labels);
    return ok;
}
// Adds a row to the end of a page. The lists of options (opts) are only used for a "< option >" row.
static bool MpAddItem(GameBase base, void* movie, const GVal& page, int id, const MpRowSpec& row, const MpOptSet* opts)
{
    GVal a[2] = {GStr(row.text), GStr(row.value)}, item{}, iid{}, ia = GInt(id), res{};
    bool ok = false;
    if (row.kind == MP_STEPPER)
        ok = row.set >= 0 && row.set < MP_OPTS && MpStepper(base, movie, row, opts[row.set], &item);
    else if (row.kind == MP_CHECK)
        ok = MpCheckBox(base, movie, row, &item);
    else
    {
        GNew(base, movie, &item,
            row.kind == MP_TEXT   ? "frontend.menu.MenuItem"
            : row.kind == MP_INFO ? "frontend.menu.MenuItemOptionButton"
                                  : "frontend.menu.MenuItemOptionInputMapper",
            a, row.kind == MP_TEXT ? 1 : 2);
        ok = GIsObj(item);
    }
    if (ok)
    {
        GNew(base, movie, &iid, "frontend.enum.MenuItemId", &ia, 1);
        if (iid.iface) GSetM(item, "id", iid);
        GFree(base, &iid);
        if (row.desc[0]) GSetM(item, "description", GStr(row.desc));
        ok = GCall(page, "addItem", &item, 1, &res);
        GFree(base, &res);
    }
    GFree(base, &item);
    return ok;
}
// The switch on the Multiplayer page. It only sets what the main loop keeps (voice.h), and nothing else changes it, so
// the movie gets it once.
static int g_mpHearShown = -1; // the option that the movie has (UI thread only): 0 on, 1 off
static volatile long g_mpWantHear = -1; // what the player has set, for the main loop (-1: nothing)
static bool MpAddHear(GameBase base, void* movie, const GVal& page)
{
    static const char* const t[2][2] = {
        {"On", "In games you host, enemies hear you both talk, about as far as running. Whispers carry less far."},
        {"Off", "In games you host, only the two of you hear your voices."}};
    static MpOptSet o;
    MpRowSpec row = {};
    row.kind = MP_STEPPER;
    strcpy_s(row.text, "Enemies hear voices");
    row.sel = coopvoice::g_hear ? 0 : 1;
    for (o.n = 0; o.n < 2; o.n++)
    {
        strcpy_s(o.label[o.n], t[o.n][0]);
        strcpy_s(o.desc[o.n], t[o.n][1]);
    }
    const bool ok = MpAddItem(base, movie, page, MP_ITEM_HEAR, row, &o);
    g_mpHearShown = ok ? row.sel : -1;
    return ok;
}
static bool MpSameShape(const MpPageSpec& a, const MpPageSpec& b) // the same rows, apart from their texts and values
{
    if (a.mode != b.mode || a.n != b.n || strcmp(a.title, b.title)) return false;
    for (int i = 0; i < a.n; i++)
        if (a.rows[i].kind != b.rows[i].kind || a.rows[i].act != b.rows[i].act || a.rows[i].set != b.rows[i].set)
            return false;
    return true;
}
// Writes a row's name on the button that shows its item. The button's item is checked first, because during a
// transition the screen may still show another page.
static void MpRowLabel(GameBase base, const GVal& menuObj, int r, int id, const char* text)
{
    GVal a = GInt(r), btn{}, item{}, iid{}, v{};
    if (GCall(menuObj, "getButtonAt", &a, 1, &btn) && GIsObj(btn) && GGet(btn, "data", &item) && GIsObj(item) &&
        GGet(item, "id", &iid) && GIsObj(iid) && GGet(iid, "value", &v) && GIntOf(v, 0) == id)
        GSetM(btn, "label", GStr(text));
    GFree(base, &v);
    GFree(base, &iid);
    GFree(base, &item);
    GFree(base, &btn);
}
// Writes what has changed in a row into the movie, in place, and brings `old` (what the movie shows) up to date.
static void MpWriteRow(GameBase base, const GVal& menuObj, int p, int r, const MpRowSpec& nw, MpRowSpec& old)
{
    const bool text = strcmp(nw.text, old.text) != 0, value = strcmp(nw.value, old.value) != 0, sel = nw.sel != old.sel,
               desc = strcmp(nw.desc, old.desc) != 0;
    if (!text && !value && !sel && !desc) return;
    GVal a = GInt(MP_ROW_ID(p, r)), item{};
    if (GCall(menuObj, "getItemFromId", &a, 1, &item) && GIsObj(item))
    {
        if (text)
        {
            GSetM(item, "name", GStr(nw.text));
            if (g_menuPage == kMpPageId[p]) MpRowLabel(base, menuObj, r, MP_ROW_ID(p, r), nw.text);
        }
        if (value && (nw.kind == MP_INFO || nw.kind == MP_BUTTON)) GSetM(item, "label", GStr(nw.value));
        if (sel && nw.kind == MP_STEPPER)
        {
            GSetM(item, "selectedIndex", GInt(nw.sel)); // the item passes it on to the button that shows it
            const MpOptSet& o = g_mpShownOpts[nw.set];
            if (nw.sel >= 0 && nw.sel < o.n && o.desc[nw.sel][0]) GSetM(item, "description", GStr(o.desc[nw.sel]));
        }
        if (sel && nw.kind == MP_CHECK) GSetM(item, "selected", GBool(nw.sel != 0));
        if (desc) GSetM(item, "description", GStr(nw.desc));
        InterlockedIncrement(&g_mpWrites);
    }
    GFree(base, &item);
    old = nw;
}
// Makes the movie's pages show what the main loop wants them to show (UI thread). Returns 1 when that is done, or else
// the step it stopped at.
static int MpApply(void* menu)
{
    static MpPageSpec want[MP_PAGES];
    static MpOptSet opts[MP_OPTS];
    bool done[MP_PAGES] = {false, false}, fresh[MP_OPTS];
    int cursor = -1;
    bool any = false, up = false;
    EnterCriticalSection(&g_mpCs);
    memcpy(want, g_mpPages, sizeof(want));
    memcpy(opts, g_mpOpts, sizeof(opts));
    g_mpApplied = g_mpVer;
    LeaveCriticalSection(&g_mpCs);
    for (int k = 0; k < MP_OPTS; k++) fresh[k] = memcmp(&opts[k], &g_mpShownOpts[k], sizeof(opts[k])) != 0;
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    int step = -1;
    GVal menuObj{}, page{}, res{};
    if (!MpUiBegin(menu, base, movie, root, lock)) return -1;
    __try
    {
        step = -2;
        if (!GGet(*root, "menu", &menuObj) || !menuObj.iface) goto out;
        for (int p = 0; p < MP_PAGES; p++)
        {
            bool same = g_mpShownOk[p] && MpSameShape(want[p], g_mpShown[p]);
            for (int r = 0; r < want[p].n; r++)
                if (want[p].rows[r].kind == MP_STEPPER && fresh[want[p].rows[r].set]) same = false;
            if (same) continue;
            GVal pid = GInt(kMpPageId[p]);
            g_mpShownOk[p] = false; // if this stops below, only half of the page is there
            step = -3 - p * 10;
            if (!GCall(menuObj, "getPageFromId", &pid, 1, &page) || !page.iface) goto out;
            GCall(page, "removeAllItems", nullptr, 0, &res);
            GFree(base, &res);
            GSetM(page, "title", GStr(want[p].title));
            step = -4 - p * 10;
            for (int r = 0; r < want[p].n; r++)
                if (!MpAddItem(base, movie, page, MP_ROW_ID(p, r), want[p].rows[r], opts)) goto out;
            GFree(base, &page);
            if (g_menuPage == kMpPageId[p])
            {
                up = true;
                if (g_mpShown[p].mode != want[p].mode) cursor = 0;
            }
            g_mpShown[p] = want[p];
            g_mpShownOk[p] = done[p] = any = true;
            InterlockedIncrement(&g_mpBuilds);
        }
        memcpy(g_mpShownOpts, opts, sizeof(opts));
        if (any)
        {
            GCall(menuObj, "rebuildItemMap", nullptr, 0, &res);
            GFree(base, &res);
            GCall(menuObj, "rebuildPageMap", nullptr, 0, &res);
            GFree(base, &res);
            if (up)
            {
                if (cursor >= 0) GSetM(menuObj, "selectedIndex", GInt(cursor));
                GCall(menuObj, "refresh", nullptr, 0, &res);
                GFree(base, &res);
            } // refresh keeps the cursor's row, and during a transition it waits for the end
        }
        for (int p = 0; p < MP_PAGES; p++)
            if (!done[p])
                for (int r = 0; r < want[p].n; r++)
                    MpWriteRow(base, menuObj, p, r, want[p].rows[r], g_mpShown[p].rows[r]);
        step = 1;
    out:;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        step = step * 100;
        g_mpShownOk[0] = g_mpShownOk[1] = false;
    }
    __try
    {
        GFree(base, &res);
        GFree(base, &page);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
    return step;
}
static void MpPoll(void* menu, int p) // what the player did to the rows of the page that is up (UI thread)
{
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    GVal menuObj{}, item{}, comp{}, v{};
    if (!MpUiBegin(menu, base, movie, root, lock)) return;
    __try
    {
        if (GGet(*root, "menu", &menuObj) && menuObj.iface)
            for (int r = 0; r < g_mpShown[p].n; r++)
            {
                MpRowSpec& row = g_mpShown[p].rows[r];
                if (row.kind < MP_BUTTON) continue;
                GVal a = GInt(MP_ROW_ID(p, r));
                if (GCall(menuObj, "getItemFromId", &a, 1, &item) && GIsObj(item) &&
                    GGet(item, row.kind == MP_STEPPER ? "selectedIndex" : "selected", &v))
                {
                    const int now = GIntOf(v, row.sel);
                    if (row.kind == MP_BUTTON)
                    {
                        if (now)
                        {
                            InterlockedExchange(&g_mpPress, row.act);
                            if (GGet(item, "component", &comp) && GIsObj(comp)) GSetM(comp, "selected", GBool(false));
                            GFree(base, &comp);
                        } // reset on the component: the item's own setter would play the accept sound again
                    }
                    else if (now != row.sel)
                    {
                        // The new state also goes into what the pages are to show, so that a description which is on
                        // its way to the movie doesn't set it back.
                        row.sel = now;
                        EnterCriticalSection(&g_mpCs);
                        g_mpWant[row.set] = now;
                        for (MpPageSpec& q : g_mpPages)
                            for (int k = 0; k < q.n; k++)
                                if (q.rows[k].kind >= MP_STEPPER && q.rows[k].set == row.set) q.rows[k].sel = now;
                        g_mpVer++;
                        LeaveCriticalSection(&g_mpCs);
                    }
                }
                GFree(base, &v);
                GFree(base, &item);
            }
        InterlockedIncrement(&g_mpPolls);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    __try
    {
        GFree(base, &v);
        GFree(base, &comp);
        GFree(base, &item);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
}
static void MpPollHear(void* menu) // the switch on the Multiplayer page, while that page is up (UI thread)
{
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    GVal menuObj{}, item{}, v{}, a = GInt(MP_ITEM_HEAR);
    if (g_mpHearShown < 0 || !MpUiBegin(menu, base, movie, root, lock)) return;
    __try
    {
        if (GGet(*root, "menu", &menuObj) && menuObj.iface && GCall(menuObj, "getItemFromId", &a, 1, &item) &&
            GIsObj(item) && GGet(item, "selectedIndex", &v))
        {
            const int now = GIntOf(v, g_mpHearShown);
            if (now != g_mpHearShown)
            {
                g_mpHearShown = now;
                InterlockedExchange(&g_mpWantHear, now);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    __try
    {
        GFree(base, &v);
        GFree(base, &item);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
}
static void MpReadMissions(void* menu) // reads the game's list of mission checkpoints into g_mpMissions (UI thread)
{
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    GVal menuObj{}, item{}, s{};
    static MpMission got[MP_MISSIONS];
    int n = 0;
    if (!MpUiBegin(menu, base, movie, root, lock)) return;
    __try
    {
        // The engine fills the movie's mission page, with one item for each checkpoint and ids from 100 on.
        reinterpret_cast<void(__fastcall*)(void*, void*)>(base + RVA_FE_UPDATE_MISSIONS)(menu, nullptr);
        if (GGet(*root, "menu", &menuObj) && menuObj.iface)
            for (int id = 100; id < 100 + MP_MISSIONS; id++)
            {
                GVal a = GInt(id);
                if (!GCall(menuObj, "getItemFromId", &a, 1, &item) || !GIsObj(item))
                {
                    GFree(base, &item);
                    break;
                }
                MpMission& m = got[n];
                memset(&m, 0, sizeof(m));
                if (GGet(item, "name", &s))
                {
                    GStrCopy(s, m.name, sizeof(m.name));
                    GFree(base, &s);
                }
                if (GGet(item, "data", &s))
                {
                    GStrCopy(s, m.data, sizeof(m.data));
                    GFree(base, &s);
                }
                if (GGet(item, "description", &s))
                {
                    GStrCopy(s, m.desc, sizeof(m.desc));
                    GFree(base, &s);
                }
                GFree(base, &item);
                if (m.data[0]) n++;
            }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    __try
    {
        GFree(base, &s);
        GFree(base, &item);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
    EnterCriticalSection(&g_mpCs);
    if (n)
    {
        memcpy(g_mpMissions, got, sizeof(got));
        g_mpMissionN = n;
        g_mpMissionsMovie = movie;
    }
    g_mpMissionVer++;
    LeaveCriticalSection(&g_mpCs); // with none read, the list isn't there yet, and the earlier one stays
}
// Switches the main menu's NEW GAME, CONTINUE and LOAD GAME (item ids 3, 4 and 5), on the UI thread. Returns false if
// the menu can't be reached at the moment.
// - CAMP_OFF switches them off and notes which of them were on.
// - CAMP_HOLD, every half second, switches them off again: the game itself sets CONTINUE and LOAD GAME whenever a save
//   or the options were written (VA 0x8057F0 asks for it, VA 0x83C080 does it).
// - CAMP_LOOK only notes which of them are on.
// - CAMP_FREE undoes CAMP_OFF, in the same movie only: on a new one it could give a player without a save a CONTINUE
//   that does nothing, and the lobby would count them as having one.
static bool MpLockCampaign(void* menu, int how)
{
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* cs;
    GVal menuObj{}, item{}, en{}, line{};
    bool reached = false;
    if (!MpUiBegin(menu, base, movie, root, cs)) return false;
    __try
    {
        if (GGet(*root, "menu", &menuObj) && menuObj.iface)
        {
            int saved = how == CAMP_FREE || how == CAMP_HOLD ? g_mpLockSaved : 0;
            for (int id = 3; id <= 5; id++)
            {
                GVal a = GInt(id);
                if (!GCall(menuObj, "getItemFromId", &a, 1, &item) || !GIsObj(item))
                {
                    GFree(base, &item);
                    continue;
                }
                char* own = g_mpLockDesc[id - 3];
                reached = true; // the cursor still stops at an item that is off, and its line says why
                if (GGet(item, "enabled", &en) && (en.type & ~0x40) == 2 && en.v.i)
                {
                    saved |= 1 << id;
                    if (how == CAMP_HOLD) GSetM(item, "enabled", GBool(false));
                } // with CAMP_FREE this adds what the game itself switched on in the last half second
                if (how == CAMP_OFF)
                {
                    own[0] = 0;
                    if (GGet(item, "description", &line)) GStrCopy(line, own, sizeof(g_mpLockDesc[0]));
                    GFree(base, &line);
                    GSetM(item, "enabled", GBool(false));
                    GSetM(item, "description", GStr(MP_WHY_OFF));
                }
                if (how == CAMP_FREE)
                {
                    GSetM(item, "enabled", GBool((saved >> id) & 1));
                    GSetM(item, "description", GStr(own));
                }
                GFree(base, &en);
                GFree(base, &item);
            }
            if (how != CAMP_FREE)
            {
                g_mpLockSaved = saved;
                g_mpHasSave = (saved >> 4) & 1;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    __try
    {
        GFree(base, &line);
        GFree(base, &en);
        GFree(base, &item);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(cs);
    return reached;
}
static void MpLaunch(void* menu) // the start that both players agreed on, with the game's own routines (UI thread)
{
    long k = InterlockedExchange(&g_mpLaunch, 0);
    if (!k) return;
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    if (!MpUiBegin(menu, base, movie, root, lock))
    {
        InterlockedIncrement(&g_mpLaunchFaults);
        return;
    }
    __try
    {
        bool ok = true;
        InterlockedExchange(&g_msWant, 0);
        if (k == 1 || k == 4) reinterpret_cast<void(__cdecl*)(int)>(base + RVA_FE_SET_DIFFICULTY)(g_mpLaunchDiff);
        if (k == 1)
        {
            if (!MissionLaunch(menu, 1))
                reinterpret_cast<void(__fastcall*)(void*, void*)>(base + RVA_FE_START_NEW_GAME)(menu, nullptr);
        } // the second way shows the game's brightness screen first
        else if (k == 4)
            ok = MissionLaunch(menu, g_mpLaunchMs);
        else if (k == 2)
            reinterpret_cast<void(__fastcall*)(void*, void*)>(base + RVA_FE_CONTINUE)(menu, nullptr);
        else
            reinterpret_cast<void(__fastcall*)(void*, void*, const char*)>(base + RVA_FE_LOAD_CHECKPOINT)(
                menu, nullptr, g_mpLaunchCp);
        InterlockedIncrement(ok ? &g_mpLaunched : &g_mpLaunchFaults);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_mpLaunchFaults);
    }
    LeaveCriticalSection(lock);
}
static void MpMenuDo(void* menu, int row) // puts the cursor on a row, or for -1 calls Menu.back() once (UI thread)
{
    GameBase base;
    void* movie;
    GVal* root;
    CRITICAL_SECTION* lock;
    GVal menuObj{}, res{};
    if (!MpUiBegin(menu, base, movie, root, lock)) return;
    __try
    {
        if (GGet(*root, "menu", &menuObj) && menuObj.iface)
        {
            if (row >= 0)
                GSetM(menuObj, "selectedIndex", GInt(row));
            else
                GCall(menuObj, "back", nullptr, 0, &res);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    __try
    {
        GFree(base, &res);
        GFree(base, &menuObj);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    LeaveCriticalSection(lock);
}
static void __fastcall hFeTick(void* menu, void* edx, float dt)
{
    oFeTick(menu, edx, dt);
    if (!g_mpMovie || *(void**)((char*)menu + 8) != g_mpMovie) return; // the items are in that movie only
    const DWORD now = GetTickCount();
    g_feTickMs = now;
    { // an update that stopped half-way is tried again, ten times at most, and with the next change
        static DWORD s_at = 0;
        static int s_again = 0;
        const bool changed = g_mpVer != g_mpApplied;
        if (changed || (s_again && now - s_at > 300))
        {
            if (changed) s_again = 11;
            const int r = MpApply(menu);
            s_at = now;
            g_mpApplyStep = r;
            if (r == 1)
                s_again = 0;
            else
            {
                s_again--;
                InterlockedIncrement(&g_mpApplyFails);
            }
        }
    }
    const int p = g_menuPage == MP_PAGE_HOST ? 0 : g_menuPage == MP_PAGE_JOIN ? 1 : -1;
    {
        static DWORD s_poll = 0;
        if (((p >= 0 && g_mpShownOk[p]) || g_menuPage == MP_PAGE) && now - s_poll >= 60)
        {
            s_poll = now;
            if (p < 0)
                MpPollHear(menu);
            else
                MpPoll(menu, p);
        }
    }
    {
        const long row = InterlockedExchange(&g_mpCursor, -1);
        if (row >= 0 && p == 1 && g_mpShownOk[1] && row < g_mpShown[1].n) MpMenuDo(menu, (int)row);
    }
    if (g_mpBack)
    { // repeated until the page has changed, because Menu.back() does nothing during a transition
        static DWORD s_at = 0;
        static int s_tries = 0;
        if (p < 0 || s_tries > 10)
        {
            g_mpBack = 0;
            s_tries = 0;
        }
        else if (now - s_at > 300)
        {
            s_at = now;
            s_tries++;
            MpMenuDo(menu, -1);
        }
    }
    {
        const long want = g_mpLockWant, was = g_mpLockApplied;
        static DWORD s_at = 0;
        if (want != was)
        {
            if (was == CAMP_OFF ? MpLockCampaign(menu, CAMP_FREE)
                                : want == CAMP_FREE || MpLockCampaign(menu, (int)want))
            {
                g_mpLockApplied = want;
                s_at = now;
            }
        }
        else if (want == CAMP_OFF && now - s_at > 500)
        {
            s_at = now;
            MpLockCampaign(menu, CAMP_HOLD);
        }
    }
    if (InterlockedExchange(&g_mpWantMissions, 0)) MpReadMissions(menu);
    if (g_mpLaunch) MpLaunch(menu);
}

// ---- the code prompt's keyboard ----
// While the Join game page asks for a code, letters, digits and the keys that edit the code are taken in the game
// window's own procedure (VA 0xA12850, __stdcall(window, message, wParam, lParam)), so the menu never sees them. Enter,
// Esc and the arrows stay the menu's. The key's code is used instead of the character, because it is the same on every
// keyboard layout, with an input method on or off.
#define RVA_WNDPROC 0x612850 // VA 0xA12850
typedef LRESULT(__stdcall* tWndProc)(HWND w, UINT m, WPARAM wp, LPARAM lp);
static tWndProc oWndProc = nullptr;
static bool g_keysOk = false; // the hook is in
static volatile bool g_mpPrompt = false; // the main loop: the page that is up asks for a code
enum
{
    KEY_BACK = 8,
    KEY_PASTE = 22,
    KEY_CLEAR = 127
}; // besides 'A' to 'Z' and '0' to '9'
static unsigned char g_keyRing[32];
static volatile long g_keyHead = 0, g_keyTail = 0;
static void KeyPut(int k)
{
    const long h = g_keyHead;
    if (h - g_keyTail < 32)
    {
        g_keyRing[h & 31] = (unsigned char)k;
        MemoryBarrier();
        g_keyHead = h + 1;
    }
}
static int KeyTake()
{
    const long t = g_keyTail;
    if (t == g_keyHead) return 0;
    const int k = g_keyRing[t & 31];
    MemoryBarrier();
    g_keyTail = t + 1;
    return k;
}
static bool KeyDown(WPARAM wp, LPARAM lp) // true: the key belongs to the prompt
{
    const bool again = ((lp >> 30) & 1) != 0, ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0;
    int vk = (int)wp;
    if (vk == VK_PROCESSKEY)
    {
        // An input method has the key, so it is found by its scan code. A key of the number pad goes by its place, or
        // it would be Home, End and so on.
        const int sc = (int)(lp >> 16) & 0xFF;
        const char pad = sc >= 0x47 && sc <= 0x53 && !((lp >> 24) & 1) && (GetKeyState(VK_NUMLOCK) & 1)
                             ? "789 456 1230 "[sc - 0x47]
                             : 0;
        vk = !pad ? (int)MapVirtualKeyA((UINT)sc, MAPVK_VSC_TO_VK) : pad == ' ' ? VK_SPACE : VK_NUMPAD0 + pad - '0';
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        vk = '0' + vk - VK_NUMPAD0;
    else if (vk >= '0' && vk <= '9' && GetKeyState(VK_SHIFT) >= 0 && !(GetKeyState(VK_CAPITAL) & 1) &&
             (MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_CHAR) & 0xFFFF) == '-')
        return true; // the hyphen is on a digit's key, as on a French keyboard
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
    {
        if (!again)
        {
            if (!ctrl)
                KeyPut(vk);
            else if (vk == 'V')
                KeyPut(KEY_PASTE);
        }
        return true;
    }
    if (vk == VK_INSERT && GetKeyState(VK_SHIFT) < 0)
    {
        if (!again) KeyPut(KEY_PASTE);
        return true;
    }
    if (vk == VK_BACK || vk == VK_DELETE)
    {
        KeyPut(vk == VK_BACK ? KEY_BACK : KEY_CLEAR);
        return true;
    }
    return vk == VK_SPACE || vk == VK_OEM_MINUS || vk == VK_SUBTRACT; // the code's own hyphen is there already
}
static LRESULT __stdcall hWndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    // The last key was the prompt's, so the character that comes of it isn't typed a second time. (An input method's
    // Enter sends all the letters before it once more.)
    static bool s_took = false;
    if (g_mpPrompt && m == WM_KEYDOWN)
    {
        const bool text = LOWORD(wp) == VK_PACKET;
        s_took = !text && (KeyDown(wp, lp) || LOWORD(wp) == VK_PROCESSKEY);
        if (s_took || text) return 0;
    }
    if (g_mpPrompt && m == WM_CHAR && wp > ' ')
    { // an on-screen keyboard or a remote desktop may send characters without a key
        const int c = wp < 128 ? toupper((int)wp) : 0;
        if (!s_took && !((lp >> 30) & 1) && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) KeyPut(c);
        return 0;
    }
    if (m == WM_KEYDOWN && coopvoice::g_key && (int)wp == coopvoice::g_key && !((lp >> 30) & 1))
        InterlockedIncrement(&coopvoice::g_keyHits); // the microphone's key (voicelink.h); the game gets it too
    return oWndProc(w, m, wp, lp);
}

// ---- what the pages say (the main loop's thread) ----
// Host game: the lobby's code to give to a friend, who is in, what will be played, Ready. Join game: a prompt for that
// code, typed or pasted, and then the lobby as its guest sees it.
//
// Every text is measured (MpPut). Players' names are shortened on purpose. Anything else that doesn't fit is a mistake,
// which the log reports and a test looks for.
static long g_mpCuts = 0;
static char g_mpCutLast[400] = ""; // the texts that didn't fit: how many, and the last one
static void MpPut(char* out, size_t cap, const char* text, float room)
{
    strncpy_s(out, cap, *text ? text : " ", _TRUNCATE);
    cooplobby::CutWhole(out); // the blank above is there because an empty value box shows "--"
    if (MtFit(out, cap, room) || strlen(text) >= cap)
    {
        g_mpCuts++;
        strncpy_s(g_mpCutLast, text, _TRUNCATE);
    }
}
static MpRowSpec& MpAdd(MpPageSpec& p, int kind, const char* text, const char* value = "", const char* desc = "")
{
    static MpRowSpec s_spare;
    MpRowSpec& r = p.n < MP_ROWS ? p.rows[p.n++] : s_spare;
    memset(&r, 0, sizeof(r));
    r.kind = kind;
    r.set = -1;
    MpPut(r.text, sizeof(r.text), text, MT_ROW);
    MpPut(r.value, sizeof(r.value), value, MT_VALUE);
    if (*desc) MpPut(r.desc, sizeof(r.desc), desc, MT_DESC);
    return r;
}
static void MpButton(MpPageSpec& p, int act, const char* text, const char* value, const char* desc)
{
    MpAdd(p, MP_BUTTON, text, value, desc).act = act;
}
static void MpChoice(MpPageSpec& p, int kind, int set, int sel, const char* text, const char* desc)
{
    MpRowSpec& r = MpAdd(p, kind, text, "", desc);
    r.set = set;
    r.sel = sel;
}
// The last two rows of a page: the message `a`, which takes both rows if it has to, or else `b` in the second one.
static void MpSay(MpPageSpec& p, const char* a, const char* b = "")
{
    char line[3][MT_LINE] = {"", "", ""};
    const int n = MtWrap(a, MT_ROW, line, 3);
    if (n > 2)
    {
        MtWrap(a, MT_ROW, line, 2);
        g_mpCuts++;
        strncpy_s(g_mpCutLast, a, _TRUNCATE);
    }
    MpAdd(p, MP_TEXT, line[0]);
    MpAdd(p, MP_TEXT, n < 2 ? b : line[1]);
}
// A name, shortened to fit the room. The result stays valid during the next three calls.
static const char* MpShort(const char* name, float room)
{
    static char s[4][MT_LINE];
    static int s_k = 0;
    char* o = s[s_k++ & 3];
    strncpy_s(o, MT_LINE, name, _TRUNCATE);
    cooplobby::CutWhole(o);
    MtFit(o, MT_LINE, room);
    return o;
}

static const char* const kDiffNames[5] = {"Easy", "Medium", "Hard", "Nightmare", "Novice"}; // by the game's own ids
static const char* const kDiffDescs[5] = {"A gentler Alien and more supplies.", "The game as designed.",
    "A sharper Alien, fewer supplies.", "No map, no HUD help, the Alien at its worst.",
    "For the story: the Alien keeps its distance."};
static const int kDiffOrder[5] = {4, 0, 1, 2, 3};
// The difficulties that the game offers, as bits by their ids: the flags that SetDifficulty reads. If they can't be
// read, all five.
static unsigned MpDiffAvail()
{
    const GameBase base = GameHere();
    uintptr_t mainp = 0, a = 0, b = 0;
    unsigned bits = 0;
    if (SafeRead(base + 0x12F0C88, &mainp) && mainp && SafeRead(mainp + 0x88, &a) && a && SafeRead(a + 8, &b) && b)
        for (int k = 0; k < 5; k++)
        {
            uintptr_t v = 0;
            if (SafeRead(b + 4 * k, &v) && v) bits |= 1u << k;
        }
    return bits ? bits : 0x1F;
}
static int g_mpDiffIds[5];
static int g_mpDiffN = 0; // g_mpDiffIds: the game's id for each index of the difficulty stepper
static const char* MpMissionName(int m) // "Mission 5 - The Quarantine", or "Mission 5" where that is too wide
{
    static char s[4][80];
    static int s_k = 0;
    char* o = s[s_k++ & 3];
    sprintf_s(o, sizeof(s[0]), "Mission %d - %s", m, kMissions[m - 1].title);
    if (MtWidth(o) > MT_OPTION) sprintf_s(o, sizeof(s[0]), "Mission %d", m);
    return o;
}
static bool MpFresh(const char* mode)
{
    return !strcmp(mode, "new") || MissionOf(mode);
} // true: it starts at the lobby's difficulty, not at the saved one
// Fills the lists of the three steppers. Campaign: 0 a new game, 1 Continue, then n for Mission n, or 2 + k for the
// k-th checkpoint from the saves if coop.ini relay_mission_start = 0. Difficulty: the ones that the game offers, in its
// order. Microphone: on, off.
static void MpBuildOpts(MpOptSet* o)
{
    MpOptSet &camp = o[SET_CAMPAIGN], &diff = o[SET_DIFF], &mic = o[SET_MIC];
    const auto add = [](MpOptSet& s, const char* label, const char* desc) {
        if (s.n >= MP_OPTS_MAX) return;
        MpPut(s.label[s.n], sizeof(s.label[0]), label, MT_OPTION);
        if (*desc) MpPut(s.desc[s.n], sizeof(s.desc[0]), desc, MT_DESC);
        s.n++;
    };
    add(camp, "New game",
        "The campaign from its beginning, Mission 1, at the difficulty below. It replaces your Continue save.");
    add(camp, "Continue",
        "Each of you continues from your own last save: the same place, if you have been playing together.");
    if (MissionStarts())
        for (int k = 2; k <= MS_N; k++)
        { // every mission, whatever has been saved
            char d[240];
            sprintf_s(d, "Mission %d - %s, from its start. It replaces your Continue save.", k, kMissions[k - 1].title);
            add(camp, MpMissionName(k), d);
        }
    EnterCriticalSection(&g_mpCs);
    for (int k = 0; k < g_mpMissionN && !MissionStarts(); k++)
    {
        const char* full = g_mpMissions[k].desc[0] ? g_mpMissions[k].desc : g_mpMissions[k].name;
        char d[240];
        sprintf_s(d, "%s, from its start, with the mission's own equipment.", MpShort(full, 300));
        add(camp, MtWidth(full) <= MT_OPTION ? full : g_mpMissions[k].name, d);
    }
    LeaveCriticalSection(&g_mpCs);
    const unsigned av = MpDiffAvail();
    g_mpDiffN = 0;
    for (int d : kDiffOrder)
        if ((av >> d) & 1)
        {
            char t[240];
            sprintf_s(t, "%s Not for Continue.", kDiffDescs[d]);
            add(diff, kDiffNames[d], t);
            g_mpDiffIds[g_mpDiffN++] = d;
        }
    add(mic, "On", "");
    add(mic, "Off", "");
}
static int MpCampSel() // the campaign stepper's index for the lobby's choice
{
    using namespace cooplobby;
    int sel = !strcmp(g_mode, "cont") ? 1 : 0;
    if (const int m = MissionStarts() ? MissionOf(g_mode) : 0) return m;
    if (!strncmp(g_mode, "cp:", 3))
    {
        EnterCriticalSection(&g_mpCs);
        for (int k = 0; k < g_mpMissionN; k++)
        {
            const size_t l = strlen(g_mpMissions[k].data);
            if (!strncmp(g_mode + 3, g_mpMissions[k].data, l) && (g_mode[3 + l] == '|' || !g_mode[3 + l]))
            {
                sel = 2 + k;
                break;
            }
        }
        LeaveCriticalSection(&g_mpCs);
    }
    return sel;
}
static int MpDiffSel()
{
    for (int i = 0; i < g_mpDiffN; i++)
        if (g_mpDiffIds[i] == cooplobby::g_diff) return i;
    return 0;
}
static const char* MpModeText() // the lobby's choice as text, such as "New game", "Continue" or "Mission 5"
{
    const char* md = cooplobby::g_mode;
    if (!strcmp(md, "cont")) return "Continue";
    if (const int m = MissionOf(md)) return MpMissionName(m);
    if (strncmp(md, "cp:", 3)) return "New game";
    const char* bar = strchr(md, '|');
    return bar && bar[1] ? bar + 1 : md + 3;
}
static volatile bool g_mpPartnerPlaying = false; // the partner is in a level already, and this player at the menu
static char g_mpPartnerLevel[33] = ""; // the level that the partner is in
// Where a level is, by the name on the game's own signs. A mission's number would be a guess, because the missions come
// back to some of the levels.
static const char* MpPlaceOf(const char* level)
{
    static const char* const t[][2] = {{"BSP_TORRENS", "on the Torrens"},
        {"HAB_AIRPORT", "at the Spaceflight Terminal"}, {"TECH_HUB", "in Lorenz SysTech Spire"},
        {"TECH_COMMS", "in Seegson Communications"}, {"SCI_HUB", "in SciMed Tower"},
        {"SCI_HOSPITALUPPER", "in San Cristobal"}, {"SCI_HOSPITALLOWER", "in San Cristobal"},
        {"SCI_ANDROIDLAB", "in Seegson Synthetics"}, {"HAB_SHOPPINGCENTRE", "in Solomons Galleria"},
        {"HAB_CORPORATEPENT", "in Solomons Habitation"}, {"BSP_LV426_PT01", "on LV-426"},
        {"BSP_LV426_PT02", "on LV-426"}, {"TECH_RND", "in the KG348 labs"}, {"TECH_RND_HZDLAB", "in the KG348 labs"},
        {"TECH_MUTHRCORE", "at Apollo's core"}, {"ENG_REACTORCORE", "at the reactor"},
        {"ENG_ALIEN_NEST", "below the reactor"}, {"ENG_TOWPLATFORM", "on the tow platform"},
        {"SOLACE", "on the Solace"}};
    for (auto& r : t)
        if (!_stricmp(level, r[0])) return r[1];
    return "in the game";
}

static DWORD g_mpMeTalkMs = 0, g_mpPartnerTalkMs = 0; // when each voice was last loud (voicelink.h)
// A member's row: the name, and behind it who that is and what the microphone does, such as "(you, talking)". It is
// said in words, because the menu's font has no shape for a symbol such as a bullet.
static void MpMemberRow(MpPageSpec& p, const cooplobby::Member& m, DWORD now)
{
    const DWORD at = m.me ? g_mpMeTalkMs : m.id == cooplobby::PartnerId() ? g_mpPartnerTalkMs : 0;
    const bool talks = at && MsAge(at, now) < 400;
    const char *who = m.me      ? "you"
                      : m.owner ? "host"
                                : "",
               *mic = !strcmp(m.mic, "ok")                  ? talks ? "talking" : ""
                      : !m.mic[0] || !strcmp(m.mic, "wait") ? ""
                      : !strcmp(m.mic, "off")               ? "muted"
                      : !strcmp(m.mic, "silent")            ? "mic silent"
                                                            : "no mic";
    char tag[48] = "", widest[48], t[MT_LINE * 2];
    if (*who || *mic) sprintf_s(tag, "  (%s%s%s)", who, *who && *mic ? ", " : "", mic);
    sprintf_s(widest, "  (%s%smic silent)", who, *who ? ", " : "");
    // The room for the name is worked out with the longest tag, so that it is the same whatever the microphone does.
    sprintf_s(t, "%s%s", MpShort(m.name, MT_ROW - MtWidth(widest)), tag);
    MpAdd(p, MP_INFO, t,
        m.away    ? "Reconnecting..."
        : m.ready ? "Ready"
                  : "Not ready",
        m.me ? "Say something: when your microphone picks you up, it says \"talking\" here."
             : "It says \"talking\" here while your friend speaks.");
}
static const char* g_mpFilesSay = ""; // what the lobby says if this player's files aren't right (mode.h)
// The lobby's last two rows: the first of these messages that applies goes there.
static void MpLobbyStatus(MpPageSpec& p, const cooplobby::Member* other)
{
    using namespace cooplobby;
    char t[500];
    const bool cont = !strcmp(g_mode, "cont");
    const char *who = other ? MpShort(other->name, 118) : "", *micSays = coopvoice::MicProblem();
    char mb[16];
    sprintf_s(mb, "%u", (unsigned)COOP_BUILD);
    if (cooplink::g_cloud && g_room.trouble[0])
    {
        const bool own = g_room.trouble[0] >= 'a';
        sprintf_s(t, own ? "Connection trouble: %s" : "%s", g_room.trouble);
        MpSay(p, t);
    } // a message from the server is a whole sentence, with a capital letter
    else if (g_mpPartnerPlaying && other)
    {
        // The first row says where the partner is, the second how to get there, in the words of the main menu's own
        // items. Without a save the only way is a new game, which leads to Mission 1.
        char at[80];
        sprintf_s(at, " is %s.", MpPlaceOf(g_mpPartnerLevel));
        sprintf_s(t, "%s%s", MpShort(other->name, MT_ROW - MtWidth(at)), at);
        MpSay(p, t,
            g_mySave != 0                               ? "Join: Play Game, then Continue or Load Game."
            : _stricmp(g_mpPartnerLevel, "BSP_TORRENS") ? "You have no save: ask them to come back."
                                                        : "To join: Play Game, then Start Game.");
    }
    else if (g_hostBuild[0] && strcmp(g_hostBuild, mb))
    {
        sprintf_s(t, "The host runs build %s, you run %s. You both need the same build.", g_hostBuild, mb);
        MpSay(p, t);
    }
    else if (cont && g_mySave == 0)
        MpSay(p, IsOwner() ? "You have no saved game to continue. Choose New game or a mission."
                           : "You have no saved game to continue. Your host should choose New game or a mission.");
    else if (cont && other && other->save == 0)
    {
        sprintf_s(
            t, "%s has no saved game. %s New game or a mission.", who, IsOwner() ? "Choose" : "The host should choose");
        MpSay(p, t);
    }
    else if (AllReady())
        MpSay(p, "Everyone is ready. Starting...");
    else if (g_mpFilesSay[0] && !g_meReady)
        MpSay(p, g_mpFilesSay);
    else if (!other)
        MpSay(p,
            cooplink::g_cloud ? "Your friend enters this code under Join game."
                              : "Invite a friend, or let them find this lobby under Join game.",
            micSays);
    else if (!g_meReady)
        MpSay(p, "Set Ready to On when you want to start.", micSays);
    else
    {
        sprintf_s(t, "Waiting for %s to be ready.", who);
        MpSay(p, t, micSays);
    }
}
// The line under the menu for the Microphone row. It has the name of the microphone that Windows gives to the mod.
static const char* MpMicText()
{
    static char out[400];
    char t[300];
    const int mic = coopvoice::g_mic;
    const bool on = coopvoice::MicOn();
    // a copy: the microphone's thread may change g_mic at any time
    strcpy_s(t, coopvoice::MicText(on, mic, cooplobby::g_hear));
    if (g_keysOk && coopvoice::g_key && (!on || mic <= coopvoice::MIC_WORKS))
    {
        const size_t n = strlen(t);
        sprintf_s(t + n, sizeof(t) - n, on ? " %s mutes it, in the game too." : " %s switches it on, in the game too.",
            coopvoice::g_keyName);
    }
    const char* at = strstr(t, "%s");
    if (!at)
    {
        strcpy_s(out, t);
        return out;
    }
    char name[200], *o = name;
    for (const char* p = coopvoice::MicName(); *p;)
    {
        const char* q = p;
        const int c = MtNext(p);
        if (MtFind(c) >= 0 && (o > name || (c != ' ' && c != '(')))
        {
            memcpy(o, q, (size_t)(p - q));
            o += p - q;
        }
    }
    *o = 0; // characters that the menu's font doesn't have are left out
    if (!strchr(name, '(') && o > name && o[-1] == ')') o[-1] = 0;
    cooplobby::CleanName(name);
    if (strlen(name) < 3) strcpy_s(name, at == t ? "Your microphone" : "your microphone");
    sprintf_s(out, "%.*s%s%s", (int)(at - t), t, MpShort(name, MT_DESC - MtWidth(t, at) - MtWidth(at + 2)), at + 2);
    return out;
}
// The lobby as each member sees it. The number of rows stays the same while it is open, so that nothing moves.
static void MpDescribeLobby(MpPageSpec& p)
{
    using namespace cooplobby;
    const DWORD now = GetTickCount();
    const bool mine = IsOwner(), room = cooplink::g_cloud;
    char code[16], t[64], d[240];
    const Member* other = nullptr;
    for (auto& m : g_members)
        if (!m.me && !other) other = &m;
    sprintf_s(code, "%.3s-%s", g_room.code, g_room.code[0] ? g_room.code + 3 : "");
    p.mode = mine ? PM_HOSTING : PM_GUEST;
    if (mine)
        strcpy_s(p.title, "Host game");
    else if (room)
        sprintf_s(p.title, "Lobby %s", code);
    else
        strcpy_s(p.title, "Lobby");
    if (room && mine)
    {
        sprintf_s(t, "%s%s", code, !g_copiedAt ? "" : g_copied ? "  (copied)" : "  (not copied)");
        MpButton(p, ACT_COPY, "Lobby code", t,
            "Your friend types this code under Multiplayer, Join game. Press to copy it, and send it to them.");
    }
    if (!room)
        MpButton(p, ACT_INVITE, "Invite friends", "",
            "Opens the Steam overlay. Your friends also find this lobby under Join game.");
    for (auto& m : g_members) MpMemberRow(p, m, now);
    if (!other)
        MpAdd(p, MP_INFO,
            room && g_room.partner != coopcloud::PA_NONE ? "Your friend is connecting..."
                                                         : "Waiting for your friend...");
    if (mine)
    {
        MpChoice(p, MP_STEPPER, SET_CAMPAIGN, MpCampSel(), "Campaign", "");
        MpChoice(p, MP_STEPPER, SET_DIFF, MpDiffSel(), "Difficulty", "");
    }
    else
    {
        const int ms = MissionOf(g_mode);
        if (ms)
        {
            sprintf_s(t, "Mission %d", ms);
            sprintf_s(d, "The host chose Mission %d - %s, from its start. It replaces your Continue save.", ms,
                kMissions[ms - 1].title);
        }
        MpAdd(p, MP_INFO, "Campaign", ms ? t : MpShort(MpModeText(), MT_VALUE),
            ms                       ? d
            : !strcmp(g_mode, "new") ? "The host chooses what you play. A new game replaces your Continue save."
                                     : "The host chooses what you play.");
        MpAdd(p, MP_INFO, "Difficulty", MpFresh(g_mode) ? kDiffNames[g_diff] : "As saved",
            "The host chooses it. A game you continue keeps its own.");
    }
    MpChoice(p, MP_STEPPER, SET_MIC, coopvoice::MicOn() ? 0 : 1, "Microphone", MpMicText());
    MpChoice(p, MP_CHECK, SET_READY, g_meReady, "Ready",
        "When you are both ready, the host's choice starts for the two of you.");
    MpButton(p, ACT_LEAVE, "Leave lobby", "",
        mine   ? "Closes the lobby: its code stops working, and you can play alone again."
        : room ? "You can play alone again then. While the lobby is open, its code lets you back in."
               : "You can play alone again then.");
    MpLobbyStatus(p, other);
}

// ---- the prompt for a code ----
static char g_mpTyped[8] = "", g_mpNote[200] = "";
static DWORD g_mpNoteMs = 0; // g_mpTyped: the code so far; g_mpNote: what to say about the last key or press
static bool g_mpTried = false; // the code has been tried as it is, so the next letter begins a new one
static void MpNote(const char* t)
{
    strcpy_s(g_mpNote, t);
    g_mpNoteMs = GetTickCount();
}
static bool MpPrompting() // the Join game page asks for a code (or else shows the lobby that this player joined)
{
    using namespace cooplobby;
    return cooplink::g_cloud && g_st != St::Joining && (g_st != St::In || IsOwner());
}
static void MpDescribePrompt(MpPageSpec& p)
{
    using namespace cooplobby;
    char t[200], shown[16];
    int n = (int)strlen(g_mpTyped), o = 0;
    p.mode = PM_PROMPT;
    strcpy_s(p.title, "Join game");
    for (int i = 0; i < 6; i++)
    {
        if (i) shown[o++] = ' ';
        if (i == 3)
        {
            shown[o++] = '-';
            shown[o++] = ' ';
        }
        shown[o++] = i < n ? g_mpTyped[i] : '_';
    }
    shown[o] = 0;
    MpButton(p, ACT_JOIN, "Enter the code", shown,
        g_keysOk ? "Type the code your friend gave you: six letters and numbers, like ABC-DEF."
                 : "The code your friend gave you: six letters and numbers, like ABC-DEF.");
    MpButton(p, ACT_PASTE, "Paste code", g_keysOk ? "Ctrl+V" : "",
        "Takes the code from the clipboard, if you copied it from a message.");
    MpButton(p, ACT_JOIN, "Join", "", "Joins your friend's lobby.");
    if (g_lastCode[0])
    {
        sprintf_s(t, "Back to lobby %.3s-%s", g_lastCode, g_lastCode + 3);
        MpButton(p, ACT_BACK, t, "", "The lobby you were in before, if it is still open: your place in it is kept.");
    }
    if (g_mpNote[0])
        MpSay(p, g_mpNote);
    else if (g_st == St::Failed)
        MpSay(p, g_err);
    else if (g_st == St::In)
    { // this player's own lobby
        const Member* f = nullptr;
        for (auto& m : g_members)
            if (!m.me) f = &m;
        if (f)
            sprintf_s(t, "%s is in your lobby: see Host game. Joining another one closes it.", MpShort(f->name, 130));
        else
            sprintf_s(
                t, "Your own lobby %.3s-%s is open. Joining another one closes it.", g_room.code, g_room.code + 3);
        MpSay(p, t);
    }
    else if (n == 6)
        MpSay(p, "Press Enter to join.");
    else
        MpSay(p, !g_keysOk ? "Copy the code your friend sent you, then choose Paste code."
                 : n       ? ""
                           : "Type your friend's code, or paste it.");
}
static void MpDescribe() // what the two pages are to show
{
    using namespace cooplobby;
    static MpPageSpec page[MP_PAGES];
    static MpOptSet opts[MP_OPTS];
    memset(page, 0, sizeof(page));
    memset(opts, 0, sizeof(opts));
    const bool room = cooplink::g_cloud;
    char t[200];
    MpBuildOpts(opts);
    for (int k = 0; k < MP_PAGES; k++)
    {
        MpPageSpec& p = page[k];
        strcpy_s(p.title, k ? "Join game" : "Host game");
        if (g_st == St::Joining)
        {
            p.mode = PM_JOINING;
            sprintf_s(t, room ? "Joining lobby %s..." : "Joining %s's lobby...", MpShort(g_joiningName, 180));
            MpAdd(p, MP_TEXT, t);
            if (room) MpButton(p, ACT_CANCEL, "Cancel", "", "");
        }
        else if (k && MpPrompting())
            MpDescribePrompt(p);
        else if (g_st == St::In)
            MpDescribeLobby(p);
        else if (k)
        { // Steam: the friends' lobbies
            p.mode = PM_FRIENDS;
            for (size_t i = 0; i < g_joinable.size() && p.n < MP_ROWS - 2; i++)
            {
                sprintf_s(t, "Join %s", MpShort(g_joinable[i].name, 250));
                MpButton(p, ACT_FRIEND + (int)i, t, "", "");
            }
            MpSay(p, g_st == St::Failed   ? g_err
                     : g_joinable.empty() ? "None of your friends has a lobby open right now. Theirs shows up here."
                                          : "");
        }
        else if (g_st == St::Failed)
        {
            p.mode = PM_FAILED;
            MpButton(p, ACT_OPEN, "Open a lobby", "", "Opens a lobby and gives you a code for your friend.");
            MpSay(p, g_err);
        }
        else
        {
            p.mode = PM_OPENING;
            MpAdd(p, MP_TEXT, g_st == St::Creating ? "Opening your lobby..." : "One moment...");
        }
    }
    EnterCriticalSection(&g_mpCs);
    for (MpPageSpec& p : page)
        for (int r = 0; r < p.n; r++)
            if (p.rows[r].kind >= MP_STEPPER && g_mpWant[p.rows[r].set] >= 0)
                p.rows[r].sel = g_mpWant[p.rows[r].set]; // set in the menu, but not handled yet
    if (memcmp(page, g_mpPages, sizeof(page)) || memcmp(opts, g_mpOpts, sizeof(opts)))
    {
        memcpy(g_mpPages, page, sizeof(page));
        memcpy(g_mpOpts, opts, sizeof(opts));
        g_mpVer++;
    }
    LeaveCriticalSection(&g_mpCs);
}

// ---- what the player did (the main loop, every pass) ----
static void MpJoinTyped()
{
    using namespace cooplobby;
    if (strlen(g_mpTyped) != 6)
    {
        MpNote(g_mpTyped[0] ? "The code is not complete: it has six letters and numbers."
               : g_keysOk   ? "Type the code first, or paste it."
                            : "Paste the code first.");
        return;
    }
    if (g_st == St::In && !strcmp(g_mpTyped, g_room.code))
    {
        MpNote("That is your own lobby's code: it is for your friend.");
        g_mpTried = true;
        return;
    }
    printf("[lobby] joining a lobby by its code\n");
    g_mpNote[0] = 0;
    g_mpTried = true;
    JoinRoom(g_mpTyped);
}
static void MpKey(int k) // a key for the prompt
{
    size_t n = strlen(g_mpTyped);
    const bool tried = g_mpTried;
    g_mpNote[0] = 0;
    cooplobby::Dismiss(); // what the last try ended with has been read
    if (k == KEY_PASTE)
    {
        char c[8];
        const int got = cooplobby::PasteCode(c);
        if (got == 1)
        {
            strcpy_s(g_mpTyped, c);
            n = 0;
            g_mpTried = false;
        }
        else
            MpNote(got ? "The clipboard can't be read right now. Try again, or type the code."
                       : "There is no code like ABC-DEF on the clipboard. Copy it from your friend's message first.");
    }
    else if (k == KEY_BACK)
    {
        if (n) g_mpTyped[n - 1] = 0;
        g_mpTried = false;
    }
    else if (k == KEY_CLEAR)
    {
        g_mpTyped[0] = 0;
        g_mpTried = false;
    }
    else if (!strchr(coopcloud::kCodeLetters, k))
        MpNote("Codes have no 0, 1, I, L or O.");
    else if (n < 6 || tried)
    {
        if (tried) n = 0;
        g_mpTyped[n] = (char)k;
        g_mpTyped[n + 1] = 0;
        g_mpTried = false;
    }
    else
        MpNote("The code is complete. Backspace changes it, Delete empties it.");
    if (strlen(g_mpTyped) == 6 && n != 6 && !g_mpNote[0])
        InterlockedExchange(&g_mpCursor, 2); // the code is complete: the cursor goes to Join
}
static void MpPressed(int act)
{
    using namespace cooplobby;
    if (act == ACT_COPY)
        printf(Invite() ? "[lobby] the lobby's code is on the clipboard\n"
                        : "[lobby] !! the lobby's code could not be copied\n");
    else if (act == ACT_INVITE)
    {
        printf("[lobby] opening the Steam invite dialog\n");
        Invite();
    }
    else if (act == ACT_LEAVE || act == ACT_CANCEL)
    {
        printf(act == ACT_LEAVE ? "[lobby] leaving the lobby\n" : "[lobby] not joining after all\n");
        Leave();
        if (g_menuPage == MP_PAGE_HOST) InterlockedExchange(&g_mpBack, 1);
    }
    else if (act == ACT_OPEN)
    {
        printf("[lobby] opening a lobby\n");
        Create();
    }
    else if (act == ACT_PASTE)
        MpKey(KEY_PASTE);
    else if (act == ACT_JOIN)
        MpJoinTyped();
    else if (act == ACT_BACK && g_lastCode[0])
    {
        printf("[lobby] back to the lobby from before\n");
        g_mpNote[0] = 0;
        JoinRoom(g_lastCode);
    }
    else if (act >= ACT_FRIEND && act - ACT_FRIEND < (int)g_joinable.size())
    {
        printf("[lobby] joining a Steam friend's lobby\n");
        JoinListed((size_t)(act - ACT_FRIEND));
    }
}
static int MpTake(int set)
{
    EnterCriticalSection(&g_mpCs);
    const int v = g_mpWant[set];
    g_mpWant[set] = -1;
    LeaveCriticalSection(&g_mpCs);
    return v;
}
static void MpHandle()
{
    using namespace cooplobby;
    bool did = false;
    const DWORD now = GetTickCount();
    if (InterlockedExchange(&g_mpWantCreate, 0) && (g_st == St::None || g_st == St::Failed))
    {
        printf("[lobby] opening a lobby\n");
        Create();
        did = true;
    }
    if (InterlockedExchange(&g_mpWantPrompt, 0))
    {
        g_mpNote[0] = 0;
        did = true;
    } // an error stays until the first key: the lobby may have been closed while this player was on another page
    for (int k; (k = KeyTake()) != 0; did = true)
        if (MpPrompting()) MpKey(k);
    if (const long act = InterlockedExchange(&g_mpPress, 0))
    {
        MpPressed((int)act);
        did = true;
    }
    {
        const long v = InterlockedExchange(&g_mpWantHear, -1);
        if (v >= 0)
        {
            did = true;
            coopvoice::SetHear(v == 0);
        }
        SetHear(coopvoice::g_hear); // the lobby's data: the guest's page says it, too
    }
    {
        const int v = MpTake(SET_READY);
        if (v >= 0)
        {
            did = true;
            if (g_st == St::In && (v != 0) != g_meReady)
            {
                SetReady(v != 0);
                printf("[lobby] you are %s\n", g_meReady ? "READY" : "not ready");
            }
        }
    }
    {
        const int v = MpTake(SET_MIC);
        if (v >= 0)
        {
            did = true;
            coopvoice::SetMicOn(v == 0);
        }
    }
    {
        const int v = MpTake(SET_DIFF);
        if (v >= 0)
        {
            did = true;
            if (v < g_mpDiffN && IsOwner() && g_mpDiffIds[v] != g_diff)
            {
                SetDiff(g_mpDiffIds[v]);
                printf("[lobby] difficulty: %s\n", kDiffNames[g_mpDiffIds[v]]);
            }
        }
    }
    {
        const int v = MpTake(SET_CAMPAIGN);
        if (v >= 0)
        {
            did = true;
            char md[112] = "";
            if (v < 2)
                strcpy_s(md, v ? "cont" : "new");
            else if (MissionStarts())
            {
                if (v <= MS_N) sprintf_s(md, "ms:%d", v);
            }
            else
            {
                EnterCriticalSection(&g_mpCs);
                if (v - 2 < g_mpMissionN)
                    snprintf(md, sizeof(md), "cp:%s|%s", g_mpMissions[v - 2].data, g_mpMissions[v - 2].name);
                LeaveCriticalSection(&g_mpCs);
            }
            if (md[0]) Choose(md);
        }
    }
    if (g_mpNote[0] && MsAge(g_mpNoteMs, now) > 8000)
    {
        g_mpNote[0] = 0;
        did = true;
    }
    if (g_st == St::In && !IsOwner()) g_mpTyped[0] = 0; // joined: the typed code has done its job
    g_mpPrompt = g_menuPage == MP_PAGE_JOIN && cooplink::Ready() && MpPrompting() && MsAge(g_feTickMs, now) < 500 &&
                 !LocalPlayer();
    if (did) MpDescribe();
}

static void __fastcall hFeMovieLoaded(void* menu, void* edx)
{
    oFeMovieLoaded(menu, edx);
    InterlockedIncrement(&g_feLoads);
    if (g_menuInject)
    {
        int r = MpInject(menu);
        g_mpInjectStep = r;
        if (r == 1)
        { // a new movie: its pages are empty, none of them is up, and the missions have to be read again
            InterlockedIncrement(&g_mpInjected);
            g_menuPage = 0;
            g_mpShownOk[0] = g_mpShownOk[1] = false;
            g_mpBack = 0;
            g_mpLockApplied = -1;
            EnterCriticalSection(&g_mpCs);
            g_mpApplied = g_mpVer - 1;
            g_mpMissionsMovie = nullptr;
            LeaveCriticalSection(&g_mpCs);
            return;
        }
        if (r == 2) return;
        InterlockedIncrement(&g_mpInjectFail); // below, the game's HELP item is shown instead
    }
    __try
    {
        reinterpret_cast<tInvokeIntBool>(GameHere() + RVA_INVOKE_INT_BOOL)(menu, nullptr, "setItemVisible", 8, 1);
        InterlockedIncrement(&g_feHelpShown);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_feHelpFaults);
    }
}
// Returns how many of the three menu hooks are in (g_keysOk: the prompt's keyboard, a fourth one). The functions' first
// bytes are checked first, without the operands that are relocated.
static int InstallMenuHooks(GameBase base)
{
    static const unsigned char pEI[] = {
        0x83, 0xEC, 0x10, 0x83, 0x79, 0x0C, 0x00, 0x57}; // sub esp,0x10; cmp dword [ecx+0xc],0; push edi
    static const unsigned char pFE[] = {0x6A, 0xFF, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}; // push -1; mov eax, fs:[0]
    static const unsigned char pTK[] = {0x56, 0x8B, 0xF1, 0xE8}; // push esi; mov esi,ecx; call
    static const unsigned char aTK[] = {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x08, 0x51,
        0x8B}; // +0xF, after a second call: movss xmm0,[esp+8]; push ecx; mov ecx,esi
    static const unsigned char pWP[] = {0x8B, 0x44, 0x24, 0x08, 0x83, 0xEC, 0x38, 0x55, 0x56, 0x57, 0x83, 0xF8,
        0x10}; // mov eax,[esp+8] (the message); sub esp,0x38; push ebp, esi, edi; cmp eax,WM_CLOSE
    static bool s_cs = false;
    if (!s_cs)
    {
        InitializeCriticalSection(&g_mpCs);
        s_cs = true;
    }
    MH_STATUS s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) return 0;
    int n = 0;
    LPVOID a = (LPVOID)(base + RVA_EI_CALLBACK), b = (LPVOID)(base + RVA_FE_MOVIE_LOADED),
           c = (LPVOID)(base + RVA_FE_TICK), d = (LPVOID)(base + RVA_WNDPROC);
    if (!memcmp(a, pEI, 8) && MH_CreateHook(a, (LPVOID)&hEICallback, (LPVOID*)&oEICallback) == MH_OK &&
        MH_EnableHook(a) == MH_OK)
        n++;
    if (!memcmp(b, pFE, 8) && MH_CreateHook(b, (LPVOID)&hFeMovieLoaded, (LPVOID*)&oFeMovieLoaded) == MH_OK &&
        MH_EnableHook(b) == MH_OK)
        n++;
    if (BytesAt(base + RVA_FE_TICK, pTK, 4) && BytesAt(base + RVA_FE_TICK + 0xF, aTK, 8) &&
        MH_CreateHook(c, (LPVOID)&hFeTick, (LPVOID*)&oFeTick) == MH_OK && MH_EnableHook(c) == MH_OK)
        n++;
    g_keysOk = g_menuInject && BytesAt(base + RVA_WNDPROC, pWP, sizeof(pWP)) &&
               MH_CreateHook(d, (LPVOID)&hWndProc, (LPVOID*)&oWndProc) == MH_OK && MH_EnableHook(d) == MH_OK;
    return n;
}
static int g_menuHooks = -1; // what InstallMenuHooks returned in DllMain (-1: not called)
