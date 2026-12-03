// SPDX-License-Identifier: GPL-2.0-only
// Public launcher; no game code is linked into this executable.
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <process.h>
#include <cstdlib>
#else
#include <unistd.h>
#endif
namespace fs = std::filesystem;
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        std::wstring buf(32768, L'\0');
        auto n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (!n || n >= buf.size()) throw std::runtime_error("Cannot locate launcher");
        buf.resize(n);
        fs::path root = fs::path(buf).parent_path();
        if (argc == 2 && std::wstring(argv[1]) == L"--help") {
            std::cout << "Ray2Dream public launcher: [--disc FILE] [--build-only] [--rebuild]\nRequires a local MSYS2 UCRT64 development environment.\n"; return 0;
        }
        fs::path script = root / "native" / "build-local.py";
        if (!fs::is_regular_file(script)) throw std::runtime_error("Missing native/build-local.py");
        const wchar_t* env = _wgetenv(L"MSYS2_ROOT");
        fs::path msys = env && *env ? fs::path(env) : fs::path(L"C:\\msys64");
        fs::path python = msys / L"ucrt64/bin/python.exe";
        if (!fs::is_regular_file(python)) throw std::runtime_error("Install MSYS2 UCRT64 Python and build tools; see native/README.md (MSYS2_ROOT can override C:\\msys64)");
        const wchar_t* path = _wgetenv(L"PATH");
        std::wstring newpath = (msys / L"ucrt64/bin").wstring() + L";" + (msys / L"usr/bin").wstring() + L";" + (path ? path : L"");
        _wputenv_s(L"PATH", newpath.c_str());
        std::vector<std::wstring> args{python.wstring(), script.wstring(), L"--root", root.wstring()};
        for (int i=1;i<argc;++i) args.emplace_back(argv[i]);
        // CreateProcess receives a command line; quote per Windows CRT rules.
        auto quote = [](const std::wstring& s) {
            std::wstring out=L"\""; size_t slashes=0;
            for (auto c:s) { if(c==L'\\'){++slashes;continue;} if(c==L'\"')out.append(slashes*2+1,L'\\');else out.append(slashes,L'\\');slashes=0;out+=c; }
            out.append(slashes*2,L'\\');out+=L'\"';return out;
        };
        std::wstring cmd;
        for (auto& a : args) { if (!cmd.empty()) cmd += L' '; cmd += quote(a); }
        STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
        if (!CreateProcessW(python.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, root.c_str(), &si, &pi))
            throw std::runtime_error("Could not start Python");
        CloseHandle(pi.hThread);
        DWORD rc = 2;
        if (WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &rc);
        CloseHandle(pi.hProcess);
        return static_cast<int>(rc);
    } catch (const std::exception& e) {std::cerr<<"Ray2Dream: "<<e.what()<<'\n';return 2;}
}
#else
int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string(argv[1])=="--help") {std::cout<<"Ray2Dream public launcher: [--disc FILE] [--build-only] [--rebuild]\nRequires local CMake, Ninja, C++20, Python3, SDL3 and Vulkan development tools.\n";return 0;}
        fs::path root=fs::read_symlink("/proc/self/exe").parent_path();
        fs::path script=root/"native/build-local.py";
        if(!fs::is_regular_file(script))throw std::runtime_error("Missing native/build-local.py");
        std::vector<std::string> args{"python3",script.string(),"--root",root.string()};for(int i=1;i<argc;++i)args.emplace_back(argv[i]);
        std::vector<char*> av;for(auto& a:args)av.push_back(a.data());av.push_back(nullptr);
        execvp(av[0],av.data());throw std::runtime_error("Cannot start python3");
    }catch(const std::exception& e){std::cerr<<"Ray2Dream: "<<e.what()<<'\n';return 2;}
}
#endif
