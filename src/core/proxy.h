#pragma once
// The mod's DLL takes the place of Windows' dxgi.dll, so that the game loads it.
//
// AI.exe imports CreateDXGIFactory and CreateDXGIFactory1 from dxgi.dll, and d3d11.dll imports CreateDXGIFactory2. A
// dxgi.dll next to AI.exe is found first, so it is loaded when the process starts. On Windows this works because dxgi
// is not one of the KnownDLLs; Proton needs WINEDLLOVERRIDES="dxgi=n,b". Each of the three exports (dxgi.def) passes
// its call on to the real System32\dxgi.dll.
#include "core/base.h"

static HMODULE g_realDxgi = nullptr;
typedef long(__stdcall* tDxgiFactory)(const IID&, void**); // CreateDXGIFactory / CreateDXGIFactory1
typedef long(__stdcall* tDxgiFactory2)(unsigned int, const IID&, void**); // CreateDXGIFactory2(Flags, REFIID, void**)
static tDxgiFactory p_CreateDXGIFactory = nullptr, p_CreateDXGIFactory1 = nullptr;
static tDxgiFactory2 p_CreateDXGIFactory2 = nullptr;
static void EnsureRealDxgi()
{
    if (g_realDxgi) return;
    char path[MAX_PATH];
    UINT n = GetSystemDirectoryA(path, MAX_PATH);
    if (n && n < MAX_PATH - 12)
    {
        lstrcatA(path, "\\dxgi.dll");
        g_realDxgi = LoadLibraryA(path);
    }
    if (g_realDxgi)
    {
        p_CreateDXGIFactory = (tDxgiFactory)GetProcAddress(g_realDxgi, "CreateDXGIFactory");
        p_CreateDXGIFactory1 = (tDxgiFactory)GetProcAddress(g_realDxgi, "CreateDXGIFactory1");
        p_CreateDXGIFactory2 = (tDxgiFactory2)GetProcAddress(g_realDxgi, "CreateDXGIFactory2");
    }
}
extern "C" long __stdcall CreateDXGIFactory(const IID& riid, void** pp)
{
    EnsureRealDxgi();
    return p_CreateDXGIFactory ? p_CreateDXGIFactory(riid, pp) : (long)0x80004005;
}
extern "C" long __stdcall CreateDXGIFactory1(const IID& riid, void** pp)
{
    EnsureRealDxgi();
    return p_CreateDXGIFactory1 ? p_CreateDXGIFactory1(riid, pp) : (long)0x80004005;
}
extern "C" long __stdcall CreateDXGIFactory2(unsigned int flags, const IID& riid, void** pp)
{
    EnsureRealDxgi();
    return p_CreateDXGIFactory2 ? p_CreateDXGIFactory2(flags, riid, pp) : (long)0x80004005;
}
