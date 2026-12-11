// Copyright 2022 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#include <windows.h>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#define xstr(s) str(s)
#define str(s) #s

#ifndef CLANG_CL
#define CLANG_CL clang-cl.exe
#endif

#ifndef CCACHE
#define CCACHE sccache.exe
#endif

using ParamList = std::vector<std::wstring>;

constexpr size_t klpCommandLineMax = 32767;
constexpr char kShowIncludesPrefix[] = "Note: including file: ";
constexpr size_t kShowIncludesPrefixLen = sizeof(kShowIncludesPrefix) - 1;

std::wstring narrow_to_wide(const std::string& value) {
    if (value.empty()) {
        return L"";
    }
    const int size = MultiByteToWideChar(
            CP_ACP, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) {
        return std::wstring(value.begin(), value.end());
    }
    std::wstring wide(size, L'\0');
    MultiByteToWideChar(CP_ACP, 0, value.data(), static_cast<int>(value.size()),
                        wide.data(), size);
    return wide;
}

std::string wide_to_narrow(const std::wstring& value) {
    if (value.empty()) {
        return "";
    }
    const int size = WideCharToMultiByte(CP_ACP, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) {
        return std::string(value.begin(), value.end());
    }
    std::string narrow(size, '\0');
    WideCharToMultiByte(CP_ACP, 0, value.data(), static_cast<int>(value.size()),
                        narrow.data(), size, nullptr, nullptr);
    return narrow;
}

std::wstring workspace_root() {
    // Recover the workspace root from the hardcoded clang-cl path. We use this
    // to repair malformed showIncludes paths such as ../../../../e/external/...
    // back into the actual workspace tree.
    std::wstring clang = L"" xstr(CLANG_CL);
    for (auto& ch : clang) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    const std::wstring anchor = L"\\prebuilts\\";
    std::wstring lowered_clang = clang;
    CharLowerBuffW(lowered_clang.data(),
                   static_cast<DWORD>(lowered_clang.size()));
    std::wstring lowered_anchor = anchor;
    CharLowerBuffW(lowered_anchor.data(),
                   static_cast<DWORD>(lowered_anchor.size()));
    const auto pos = lowered_clang.find(lowered_anchor);
    if (pos == std::wstring::npos) {
        return L"";
    }
    return clang.substr(0, pos);
}

std::wstring reanchor_workspace_path(const std::wstring& raw_path,
                                     const std::wstring& root) {
    if (root.empty()) {
        return L"";
    }

    std::wstring lowered = raw_path;
    CharLowerBuffW(lowered.data(), static_cast<DWORD>(lowered.size()));
    const std::wstring anchors[] = {L"\\prebuilts\\", L"\\external\\"};
    size_t best_pos = std::wstring::npos;
    for (const auto& anchor : anchors) {
        const auto pos = lowered.find(anchor);
        if (pos != std::wstring::npos &&
            (best_pos == std::wstring::npos || pos < best_pos)) {
            best_pos = pos;
        }
    }
    if (best_pos == std::wstring::npos) {
        return L"";
    }

    std::wstring candidate = root + raw_path.substr(best_pos);
    for (auto& ch : candidate) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }
    return L"";
}

std::wstring normalize_include_path(const std::wstring& include_path,
                                    const std::wstring& root) {
    // Ninja stores MSVC-style dependencies from stdout. If sccache/wrapper
    // forwarding corrupts a path, prefer a valid absolute path in the current
    // workspace over the broken relative form.
    std::wstring normalized = include_path;
    for (auto& ch : normalized) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    const auto begin = normalized.find_first_not_of(L" \t\r");
    if (begin == std::wstring::npos) {
        return L"";
    }
    const auto end = normalized.find_last_not_of(L" \t\r");
    normalized = normalized.substr(begin, end - begin + 1);
    if (normalized.size() >= 2 && normalized.front() == L'"' &&
        normalized.back() == L'"') {
        normalized = normalized.substr(1, normalized.size() - 2);
    }

    wchar_t resolved_buffer[klpCommandLineMax];
    std::wstring resolved = normalized;
    const DWORD len = GetFullPathNameW(
            normalized.c_str(), klpCommandLineMax, resolved_buffer, nullptr);
    if (len != 0 && len < klpCommandLineMax) {
        resolved = resolved_buffer;
    }
    if (GetFileAttributesW(resolved.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return resolved;
    }

    const std::wstring reanchored = reanchor_workspace_path(normalized, root);
    if (!reanchored.empty()) {
        return reanchored;
    }

    const std::wstring reanchored_resolved =
            reanchor_workspace_path(resolved, root);
    if (!reanchored_resolved.empty()) {
        return reanchored_resolved;
    }

    return resolved;
}

std::string normalize_output_line(const std::string& line,
                                  const std::wstring& root) {
    if (line.size() < kShowIncludesPrefixLen ||
        line.compare(0, kShowIncludesPrefixLen, kShowIncludesPrefix) != 0) {
        return line;
    }

    const std::wstring include_path = normalize_include_path(
            narrow_to_wide(line.substr(kShowIncludesPrefixLen)), root);
    return std::string(kShowIncludesPrefix) + wide_to_narrow(include_path);
}

void write_all(HANDLE handle, const std::string& text) {
    const char* data = text.data();
    size_t remaining = text.size();
    while (remaining > 0) {
        DWORD written = 0;
        if (!WriteFile(handle, data, static_cast<DWORD>(remaining), &written,
                       nullptr)) {
            return;
        }
        data += written;
        remaining -= written;
    }
}

void flush_output(std::string* pending,
                  HANDLE output,
                  const std::wstring& root,
                  bool flush_partial) {
    size_t start = 0;
    while (true) {
        const auto end = pending->find('\n', start);
        if (end == std::string::npos) {
            break;
        }
        std::string line = pending->substr(start, end - start);
        line = normalize_output_line(line, root);
        line.push_back('\n');
        write_all(output, line);
        start = end + 1;
    }

    pending->erase(0, start);
    if (flush_partial && !pending->empty()) {
        write_all(output, normalize_output_line(*pending, root));
        pending->clear();
    }
}

std::wstring read_file(const std::wstring& file) {
    auto hin = CreateFile(file.c_str(), GENERIC_READ, 0, NULL, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, 0);
    if (hin == INVALID_HANDLE_VALUE) {
        return L"";
    }

    wchar_t rspBuffer[klpCommandLineMax];
    char fileBuf[klpCommandLineMax * sizeof(wchar_t)];
    DWORD lpNumberOfBytesRead = 0;
    if (!ReadFile(hin, fileBuf, sizeof(fileBuf), &lpNumberOfBytesRead, NULL)) {
        CloseHandle(hin);
        return L"";
    }
    CloseHandle(hin);
    size_t size = 0;
    if (mbstowcs_s(&size, rspBuffer, _countof(rspBuffer), fileBuf,
                   lpNumberOfBytesRead) != 0) {
        return L"";
    }
    return std::wstring(rspBuffer, size - 1);
}

ParamList extract_response_files(const ParamList& params) {
    ParamList flattened;
    for (const auto& param : params) {
        if (param.at(0) != '@') {
            flattened.push_back(param);
            continue;
        }

        // Found a response file!
        auto file_name = param.substr(1);

        // Unable to open response file, do not flatten it.
        auto text = read_file(file_name);
        if (text.empty()) {
            flattened.push_back(param);
            continue;
        }

        // Read the response file, and append the parameters to our
        // flattened list.
        flattened.push_back(text);
    }

    return flattened;
}

std::wstring formatLastErr() {
    DWORD error = GetLastError();
    if (error) {
        constexpr size_t max_str_len = 512;
        wchar_t lpMsgBuf[max_str_len];
        DWORD bufLen = FormatMessage(
                FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                lpMsgBuf, max_str_len, nullptr);
        if (bufLen) {
            std::wstring result(lpMsgBuf, lpMsgBuf + bufLen);
            return result;
        }
    }
    return L"";
}

int wmain(int argc, wchar_t* argv[], wchar_t* envp[]) {
    SECURITY_ATTRIBUTES sa = {0};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    STARTUPINFO si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    HANDLE stdout_read = INVALID_HANDLE_VALUE;
    HANDLE stdout_write = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&stdout_read, &stdout_write, &sa, 0)) {
        std::wcerr << "Failed to create stdout pipe due to " << formatLastErr()
                   << std::endl;
        return -1;
    }
    SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0);
    si.hStdOutput = stdout_write;

    ParamList params;
    params.push_back(L"" xstr(CCACHE));
    params.push_back(L"" xstr(CLANG_CL));
    if (argc < 2) {
        CloseHandle(stdout_read);
        CloseHandle(stdout_write);
        std::wcerr
                << "This flattens every rsp file (parameters starting with @), "
                   "by reading the rsp file and extracting the parameters to "
                   "pass them to the executable. "
                << std::endl
                << "This is mainly a workaround "
                   "to limitation of the number of characters that can be used "
                   "in cmd (8192) vs create process (32767)."
                << std::endl;
        return -1;
    }

    for (int i = 1; i < argc; i++) {
        params.push_back(argv[i]);
    }

    ParamList flattened = extract_response_files(params);
    std::wstring arguments;
    for (const auto& param : flattened) {
        arguments += param + L" ";
    }

    // The maximum length of this string is 32,767 characters, including the
    // Unicode terminating null character. If lpApplicationName is NULL, the
    // module name portion of lpCommandLine is limited to MAX_PATH characters.
    if (arguments.size() >= klpCommandLineMax) {
        // Do not flatten the @rsp..
        arguments.clear();
        for (const auto& param : params) {
            arguments += param + L" ";
        }
    }

    std::vector<wchar_t> command_line(arguments.begin(), arguments.end());
    command_line.push_back(L'\0');
    if (!CreateProcess(0, command_line.data(), 0, 0, true, 0, 0, 0, &si, &pi)) {
        CloseHandle(stdout_read);
        CloseHandle(stdout_write);
        std::wcerr << "Failed to start " << arguments << " due to "
                   << formatLastErr() << std::endl;
        return -1;
    }

    CloseHandle(stdout_write);
    // Intercept stdout so we can normalize only showIncludes dependency lines
    // before Ninja records them. All other compiler output is forwarded as-is.
    HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    std::string pending_output;
    char buffer[4096];
    DWORD bytes_read = 0;
    const std::wstring root = workspace_root();
    while (ReadFile(stdout_read, buffer, sizeof(buffer), &bytes_read, nullptr) &&
           bytes_read > 0) {
        pending_output.append(buffer, bytes_read);
        flush_output(&pending_output, stdout_handle, root, false);
    }
    flush_output(&pending_output, stdout_handle, root, true);
    CloseHandle(stdout_read);

    // Wait until child process exits.
    WaitForSingleObject(pi.hProcess, INFINITE);

    // Process has exited - check its exit code
    DWORD exitCode;
    GetExitCodeProcess(pi.hProcess, &exitCode);

    // Close process and thread handles.
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    return exitCode;
}
