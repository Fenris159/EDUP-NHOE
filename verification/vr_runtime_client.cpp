#ifdef _WIN32
#include <windows.h>

extern "C" __declspec(dllexport) void* VRClientCoreFactory(const char*, int*) {
  return nullptr;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    const HANDLE marker = CreateFileW(L"runtime-loaded.txt", GENERIC_WRITE, 0, nullptr,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (marker != INVALID_HANDLE_VALUE) CloseHandle(marker);
  }
  return TRUE;
}
#else
#include <cstdio>

extern "C" __attribute__((visibility("default"))) void* VRClientCoreFactory(const char*, int*) {
  return nullptr;
}

__attribute__((constructor)) static void RecordLoad() {
  if (std::FILE* marker = std::fopen("runtime-loaded.txt", "wb")) {
    std::fclose(marker);
  }
}
#endif
