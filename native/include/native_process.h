#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include "native_platform.h"

namespace wemm_video::detail {
class win_handle {
    HANDLE value_ = nullptr;
public:
    explicit win_handle(HANDLE value = nullptr) : value_(value) {}
    win_handle(const win_handle &) = delete;
    win_handle & operator=(const win_handle &) = delete;
    ~win_handle() { reset(); }

    HANDLE get() const { return value_; }
    void reset(HANDLE value = nullptr) {
        if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_);
        value_ = value;
    }
};

class inherited_handles {
    std::vector<unsigned char> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_;
public:
    inherited_handles() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) wemm_platform::win_error("Cannot size decoder handle list");
        storage_.resize(size);
        attributes_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!InitializeProcThreadAttributeList(attributes_, 1, 0, &size)) {
            wemm_platform::win_error("Cannot initialize decoder handle list");
        }
    }
    inherited_handles(const inherited_handles &) = delete;
    inherited_handles & operator=(const inherited_handles &) = delete;
    ~inherited_handles() { DeleteProcThreadAttributeList(attributes_); }
    LPPROC_THREAD_ATTRIBUTE_LIST get() const { return attributes_; }
};

inline std::filesystem::path decoder_path(const std::string & program) {
    // Search the caller's PATH for the existing tools, without the implicit current-directory search.
    const auto filename = wemm_platform::path(program + ".exe");
    const wchar_t * env = _wgetenv(L"PATH");
    std::wstring directories = env ? env : L"";
    for (size_t begin = 0; begin < directories.size();) {
        const auto end = directories.find(L';', begin);
        auto entry = directories.substr(begin, end == std::wstring::npos ? end : end - begin);
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"') {
            entry = entry.substr(1, entry.size() - 2);
        }
        const std::filesystem::path directory(entry);
        if (directory.is_absolute()) {
            const auto candidate = directory / filename;
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error)) return candidate;
        }
        if (end == std::wstring::npos) break;
        begin = end + 1;
    }
    throw std::runtime_error("Cannot find " + program + ".exe on PATH");
}

inline std::wstring quote_arg(const std::wstring & arg) {
    // Follow the Microsoft argv rules for quotes and their preceding backslashes.
    std::wstring quoted(1, L'"');
    size_t slashes = 0;
    for (const auto ch : arg) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        quoted.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        quoted.push_back(ch);
        slashes = 0;
    }
    quoted.append(2 * slashes, L'\\');
    quoted.push_back(L'"');
    return quoted;
}
} // namespace wemm_video::detail
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char ** environ;
#endif

namespace wemm_video {

// Binary stdout and a separate stderr log. The decoder receives literal arguments.
class pipe_process {
#ifdef _WIN32
    detail::win_handle process_;
    detail::win_handle output_;
public:
    pipe_process(const std::vector<std::string> & arguments, const std::string & log) {
        const auto program = detail::decoder_path(arguments.at(0));
        std::wstring command = detail::quote_arg(program.native());
        for (size_t i = 1; i < arguments.size(); ++i) {
            command.push_back(L' ');
            command += detail::quote_arg(wemm_platform::wide_arg(arguments[i]));
        }
        SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE read_end = nullptr, write_end = nullptr;
        if (!CreatePipe(&read_end, &write_end, &inherit, 0)) wemm_platform::win_error("Cannot create decoder pipe");
        output_.reset(read_end);
        detail::win_handle writer(write_end);
        if (!SetHandleInformation(output_.get(), HANDLE_FLAG_INHERIT, 0)) {
            wemm_platform::win_error("Cannot make decoder read end private");
        }
        detail::win_handle stderr_file(CreateFileW(wemm_platform::path(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                                   &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (stderr_file.get() == INVALID_HANDLE_VALUE) wemm_platform::win_error("Cannot open decoder stderr log");
        detail::win_handle stdin_file(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                  &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (stdin_file.get() == INVALID_HANDLE_VALUE) wemm_platform::win_error("Cannot open decoder stdin");

        HANDLE child_handles[] = {stdin_file.get(), writer.get(), stderr_file.get()};
        detail::inherited_handles allowed;
        if (!UpdateProcThreadAttribute(allowed.get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      child_handles, sizeof(child_handles), nullptr, nullptr)) {
            wemm_platform::win_error("Cannot restrict decoder handle inheritance");
        }
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = child_handles[0];
        startup.StartupInfo.hStdOutput = child_handles[1];
        startup.StartupInfo.hStdError = child_handles[2];
        startup.lpAttributeList = allowed.get();
        PROCESS_INFORMATION started{};
        if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                            nullptr, nullptr, &startup.StartupInfo, &started)) {
            wemm_platform::win_error("Cannot start decoder");
        }
        process_.reset(started.hProcess);
        detail::win_handle thread(started.hThread);
    }
    ~pipe_process() {
        output_.reset();
        if (process_.get() && WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT &&
            TerminateProcess(process_.get(), 1)) {
            WaitForSingleObject(process_.get(), INFINITE);
        }
    }
    size_t read_bytes(uint8_t * buffer, size_t size) {
        size_t used = 0;
        while (used < size) {
            DWORD count = 0;
            const auto step = static_cast<DWORD>(std::min(size - used, size_t(MAXDWORD)));
            if (!ReadFile(output_.get(), buffer + used, step, &count, nullptr)) {
                const DWORD error = GetLastError();
                if (error == ERROR_BROKEN_PIPE || error == ERROR_HANDLE_EOF) break;
                throw std::system_error(static_cast<int>(error), std::system_category(), "Decoder pipe read failed");
            }
            if (!count) break;
            used += count;
        }
        return used;
    }
    void finish() {
        if (WaitForSingleObject(process_.get(), INFINITE) != WAIT_OBJECT_0) {
            wemm_platform::win_error("Cannot wait for decoder");
        }
        DWORD status = 0;
        if (!GetExitCodeProcess(process_.get(), &status)) wemm_platform::win_error("Cannot get decoder exit code");
        process_.reset();
        if (status != 0) {
            throw std::runtime_error("FFmpeg/FFprobe failed (exit code " + std::to_string(status) +
                                     "); inspect native decoder log");
        }
    }
#else
    pid_t pid = -1;
    int output = -1;
public:
    pipe_process(std::vector<std::string> arguments, const std::string & log) {
        int handles[2];
        if (pipe(handles) != 0) throw std::runtime_error("Cannot create decoder pipe");
        std::vector<char *> pointers;
        for (auto & a : arguments) pointers.push_back(a.data());
        pointers.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions,handles[1],STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions,handles[0]);
        posix_spawn_file_actions_addclose(&actions,handles[1]);
        posix_spawn_file_actions_addopen(&actions,STDERR_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0600);
        const int code=posix_spawnp(&pid,pointers[0],&actions,nullptr,pointers.data(),environ);
        posix_spawn_file_actions_destroy(&actions);
        close(handles[1]); output=handles[0];
        if (code) { close(output); output=-1; pid=-1; throw std::runtime_error("Cannot start decoder: "+std::string(std::strerror(code))); }
    }
    ~pipe_process() {
        if (output>=0) close(output);
        if (pid>0) { kill(pid,SIGTERM); int status; while(waitpid(pid,&status,0)<0 && errno==EINTR) {} }
    }
    size_t read_bytes(uint8_t * buffer, size_t size) {
        size_t used=0;
        while(used<size) {
            const ssize_t count=read(output,buffer+used,size-used);
            if (count<0 && errno==EINTR) continue;
            if (count<0) throw std::runtime_error("Decoder pipe read failed");
            if (count==0) break;
            used+=count;
        }
        return used;
    }
    void finish() {
        int status=0;pid_t done;
        do { done=waitpid(pid,&status,0); } while(done<0 && errno==EINTR);
        pid=-1;
        if (done<0 || !WIFEXITED(status) || WEXITSTATUS(status)!=0)
            throw std::runtime_error("FFmpeg/FFprobe failed; inspect native decoder log");
    }
#endif
    pipe_process(const pipe_process &) = delete;
    std::string capture(size_t maximum=4*1024*1024) {
        std::string result; std::array<uint8_t,4096> bytes;
        for (;;) {
            const auto n=read_bytes(bytes.data(),bytes.size());
            if (!n) break;
            if (result.size()+n>maximum) throw std::runtime_error("Probe output exceeds metadata limit");
            result.append(reinterpret_cast<const char *>(bytes.data()),n);
        }
        finish();return result;
    }
    pipe_process & operator=(const pipe_process &) = delete;
};

} // namespace wemm_video
