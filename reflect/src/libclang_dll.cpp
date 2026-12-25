// Windows: the libclang.dll that reflectgen runs with. The first call into it loads it
// (it is delay-loaded: a header without REFLECT needs none), from the place where CMake
// found it. Used there, and not copied, it finds the lib/clang folder of its LLVM, which
// has the headers of the compiler's intrinsics. A libclang.dll next to reflectgen.exe
// goes first, so the two files can be handed on together.

#include "libclang_path.h" // REFLECTGEN_LIBCLANG; written by CMakeLists.txt

// clang-format off
#include <windows.h>
#include <delayimp.h>
// clang-format on

#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{
    // (Narrow strings are UTF-8 here, see reflectgen.manifest.)
    std::string besideExe()
    {
        std::string path(32768, '\0');
        path.resize(GetModuleFileNameA(nullptr, path.data(), static_cast<DWORD>(path.size())));
        return path.substr(0, path.find_last_of("\\/") + 1) + "libclang.dll";
    }

    FARPROC WINAPI onLoad(unsigned event, PDelayLoadInfo)
    {
        if (event != dliNotePreLoadLibrary)
            return nullptr;
        for (const std::string& path : { besideExe(), std::string(REFLECTGEN_LIBCLANG) })
            if (const HMODULE dll = LoadLibraryExA(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH))
                return reinterpret_cast<FARPROC>(dll);
        return nullptr; // the usual search, which ends with PATH
    }

    FARPROC WINAPI onFailure(unsigned event, PDelayLoadInfo info)
    {
        if (event == dliFailLoadLib)
            std::fprintf(stderr,
                         "reflectgen: cannot load libclang.dll (error %lu); it is neither next to reflectgen.exe, nor "
                         "%s, nor in PATH\n",
                         info->dwLastError, REFLECTGEN_LIBCLANG);
        else if (info->dlp.fImportByName)
            std::fprintf(stderr, "reflectgen: %s is not in this libclang.dll; LLVM 16 or newer is needed\n",
                         info->dlp.szProcName);
        std::fflush(stderr);
        std::_Exit(1);
    }
} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = onLoad;
extern "C" const PfnDliHook __pfnDliFailureHook2 = onFailure;
