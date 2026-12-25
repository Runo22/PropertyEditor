# Visual Studio

## Nothing to install, usually

`reflectgen.exe` is part of neither LLVM nor Visual Studio. It is built from `reflect/src`
along with your project, once, in about half a minute. What it needs of an LLVM (16 or
newer) is a single file, `libclang.dll`. CMake takes the first it finds and says so
(`-- reflect: using ...`):

1. `LLVM_ROOT`, if you set it;
2. the one that comes with Visual Studio, in `VC\Tools\Llvm\x64\bin`: the component
   **C++ Clang Compiler for Windows** in the installer, part of *C++ Clang tools for
   Windows*;
3. an installed LLVM (`winget install LLVM.LLVM`);
4. a download: 30 MB from nuget.org into the build folder, checked against its SHA-256.

It is only used to *read* your headers. Your code is compiled by MSVC as before.

| CMake variable | |
|---|---|
| `LLVM_ROOT` | the LLVM to use, or the folder of a `libclang.dll` |
| `REFLECT_DOWNLOAD_LIBCLANG` | `AUTO`: as above. `ON`: always download, so that everyone has the same version. `OFF`: never |
| `REFLECTGEN_EXECUTABLE` | a `reflectgen.exe` that is built already. To hand it on to other machines, put a `libclang.dll` next to it |

## IntelliSense

works as if reflect weren't there. For it, as for the compiler, the macros expand to
nothing: no squiggles in your headers, and completion, *Go To Definition* and
*Rename* see plain members.

- The words inside of `PROP(...)` are not completed or checked while you type. The build
  does it: an unknown key is an error with file and line in the *Error List*, together
  with the key you may have meant. F12 on the macro shows the keys there are.
- Generated registration code isn't included anywhere, so nothing is missing before the
  first build. Only a header that a rule of your own writes (`#include "Engine.names.h"`)
  is underlined until then.
- *Class View*, *Go To* (Ctrl+T) and the navigation bar use a simpler parser, one that
  doesn't expand macros. If they get a type wrong, save this as `cpp.hint` next to your
  top `CMakeLists.txt` or solution and open the project again
  ([Microsoft on hint files](https://learn.microsoft.com/en-us/cpp/build/reference/hint-files)):

  ```cpp
  #define REFLECT(...)
  #define PROP(...)
  #define NOPROP
  #define METHOD(...)
  #define CTOR(...)
  #define REFLECT_FRIEND
  #define REFLECT_BASES(...)
  ```

## Where the generated code is

`<build folder>/<folder of the target>/reflect_gen/<target>/<header>.gen.cpp`. It is
readable, compiled into the target, and steps like any other code in the debugger.
