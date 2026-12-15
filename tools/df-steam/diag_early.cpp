// Minimal early diagnostic DLL: logs process attach to a fixed file with no CRT,
// only kernel32 imports. Deployed as AppInit_DLLs to verify loader behavior.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const char g_path[] = "C:\\Users\\yinqiangzhu\\AppData\\Local\\Temp\\diag_early.log";

extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE h, DWORD reason, LPVOID)
{
  if(reason == DLL_PROCESS_ATTACH)
  {
    DisableThreadLibraryCalls(h);
    HANDLE f = CreateFileA(g_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if(f != INVALID_HANDLE_VALUE)
    {
      char buf[1024];
      char *p = buf;
      DWORD pid = GetCurrentProcessId();
      const char *pre = "pid=";
      while(*pre) *p++ = *pre++;
      char tmp[16];
      int digits = 0;
      do { tmp[digits++] = (char)('0' + pid % 10); pid /= 10; } while(pid);
      while(digits) *p++ = tmp[--digits];
      *p++ = ' '; *p++ = 'e'; *p++ = 'x'; *p++ = 'e'; *p++ = '=';
      wchar_t exe[512];
      DWORD len = GetModuleFileNameW(NULL, exe, 511);
      for(DWORD i = 0; i < len && p < buf + 900; i++)
        *p++ = (char)(exe[i] < 128 ? exe[i] : '?');
      *p++ = '\r'; *p++ = '\n';
      DWORD written = 0;
      SetFilePointer(f, 0, NULL, FILE_END);
      WriteFile(f, buf, (DWORD)(p - buf), &written, NULL);
      CloseHandle(f);
    }
  }
  return TRUE;
}
