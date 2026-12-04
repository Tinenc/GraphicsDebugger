/******************************************************************************
 * The MIT License (MIT)
 *
 * Copyright (c) 2015-2026 Baldur Karlsson
 * Copyright (c) 2014 Crytek
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 ******************************************************************************/

// win32_libentry.cpp : Defines the entry point for the DLL
#include <tchar.h>
#include <windows.h>
#include "common/common.h"
#include "core/core.h"
#include "core/settings.h"
#include "hooks/hooks.h"
#include "strings/string_utils.h"

#include <iostream>

RDOC_CONFIG(bool, Debug_OpenConsole, false,
            "Open a debug console window when injected into a target process. "
            "Disable this if the console interferes with the target application (e.g. SDK login windows).");

static bool OpenConsole()
{
  if(AllocConsole())
  {
    freopen("CONOUT$", "w", stdout);
    SetConsoleTitle(L"Debug Console");
    SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE),
                            FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_RED);

    // Enable text selection (right-click copy) in the console window
    HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
    DWORD consoleMode = 0;
    if(GetConsoleMode(hStdIn, &consoleMode))
    {
      consoleMode |= ENABLE_QUICK_EDIT_MODE | ENABLE_EXTENDED_FLAGS;
      SetConsoleMode(hStdIn, consoleMode);
    }

    std::cout << "RenderDoc OpenConsole!" << std::endl;
    return true;
  }

  return false;
}

//static bool CloseConsole()
//{
//  HWND hwndConsole = GetConsoleWindow();
//  if(hwndConsole)
//  {
//    ShowWindow(hwndConsole, SW_HIDE);
//    FreeConsole();
//    std::cout << "Console closed and hidden." << std::endl;
//    return true;
//  }
//  std::cout << "No console window found." << std::endl;
//  return false;
//}

static BOOL add_hooks()
{
  wchar_t curFile[512];
  GetModuleFileNameW(NULL, curFile, 512);

  rdcstr f = get_basename(strlower(StringFormat::Wide2UTF8(curFile)));

  // COD's "cod.exe" is only a launcher shell: real rendering happens in its child
  // sp26-cod.exe. If we patch cod.exe's own dxgi/d3d12 IAT the game's integrity check
  // trips and the process aborts 17s later. Skip graphics-driver hooking in the
  // launcher host; the SysHook CreateProcessW hook still propagates the DLL into the
  // child renderer (basename "sp26-cod.exe"), where graphics hooks DO register.
  //
  // TEST (OCT 27): for cod.exe, make the DLL 100% inert. Every prior build
  // (full-patch, driver-gated, loader-gated) still crashed cod.exe at the same
  // cod.exe+0xCA163BE, so the trigger is NOT IAT writes. The remaining suspects
  // are (a) the DLL being a loaded module at all, or (b) RenderDoc::Inst().
  // Initialise() / hook registration doing something the watchdog detects.
  //
  // Bail out immediately: no log, no RenderDoc init, no CreateProcessW, nothing.
  // The DLL is still physically loaded into cod.exe (the injector did it), so
  // module presence is the only thing left in the process.
  //
  //   crash persists here  -> pure module-presence is detected by the watchdog.
  //                          Need a different propagation path into sp26 (e.g.
  //                          load the DLL into sp26-cod.exe directly, never into
  //                          the cod.exe launcher).
  //   crash disappears     -> something RenderDoc init / our hooks do in cod.exe
  //                          is the tripwire. Re-add hooks one at a time.
  //
  // Note: cod.exe still spawns sp26-cod.exe via the launcher's OWN CreateProcess,
  // but without our hook the DLL will NOT be propagated, so sp26 stays unhooked.
  // That's acceptable for this diagnostic - the signal is "does cod.exe survive".
  // cod.exe / sp26-cod.exe allowed: unlinked in DllMain and IAT writes skipped in win32_hook.cpp

  // bail immediately if we're in a system process. We don't want to hook, log, anything -
  // this instance is being used for a shell extension.
  if(f == "dllhost.exe" || f == "explorer.exe")
  {
#if ENABLED(RDOC_RELEASE)
    OutputDebugStringA(
        "Detecting shell process! Disabling hooking in dllhost.exe or explorer.exe\n");
#endif
    return TRUE;
  }

  // search for an exported symbol with this name, typically TinecmaTool__replay__marker
  if(LibraryHooks::Detect("TinecmaTool__replay__marker"))
  {
    RDCDEBUG("Not creating hooks - in replay app");

    RenderDoc::Inst().SetReplayApp(true);

    RenderDoc::Inst().Initialise();

    LibraryHooks::ReplayInitialise();

    return true;
  }

  RenderDoc::Inst().Initialise();

  // Open console after config is loaded so we can check the setting
  if(Debug_OpenConsole())
    OpenConsole();

  RDCLOG("Loading into %ls", curFile);

  LibraryHooks::RegisterHooks();

  return TRUE;
}



BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
  if(ul_reason_for_call == DLL_PROCESS_ATTACH)
  {
    wchar_t curFile[512] = {0};
    GetModuleFileNameW(NULL, curFile, 512);
    rdcstr f = get_basename(strlower(StringFormat::Wide2UTF8(curFile)));
    if(f == "cod.exe")
    {
      g_SkipGraphicsDriverHooks = true;
    }

    bool isReplayApp = LibraryHooks::Detect(STRINGIZE(RDOC_BASE_NAME) "__replay__marker");

    BOOL ret = add_hooks();
    SetLastError(0);

    if(!isReplayApp && Debug_OpenConsole())
      std::cout << "RenderDoc AddHook " << (ret ? "true" : "false") << std::endl;

    return ret;
  }

  return TRUE;
}
