#pragma once

#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <iostream>
#include <system_error>
#include <utility>
#include <vector>
#endif

namespace wemm_platform {

inline std::filesystem::path path(const std::string & utf8) {
    if (utf8.find('\0') != std::string::npos) throw std::runtime_error("Path contains a NUL byte");
    return std::filesystem::u8path(utf8);
}

inline std::string canonical(const std::string & utf8) {
    return std::filesystem::canonical(path(utf8)).u8string();
}

inline void set_default_env(const char * name, const char * value) {
    if (std::getenv(name)) return;
#ifdef _WIN32
    const int result = _putenv_s(name, value);
#else
    const int result = setenv(name, value, 0);
#endif
    if (result != 0) throw std::runtime_error(std::string("Cannot set environment default: ") + name);
}

#ifdef _WIN32
[[noreturn]] inline void win_error(const char * operation) {
    const DWORD error = GetLastError();
    throw std::system_error(static_cast<int>(error), std::system_category(), operation);
}

inline std::wstring wide_arg(const std::string & value) {
    if (value.find('\0') != std::string::npos) throw std::runtime_error("Argument contains a NUL byte");
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, nullptr, 0);
    if (!count) win_error("Cannot read UTF-8 decoder argument");
    std::wstring wide(static_cast<size_t>(count), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, wide.data(), count)) {
        win_error("Cannot convert decoder argument to UTF-16");
    }
    wide.pop_back();
    return wide;
}

inline int utf8_main(int argc, wchar_t ** argv, int (*entry)(int, char **)) {
    try {
        std::vector<std::string> args;
        args.reserve(argc);
        for (int i = 0; i < argc; ++i) {
            const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, nullptr, 0, nullptr, nullptr);
            if (!count) win_error("Cannot read UTF-16 command-line argument");
            std::string value(static_cast<size_t>(count), '\0');
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, value.data(), count, nullptr, nullptr)) {
                win_error("Cannot convert command-line argument to UTF-8");
            }
            value.pop_back();
            args.push_back(std::move(value));
        }
        std::vector<char *> pointers;
        pointers.reserve(args.size() + 1);
        for (auto & arg : args) pointers.push_back(arg.data());
        pointers.push_back(nullptr);
        return entry(argc, pointers.data());
    } catch (const std::exception & error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
#endif

} // namespace wemm_platform
