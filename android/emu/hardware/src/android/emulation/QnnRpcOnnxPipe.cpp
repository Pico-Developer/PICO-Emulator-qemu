#include "android/emulation/QnnRpcOnnxPipe.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#if !defined(_WIN32)
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "aemu/base/logging/Log.h"
#include "aemu/base/memory/LazyInstance.h"
#include "host-common/AndroidPipe.h"
#include "host-common/android_pipe_host.h"

#include "onnxruntime/onnxruntime_c_api.h"

namespace android {
namespace emulation {

namespace {

static constexpr uint32_t kMagic = 0x51524E50u;
static constexpr uint16_t kVersion = 1;

static inline uint32_t bswap32(uint32_t v) {
#if defined(_MSC_VER)
    return _byteswap_ulong(v);
#else
    return __builtin_bswap32(v);
#endif
}

static inline uint64_t bswap64(uint64_t v) {
#if defined(_MSC_VER)
    return _byteswap_uint64(v);
#else
    return __builtin_bswap64(v);
#endif
}

static inline bool hostIsLittleEndian() {
#if defined(_WIN32)
    return true;
#elif defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    return true;
#elif defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    return false;
#else
    const uint16_t x = 1;
    return *reinterpret_cast<const uint8_t*>(&x) == 1;
#endif
}

static inline uint32_t hostToLe32(uint32_t v) {
    return hostIsLittleEndian() ? v : bswap32(v);
}

static inline uint64_t hostToLe64(uint64_t v) {
    return hostIsLittleEndian() ? v : bswap64(v);
}

static inline uint32_t le32ToHost(uint32_t v) {
    return hostIsLittleEndian() ? v : bswap32(v);
}

static inline uint64_t le64ToHost(uint64_t v) {
    return hostIsLittleEndian() ? v : bswap64(v);
}

#if defined(_WIN32)
static std::string winLastErrorString() {
    const DWORD err = GetLastError();
    if (err == 0) return {};
    char* buf = nullptr;
    const DWORD n = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr,
                                  err,
                                  MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                  reinterpret_cast<LPSTR>(&buf),
                                  0,
                                  nullptr);
    std::string out;
    if (n != 0 && buf) out.assign(buf, buf + n);
    if (buf) LocalFree(buf);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

static void winConfigureDllSearchDirsOnce();

static void* openLibrary(const char* path) {
    winConfigureDllSearchDirsOnce();
    HMODULE h = nullptr;
    if (path && (strchr(path, '\\') != nullptr || strchr(path, '/') != nullptr)) {
        h = LoadLibraryExA(path,
                           nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                   LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                   LOAD_LIBRARY_SEARCH_USER_DIRS);
        if (!h) {
            h = LoadLibraryExA(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    } else {
        h = LoadLibraryExA(path,
                           nullptr,
                           LOAD_LIBRARY_SEARCH_DEFAULT_DIRS |
                                   LOAD_LIBRARY_SEARCH_USER_DIRS);
        if (!h) {
            h = LoadLibraryA(path);
        }
    }
    return reinterpret_cast<void*>(h);
}

static void closeLibrary(void* h) {
    if (!h) return;
    FreeLibrary(reinterpret_cast<HMODULE>(h));
}

static void* loadSymbol(void* h, const char* sym) {
    if (!h) return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(h), sym));
}

static std::string winJoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    const char sep = '\\';
    if (a.back() == '\\' || a.back() == '/') return a + b;
    return a + sep + b;
}

static std::string winGetExeDirUtf8() {
    char path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::string exe(path, static_cast<size_t>(n));
    const size_t pos = exe.find_last_of("\\/");
    if (pos == std::string::npos) return {};
    return exe.substr(0, pos);
}

static bool winIsExistingDirectory(const std::string& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesA(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool winIsExistingFile(const std::string& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesA(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void winAppendUniqueDir(std::vector<std::string>* out, const std::string& dir) {
    if (!out || dir.empty()) return;
    if (!winIsExistingDirectory(dir)) return;
    if (std::find(out->begin(), out->end(), dir) == out->end()) {
        out->push_back(dir);
    }
}

static std::string winEnvString(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

static std::vector<std::string> winEnumerateChildDirectories(const std::string& root) {
    std::vector<std::string> out;
    if (!winIsExistingDirectory(root)) return out;
    WIN32_FIND_DATAA data{};
    HANDLE h = FindFirstFileA(winJoinPath(root, "*").c_str(), &data);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0) continue;
        out.push_back(winJoinPath(root, data.cFileName));
    } while (FindNextFileA(h, &data));
    FindClose(h);
    return out;
}

static std::string winExtractCudaMajorVersion(const std::string& path) {
    const size_t pos = path.find_last_of("\\/");
    const std::string base = pos == std::string::npos ? path : path.substr(pos + 1);
    if (base.size() < 3 || base[0] != 'v') return {};
    size_t start = 1;
    size_t end = start;
    while (end < base.size() && std::isdigit(static_cast<unsigned char>(base[end]))) {
        ++end;
    }
    if (end == start) return {};
    return base.substr(start, end - start);
}

static void winAppendCudaToolkitDirs(std::vector<std::string>* out, std::string* preferred_cuda_major) {
    if (!out) return;
    auto append_toolkit_root = [&](const std::string& root) {
        if (!winIsExistingDirectory(root)) return;
        const std::string major = winExtractCudaMajorVersion(root);
        if (preferred_cuda_major && preferred_cuda_major->empty() && !major.empty()) {
            *preferred_cuda_major = major;
        }
        winAppendUniqueDir(out, winJoinPath(root, "bin"));
    };

    append_toolkit_root(winEnvString("CUDA_PATH"));

    LPCH env_block = GetEnvironmentStringsA();
    if (env_block) {
        for (LPCSTR entry = env_block; *entry != '\0'; entry += std::strlen(entry) + 1) {
            const char* sep = std::strchr(entry, '=');
            if (!sep) continue;
            const std::string key(entry, static_cast<size_t>(sep - entry));
            if (key.rfind("CUDA_PATH_V", 0) != 0) continue;
            append_toolkit_root(std::string(sep + 1));
        }
        FreeEnvironmentStringsA(env_block);
    }

    const std::string default_root = "C:\\Program Files\\NVIDIA GPU Computing Toolkit\\CUDA";
    for (const auto& dir : winEnumerateChildDirectories(default_root)) {
        append_toolkit_root(dir);
    }
}

static void winAppendCudnnDirs(std::vector<std::string>* out, const std::string& preferred_cuda_major) {
    if (!out) return;

    auto append_cudnn_bin_root = [&](const std::string& root) {
        if (!winIsExistingDirectory(root)) return;
        if (winIsExistingFile(winJoinPath(root, "cudnn64_9.dll"))) {
            winAppendUniqueDir(out, root);
            return;
        }

        std::vector<std::string> matching_major;
        std::vector<std::string> fallback;
        for (const auto& dir : winEnumerateChildDirectories(root)) {
            if (!winIsExistingFile(winJoinPath(dir, "cudnn64_9.dll"))) continue;
            const size_t pos = dir.find_last_of("\\/");
            const std::string base = pos == std::string::npos ? dir : dir.substr(pos + 1);
            if (!preferred_cuda_major.empty() &&
                base.rfind(preferred_cuda_major + ".", 0) == 0) {
                matching_major.push_back(dir);
            } else {
                fallback.push_back(dir);
            }
        }

        if (!matching_major.empty()) {
            for (const auto& dir : matching_major) winAppendUniqueDir(out, dir);
            return;
        }
        for (const auto& dir : fallback) winAppendUniqueDir(out, dir);
    };

    for (const char* name : {"CUDNN_PATH", "CUDNN_ROOT", "CUDNN_HOME"}) {
        const std::string root = winEnvString(name);
        if (root.empty()) continue;
        append_cudnn_bin_root(root);
        append_cudnn_bin_root(winJoinPath(root, "bin"));
    }

    const std::string default_root = "C:\\Program Files\\NVIDIA\\CUDNN";
    for (const auto& version_dir : winEnumerateChildDirectories(default_root)) {
        append_cudnn_bin_root(winJoinPath(version_dir, "bin"));
    }
}

static void winAppendConfiguredSearchDirs(std::vector<std::string>* out) {
    if (!out) return;

    std::string preferred_cuda_major;
    winAppendCudaToolkitDirs(out, &preferred_cuda_major);
    winAppendCudnnDirs(out, preferred_cuda_major);

    const std::string env = winEnvString("QNN_RPC_ONNX_WIN_DLL_DIRS");
    if (env.empty()) return;
    size_t start = 0;
    while (start <= env.size()) {
        const size_t end = env.find(';', start);
        const std::string dir = env.substr(start, end == std::string::npos ? std::string::npos : end - start);
        winAppendUniqueDir(out, dir);
        if (end == std::string::npos) break;
        start = end + 1;
    }
}

static void winAppendSearchDirsFromEnv(std::vector<std::string>* out) {
    winAppendConfiguredSearchDirs(out);
}

static std::wstring winUtf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 1) return {};
    std::wstring out(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), size);
    return out;
}

static void winConfigureDllSearchDirsOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::vector<std::string> dirs;
        winAppendConfiguredSearchDirs(&dirs);
        if (dirs.empty()) return;

        HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
        if (!kernel32) return;

        using AddDllDirectoryFn = DLL_DIRECTORY_COOKIE(WINAPI*)(PCWSTR);
        using SetDefaultDllDirectoriesFn = BOOL(WINAPI*)(DWORD);
        auto add_dll_directory =
                reinterpret_cast<AddDllDirectoryFn>(GetProcAddress(kernel32, "AddDllDirectory"));
        auto set_default_dirs = reinterpret_cast<SetDefaultDllDirectoriesFn>(
                GetProcAddress(kernel32, "SetDefaultDllDirectories"));
        if (!add_dll_directory || !set_default_dirs) return;

        set_default_dirs(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
        for (const auto& dir : dirs) {
            const std::wstring wide = winUtf8ToWide(dir);
            if (!wide.empty()) {
                add_dll_directory(wide.c_str());
            }
        }
    });
}

#else
static void* openLibrary(const char* path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

static void closeLibrary(void* h) {
    if (h) dlclose(h);
}

static void* loadSymbol(void* h, const char* sym) {
    return dlsym(h, sym);
}
#endif

enum class Op : uint16_t {
    kHello = 1,
    kBackendCreate = 2,
    kBackendFree = 3,
    kContextCreateFromBinary = 4,
    kContextFree = 5,
    kGraphRetrieve = 6,
    kGraphExecute = 7,
    kSystemContextGetBinaryInfo = 8,
    kDeviceCreate = 19,
    kDeviceFree = 20,
    kOrtGetProviders = 60,
    kOrtSetEp = 61,
};

static void write_u32(std::vector<uint8_t>* out, uint32_t v) {
    uint32_t le = hostToLe32(v);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&le);
    out->insert(out->end(), p, p + sizeof(le));
}

static void write_u64(std::vector<uint8_t>* out, uint64_t v) {
    uint64_t le = hostToLe64(v);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&le);
    out->insert(out->end(), p, p + sizeof(le));
}

static void write_bytes(std::vector<uint8_t>* out, const void* data, size_t len) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    out->insert(out->end(), p, p + len);
}

static void write_string(std::vector<uint8_t>* out, const std::string& s) {
    write_u32(out, static_cast<uint32_t>(s.size()));
    if (!s.empty()) {
        write_bytes(out, s.data(), s.size());
    }
}

static bool read_u32(const std::vector<uint8_t>& in, size_t* off, uint32_t* v) {
    if (*off + 4 > in.size()) return false;
    uint32_t le = 0;
    memcpy(&le, in.data() + *off, 4);
    *v = le32ToHost(le);
    *off += 4;
    return true;
}

static bool read_u64(const std::vector<uint8_t>& in, size_t* off, uint64_t* v) {
    if (*off + 8 > in.size()) return false;
    uint64_t le = 0;
    memcpy(&le, in.data() + *off, 8);
    *v = le64ToHost(le);
    *off += 8;
    return true;
}

static bool read_i32(const std::vector<uint8_t>& in, size_t* off, int32_t* v) {
    if (*off + 4 > in.size()) return false;
    int32_t le = 0;
    memcpy(&le, in.data() + *off, 4);
    *v = static_cast<int32_t>(le32ToHost(static_cast<uint32_t>(le)));
    *off += 4;
    return true;
}

static bool read_bytes(const std::vector<uint8_t>& in, size_t* off, size_t len, const uint8_t** p) {
    if (*off + len > in.size()) return false;
    *p = in.data() + *off;
    *off += len;
    return true;
}

static bool read_string(const std::vector<uint8_t>& in, size_t* off, std::string* s) {
    uint32_t len = 0;
    if (!read_u32(in, off, &len)) return false;
    const uint8_t* p = nullptr;
    if (!read_bytes(in, off, len, &p)) return false;
    s->assign(reinterpret_cast<const char*>(p), len);
    return true;
}

static uint32_t qnn_dtype_from_ort(ONNXTensorElementDataType t) {
    switch (t) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return 0x0232;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
            return 0x0216;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
            return 0x0508;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            return 0x0016;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            return 0x0032;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return 0x0064;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            return 0x0108;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            return 0x0008;
        default:
            return 0x7FFFFFFF;
    }
}

static ONNXTensorElementDataType ort_dtype_from_qnn(uint32_t qnn_dtype);

static int env_i32(const char* name, int def) {
    const char* v = std::getenv(name);
    if (!v || !*v) return def;
    char* endp = nullptr;
    long x = std::strtol(v, &endp, 10);
    if (!endp || endp == v) return def;
    if (x < INT32_MIN) return def;
    if (x > INT32_MAX) return def;
    return static_cast<int>(x);
}

static std::string ascii_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

enum class DefaultOrtEp {
    Cpu,
    Coreml,
    Cuda,
    Dml,
};

static const char* default_ort_ep_name(DefaultOrtEp ep) {
    switch (ep) {
        case DefaultOrtEp::Coreml:
            return "coreml";
        case DefaultOrtEp::Cuda:
            return "cuda";
        case DefaultOrtEp::Dml:
            return "dml";
        case DefaultOrtEp::Cpu:
        default:
            return "cpu";
    }
}

#if defined(_WIN32)
static bool winHasNvidiaGpu() {
    for (DWORD i = 0;; ++i) {
        DISPLAY_DEVICEA dd{};
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesA(nullptr, i, &dd, 0)) {
            break;
        }
        if (dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) {
            continue;
        }
        const std::string device = ascii_lower(dd.DeviceString);
        const std::string device_id = ascii_lower(dd.DeviceID);
        if (device.find("nvidia") != std::string::npos ||
            device_id.find("ven_10de") != std::string::npos ||
            device_id.find("nvidia") != std::string::npos) {
            return true;
        }
    }
    return false;
}
#endif

static DefaultOrtEp default_ort_ep() {
#if defined(__APPLE__)
    return DefaultOrtEp::Coreml;
#elif defined(_WIN32)
    return winHasNvidiaGpu() ? DefaultOrtEp::Cuda : DefaultOrtEp::Dml;
#else
    return DefaultOrtEp::Cpu;
#endif
}

static std::string env_ort_ep_override() {
    const char* value = std::getenv("QNN_RPC_ONNX_EP");
    if (!value) return {};
    std::string ep(value);
    ep.erase(std::remove_if(ep.begin(), ep.end(), [](unsigned char c) { return std::isspace(c) != 0; }), ep.end());
    return ascii_lower(ep);
}

static const char* ort_runtime_ep_label(bool using_cuda, bool using_dml) {
    if (using_cuda) return "cuda";
    if (using_dml) return "dml";
    return "cpu";
}

static std::string resolve_ort_ep_request(const std::string* ep_override) {
    std::string ep = ep_override ? ascii_lower(*ep_override) : env_ort_ep_override();
    if (ep.empty() || ep == "auto" || ep == "default" || ep == "gpu") {
        return default_ort_ep_name(default_ort_ep());
    }
#if !defined(__APPLE__)
    if (ep == "coreml") {
        return "cpu";
    }
#endif
    if (ep == "mps") {
        return "cpu";
    }
    return ep;
}

#ifndef QNN_RPC_ONNX_ENABLE_SESSION_CACHE
#define QNN_RPC_ONNX_ENABLE_SESSION_CACHE 1
#endif

enum class InputCompatMode {
    Strict,
    AutoLayoutOnly,
    AutoPreprocess,
};

struct InputMetaInfo {
    uint32_t qnn_dtype = 0;
    std::vector<int64_t> dims;
};

struct InputLayoutCacheEntry {
    bool valid = false;
    InputMetaInfo expected;
    std::string selected_tag;
};

struct DecodedInputTensor {
    std::string name;
    uint32_t incoming_qnn_dtype = 0;
    std::vector<int64_t> incoming_dims;
    const uint8_t* blob = nullptr;
    uint32_t blob_size = 0;
    InputMetaInfo expected;
    const InputLayoutCacheEntry* cached_layout = nullptr;
};

struct InputCandidate {
    std::string tag;
    uint32_t qnn_dtype = 0;
    std::vector<int64_t> dims;
    std::vector<uint8_t> bytes;
};

static InputCompatMode compat_mode() {
    return InputCompatMode::AutoPreprocess;
}

static std::string forced_compat_tag() {
    return {};
}

static bool is_float_nchw_image(uint32_t qnn_dtype, const std::vector<int64_t>& dims) {
    return qnn_dtype == 0x0232 && dims.size() == 4 && dims[0] == 1 && dims[1] == 3 && dims[2] > 0 && dims[3] > 0;
}

static bool is_u8_hwc_image(uint32_t qnn_dtype, const std::vector<int64_t>& dims) {
    return qnn_dtype == 0x0108 && dims.size() == 3 && dims[0] > 0 && dims[1] > 0 && dims[2] == 3;
}

static bool is_u8_nhwc_image(uint32_t qnn_dtype, const std::vector<int64_t>& dims) {
    return qnn_dtype == 0x0108 && dims.size() == 4 && dims[0] == 1 && dims[1] > 0 && dims[2] > 0 && dims[3] == 3;
}

static bool is_f32_hwc_image(uint32_t qnn_dtype, const std::vector<int64_t>& dims) {
    return qnn_dtype == 0x0232 && dims.size() == 3 && dims[0] > 0 && dims[1] > 0 && dims[2] == 3;
}

static bool looks_like_hwc_interleaved_float_blob(const uint8_t* blob, uint32_t blob_size, const std::vector<int64_t>& dims) {
    if (!blob || !is_float_nchw_image(0x0232, dims)) return false;
    const uint64_t h = static_cast<uint64_t>(dims[2]);
    const uint64_t w = static_cast<uint64_t>(dims[3]);
    const uint64_t pixel_count = h * w;
    const uint64_t float_count = pixel_count * 3ull;
    if (float_count * sizeof(float) != blob_size) return false;
    const float* fp = reinterpret_cast<const float*>(blob);
    const uint32_t sample_count = static_cast<uint32_t>(std::min<uint64_t>(pixel_count, 256));
    if (sample_count < 8) return false;
    float min_v = fp[0];
    float max_v = fp[0];
    double chw_adj = 0.0;
    double hwc_adj = 0.0;
    for (uint32_t i = 0; i < sample_count; ++i) {
        const float v = fp[i];
        min_v = std::min(min_v, v);
        max_v = std::max(max_v, v);
        if (i + 1 < sample_count) {
            chw_adj += std::fabs(static_cast<double>(fp[i + 1] - fp[i]));
            hwc_adj += std::fabs(static_cast<double>(fp[(i + 1) * 3] - fp[i * 3]));
        }
    }
    if (min_v < -1e-6f || max_v > 1.0001f) return false;
    const double chw_mean = chw_adj / static_cast<double>(sample_count - 1);
    const double hwc_mean = hwc_adj / static_cast<double>(sample_count - 1);
    return hwc_mean * 1.8 < chw_mean && (chw_mean - hwc_mean) > 0.05;
}

static std::vector<uint8_t> rewrite_f32_hwc_to_chw_bytes(const float* src, int64_t h, int64_t w, bool bgr_to_rgb) {
    const uint64_t pixel_count = static_cast<uint64_t>(h) * static_cast<uint64_t>(w);
    std::vector<uint8_t> out(pixel_count * 3ull * sizeof(float));
    float* dst = reinterpret_cast<float*>(out.data());
    for (uint64_t i = 0; i < pixel_count; ++i) {
        const float c0 = src[i * 3 + 0];
        const float c1 = src[i * 3 + 1];
        const float c2 = src[i * 3 + 2];
        if (bgr_to_rgb) {
            dst[i] = c2;
            dst[pixel_count + i] = c1;
            dst[pixel_count * 2 + i] = c0;
        } else {
            dst[i] = c0;
            dst[pixel_count + i] = c1;
            dst[pixel_count * 2 + i] = c2;
        }
    }
    return out;
}

static std::vector<uint8_t> rewrite_u8_hwc_to_f32_chw_bytes(const uint8_t* src, int64_t h, int64_t w, bool bgr_to_rgb) {
    const uint64_t pixel_count = static_cast<uint64_t>(h) * static_cast<uint64_t>(w);
    std::vector<uint8_t> out(pixel_count * 3ull * sizeof(float));
    float* dst = reinterpret_cast<float*>(out.data());
    for (uint64_t i = 0; i < pixel_count; ++i) {
        const float c0 = static_cast<float>(src[i * 3 + 0]) / 255.0f;
        const float c1 = static_cast<float>(src[i * 3 + 1]) / 255.0f;
        const float c2 = static_cast<float>(src[i * 3 + 2]) / 255.0f;
        if (bgr_to_rgb) {
            dst[i] = c2;
            dst[pixel_count + i] = c1;
            dst[pixel_count * 2 + i] = c0;
        } else {
            dst[i] = c0;
            dst[pixel_count + i] = c1;
            dst[pixel_count * 2 + i] = c2;
        }
    }
    return out;
}

static InputCandidate make_raw_candidate(const DecodedInputTensor& in) {
    InputCandidate raw;
    raw.tag = "raw";
    raw.qnn_dtype = in.incoming_qnn_dtype;
    raw.dims = in.incoming_dims;
    raw.bytes.assign(in.blob, in.blob + in.blob_size);
    return raw;
}

static bool query_input_meta(const OrtApi* api, OrtSession* sess, const std::string& input_name, InputMetaInfo* out) {
    if (!api || !sess || !out) return false;
    size_t in_count = 0;
    OrtStatus* st = api->SessionGetInputCount(sess, &in_count);
    if (st) {
        api->ReleaseStatus(st);
        return false;
    }
    OrtAllocator* alloc = nullptr;
    st = api->GetAllocatorWithDefaultOptions(&alloc);
    if (st) {
        api->ReleaseStatus(st);
        return false;
    }
    for (size_t i = 0; i < in_count; ++i) {
        char* name = nullptr;
        st = api->SessionGetInputName(sess, i, alloc, &name);
        if (st) {
            api->ReleaseStatus(st);
            return false;
        }
        const bool matched = (name && input_name == name);
        api->AllocatorFree(alloc, name);
        if (!matched) continue;
        OrtTypeInfo* type_info = nullptr;
        st = api->SessionGetInputTypeInfo(sess, i, &type_info);
        if (st) {
            api->ReleaseStatus(st);
            return false;
        }
        const OrtTensorTypeAndShapeInfo* tinfo = nullptr;
        st = api->CastTypeInfoToTensorInfo(type_info, &tinfo);
        if (st) {
            api->ReleaseStatus(st);
            api->ReleaseTypeInfo(type_info);
            return false;
        }
        ONNXTensorElementDataType elem = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        st = api->GetTensorElementType(tinfo, &elem);
        if (st) {
            api->ReleaseStatus(st);
            api->ReleaseTypeInfo(type_info);
            return false;
        }
        size_t rank = 0;
        st = api->GetDimensionsCount(tinfo, &rank);
        if (st) {
            api->ReleaseStatus(st);
            api->ReleaseTypeInfo(type_info);
            return false;
        }
        std::vector<int64_t> dims(rank);
        if (rank != 0) {
            st = api->GetDimensions(tinfo, dims.data(), rank);
            if (st) {
                api->ReleaseStatus(st);
                api->ReleaseTypeInfo(type_info);
                return false;
            }
        }
        api->ReleaseTypeInfo(type_info);
        out->qnn_dtype = qnn_dtype_from_ort(elem);
        out->dims = std::move(dims);
        return true;
    }
    return false;
}

static std::vector<InputCandidate> generate_compat_candidates(const DecodedInputTensor& in, InputCompatMode mode) {
    std::vector<InputCandidate> out;
    if (in.incoming_qnn_dtype == in.expected.qnn_dtype && in.incoming_dims == in.expected.dims) {
        out.push_back(make_raw_candidate(in));
    }
    if (mode == InputCompatMode::Strict) {
        if (out.empty()) {
            out.push_back(make_raw_candidate(in));
        }
        return out;
    }

    if (is_float_nchw_image(in.expected.qnn_dtype, in.expected.dims) &&
        in.incoming_qnn_dtype == 0x0232 &&
        in.incoming_dims == in.expected.dims &&
        static_cast<uint64_t>(in.expected.dims[2]) * static_cast<uint64_t>(in.expected.dims[3]) * 3ull * sizeof(float) == in.blob_size) {
        InputCandidate rgb;
        rgb.tag = "f32_hwc_rgb_to_chw";
        rgb.qnn_dtype = 0x0232;
        rgb.dims = in.expected.dims;
        rgb.bytes = rewrite_f32_hwc_to_chw_bytes(reinterpret_cast<const float*>(in.blob), in.expected.dims[2], in.expected.dims[3], false);
        out.push_back(std::move(rgb));

        InputCandidate bgr;
        bgr.tag = "f32_hwc_bgr_to_chw";
        bgr.qnn_dtype = 0x0232;
        bgr.dims = in.expected.dims;
        bgr.bytes = rewrite_f32_hwc_to_chw_bytes(reinterpret_cast<const float*>(in.blob), in.expected.dims[2], in.expected.dims[3], true);
        out.push_back(std::move(bgr));
    }
    if (mode == InputCompatMode::AutoLayoutOnly) {
        if (out.empty()) {
            out.push_back(make_raw_candidate(in));
        }
        return out;
    }

    if (is_float_nchw_image(in.expected.qnn_dtype, in.expected.dims)) {
        const int64_t h = in.expected.dims[2];
        const int64_t w = in.expected.dims[3];
        if (is_u8_hwc_image(in.incoming_qnn_dtype, in.incoming_dims) && in.incoming_dims[0] == h && in.incoming_dims[1] == w) {
            InputCandidate rgb;
            rgb.tag = "u8_hwc_rgb_to_f32_chw";
            rgb.qnn_dtype = 0x0232;
            rgb.dims = in.expected.dims;
            rgb.bytes = rewrite_u8_hwc_to_f32_chw_bytes(in.blob, h, w, false);
            out.push_back(std::move(rgb));

            InputCandidate bgr;
            bgr.tag = "u8_hwc_bgr_to_f32_chw";
            bgr.qnn_dtype = 0x0232;
            bgr.dims = in.expected.dims;
            bgr.bytes = rewrite_u8_hwc_to_f32_chw_bytes(in.blob, h, w, true);
            out.push_back(std::move(bgr));
        } else if (is_u8_nhwc_image(in.incoming_qnn_dtype, in.incoming_dims) && in.incoming_dims[1] == h && in.incoming_dims[2] == w) {
            const uint8_t* base = in.blob;
            InputCandidate rgb;
            rgb.tag = "u8_nhwc_rgb_to_f32_chw";
            rgb.qnn_dtype = 0x0232;
            rgb.dims = in.expected.dims;
            rgb.bytes = rewrite_u8_hwc_to_f32_chw_bytes(base, h, w, false);
            out.push_back(std::move(rgb));

            InputCandidate bgr;
            bgr.tag = "u8_nhwc_bgr_to_f32_chw";
            bgr.qnn_dtype = 0x0232;
            bgr.dims = in.expected.dims;
            bgr.bytes = rewrite_u8_hwc_to_f32_chw_bytes(base, h, w, true);
            out.push_back(std::move(bgr));
        } else if (is_f32_hwc_image(in.incoming_qnn_dtype, in.incoming_dims) && in.incoming_dims[0] == h && in.incoming_dims[1] == w) {
            InputCandidate rgb;
            rgb.tag = "f32_hwc_rgb_to_chw";
            rgb.qnn_dtype = 0x0232;
            rgb.dims = in.expected.dims;
            rgb.bytes = rewrite_f32_hwc_to_chw_bytes(reinterpret_cast<const float*>(in.blob), h, w, false);
            out.push_back(std::move(rgb));

            InputCandidate bgr;
            bgr.tag = "f32_hwc_bgr_to_chw";
            bgr.qnn_dtype = 0x0232;
            bgr.dims = in.expected.dims;
            bgr.bytes = rewrite_f32_hwc_to_chw_bytes(reinterpret_cast<const float*>(in.blob), h, w, true);
            out.push_back(std::move(bgr));
        }
    }

    if (out.empty()) {
        out.push_back(make_raw_candidate(in));
    }
    return out;
}

static const InputCandidate* find_candidate_by_tag(const std::vector<InputCandidate>& candidates, const std::string& tag) {
    if (tag.empty()) return nullptr;
    for (const auto& candidate : candidates) {
        if (candidate.tag == tag) {
            return &candidate;
        }
    }
    return nullptr;
}

static void release_ort_values(const OrtApi* api, std::vector<OrtValue*>* values) {
    if (!api || !values) return;
    for (auto* v : *values) {
        if (v) api->ReleaseValue(v);
    }
    values->clear();
}

static bool build_input_values(const OrtApi* api,
                               OrtMemoryInfo* meminfo,
                               const std::vector<const char*>& input_names,
                               const std::vector<InputCandidate>& candidates,
                               std::vector<const char*>* selected_input_names,
                               std::vector<OrtValue*>* input_values) {
    if (!api || !meminfo || !selected_input_names || !input_values) return false;
    if (input_names.size() != candidates.size()) return false;

    selected_input_names->clear();
    input_values->clear();
    selected_input_names->reserve(input_names.size());
    input_values->reserve(candidates.size());

    for (size_t i = 0; i < candidates.size(); ++i) {
        const auto& c = candidates[i];
        const ONNXTensorElementDataType ort_dtype = ort_dtype_from_qnn(c.qnn_dtype);
        if (ort_dtype == ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED) {
            LOG(ERROR) << "qnn-rpc-onnx: unsupported qnn dtype 0x" << std::hex << c.qnn_dtype
                       << std::dec << " for input candidate=" << c.tag;
            release_ort_values(api, input_values);
            selected_input_names->clear();
            return false;
        }
        OrtValue* v = nullptr;
        void* data_ptr = c.bytes.empty() ? nullptr : const_cast<uint8_t*>(c.bytes.data());
        OrtStatus* st = api->CreateTensorWithDataAsOrtValue(meminfo,
                                                            data_ptr,
                                                            c.bytes.size(),
                                                            c.dims.data(),
                                                            c.dims.size(),
                                                            ort_dtype,
                                                            &v);
        if (st) {
            const char* msg = api->GetErrorMessage(st);
            LOG(ERROR) << "qnn-rpc-onnx: CreateTensorWithDataAsOrtValue(candidate=" << c.tag
                       << ") failed: " << (msg ? msg : "");
            api->ReleaseStatus(st);
            release_ort_values(api, input_values);
            selected_input_names->clear();
            return false;
        }
        selected_input_names->push_back(input_names[i]);
        input_values->push_back(v);
    }
    return true;
}

static double score_output_values(const OrtApi* api, const std::vector<OrtValue*>& outputs) {
    if (!api || outputs.empty() || outputs[0] == nullptr) {
        return -std::numeric_limits<double>::infinity();
    }

    void* ptr = nullptr;
    OrtStatus* st = api->GetTensorMutableData(outputs[0], &ptr);
    if (st) {
        api->ReleaseStatus(st);
        return -std::numeric_limits<double>::infinity();
    }

    OrtTensorTypeAndShapeInfo* info = nullptr;
    st = api->GetTensorTypeAndShape(outputs[0], &info);
    if (st) {
        api->ReleaseStatus(st);
        return -std::numeric_limits<double>::infinity();
    }

    ONNXTensorElementDataType elem = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    st = api->GetTensorElementType(info, &elem);
    if (st || elem != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        if (st) api->ReleaseStatus(st);
        api->ReleaseTensorTypeAndShapeInfo(info);
        return -std::numeric_limits<double>::infinity();
    }

    size_t elem_count = 0;
    st = api->GetTensorShapeElementCount(info, &elem_count);
    if (st || elem_count == 0) {
        if (st) api->ReleaseStatus(st);
        api->ReleaseTensorTypeAndShapeInfo(info);
        return -std::numeric_limits<double>::infinity();
    }

    size_t rank = 0;
    st = api->GetDimensionsCount(info, &rank);
    std::vector<int64_t> dims(rank);
    if (!st && rank != 0) {
        st = api->GetDimensions(info, dims.data(), rank);
    }
    api->ReleaseTensorTypeAndShapeInfo(info);
    if (st) {
        api->ReleaseStatus(st);
        return -std::numeric_limits<double>::infinity();
    }

    const float* f = reinterpret_cast<const float*>(ptr);
    if (rank == 3 && dims.size() == 3 && dims[0] == 1 && dims[1] > 0 && dims[2] > 0) {
        if (dims[2] >= 5) {
            // Layout [1, N, 6]: score is the 5th element in each detection row.
            const size_t rows = static_cast<size_t>(dims[1]);
            const size_t cols = static_cast<size_t>(dims[2]);
            float best = f[4];
            for (size_t row = 0; row < rows; ++row) {
                best = std::max(best, f[row * cols + 4]);
            }
            return static_cast<double>(best);
        }
        if (dims[1] >= 5) {
            // Layout [1, 6, N]: score is channel 4.
            const size_t channels = static_cast<size_t>(dims[1]);
            const size_t cols = static_cast<size_t>(dims[2]);
            const size_t score_channel = 4;
            const float* scores = f + score_channel * cols;
            float best = scores[0];
            for (size_t i = 1; i < cols; ++i) best = std::max(best, scores[i]);
            return static_cast<double>(best);
        }
    }

    float best = f[0];
    for (size_t i = 1; i < elem_count; ++i) best = std::max(best, f[i]);
    return static_cast<double>(best);
}

static void apply_ort_session_options(const OrtApi* api, OrtSessionOptions* opts, const std::string* ep_override);

static ONNXTensorElementDataType ort_dtype_from_qnn(uint32_t qnn_dtype) {
    switch (qnn_dtype) {
        case 0x0232:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
        case 0x0216:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16;
        case 0x0508:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL;
        case 0x0016:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16;
        case 0x0032:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32;
        case 0x0064:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64;
        case 0x0108:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8;
        case 0x0008:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8;
        default:
            return ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    }
}

static size_t ort_elem_size(ONNXTensorElementDataType t) {
    switch (t) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return 4;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
            return 2;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
            return 1;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            return 2;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            return 4;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return 8;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            return 1;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            return 1;
        default:
            return 1;
    }
}

class OrtRuntime {
public:
    static OrtRuntime& Get() {
        static OrtRuntime rt;
        return rt;
    }

    bool ok() const { return api_ != nullptr && env_ != nullptr; }

    const OrtApi* api() const { return api_; }
    OrtEnv* env() const { return env_; }
    void* handle() const { return handle_; }
    OrtMemoryInfo* cpuMemInfo() const { return cpu_meminfo_; }
    bool usingCuda() const { return using_cuda_; }
    bool usingDml() const { return using_dml_; }
    static bool SupportsDmlEpProbe(void* handle, const OrtApi* api, std::string* err_out) {
        return supportsDmlEp(handle, api, err_out);
    }

    void logErrorOnce() const {
        bool expected = false;
        if (logged_.compare_exchange_strong(expected, true)) {
            if (!error_.empty()) {
                LOG(ERROR) << error_;
            }
        }
    }

private:
#if !defined(_WIN32)
    static bool isDir(const std::string& path) {
        struct stat st {};
        if (stat(path.c_str(), &st) != 0) return false;
        return S_ISDIR(st.st_mode);
    }

    static void appendOrtFromPrebuilt(const std::string& module_dir, std::vector<std::string>* out) {
        if (!out) return;
        if (module_dir.empty()) return;
        std::string dir = module_dir;
        if (dir.back() != '/') dir.push_back('/');
        const std::string objs_dir = dir + "../";
        const std::vector<std::string> roots = {
                objs_dir + "onnxruntime-prebuilt/",
                objs_dir + "../onnxruntime-prebuilt/",
        };

        for (const auto& root : roots) {
            if (!isDir(root)) continue;
            DIR* d = opendir(root.c_str());
            if (!d) continue;
            for (dirent* e = readdir(d); e; e = readdir(d)) {
                if (!e->d_name || e->d_name[0] == '.') continue;
                std::string name(e->d_name);
#if defined(__APPLE__)
                if (name.rfind("onnxruntime-osx-", 0) != 0) continue;
                const std::string libdir = root + name + "/lib/";
                if (!isDir(libdir)) continue;
                DIR* ld = opendir(libdir.c_str());
                if (!ld) continue;
                for (dirent* le = readdir(ld); le; le = readdir(ld)) {
                    if (!le->d_name) continue;
                    std::string fn(le->d_name);
                    if (fn.rfind("libonnxruntime", 0) != 0) continue;
                    if (fn.size() < 6 || fn.find(".dylib") == std::string::npos) continue;
                    out->push_back(libdir + fn);
                }
                closedir(ld);
#else
                if (name.rfind("onnxruntime-linux-", 0) != 0) continue;
                const std::string libdir = root + name + "/lib/";
                if (!isDir(libdir)) continue;
                DIR* ld = opendir(libdir.c_str());
                if (!ld) continue;
                for (dirent* le = readdir(ld); le; le = readdir(ld)) {
                    if (!le->d_name) continue;
                    std::string fn(le->d_name);
                    if (fn.rfind("libonnxruntime", 0) != 0) continue;
                    if (fn.size() < 3 || fn.find(".so") == std::string::npos) continue;
                    out->push_back(libdir + fn);
                }
                closedir(ld);
#endif
            }
            closedir(d);
        }
    }

#endif

    static void appendUnique(std::vector<std::string>* dst, const std::string& value) {
        if (value.empty()) return;
        if (std::find(dst->begin(), dst->end(), value) == dst->end()) {
            dst->push_back(value);
        }
    }

#if defined(_WIN32)
    static void appendWinBackendDirCandidate(std::vector<std::string>* dst, const char* epDirName) {
        const std::string exeDir = winGetExeDirUtf8();
        if (exeDir.empty() || !dst || !epDirName) return;
        const std::string lib64Dir = winJoinPath(exeDir, "lib64");
        const std::string epDir = winJoinPath(winJoinPath(lib64Dir, "onnx"), epDirName);
        appendUnique(dst, winJoinPath(epDir, "onnxruntime.dll"));
    }

    static std::string findDmlOrtCandidate(
            const std::vector<std::string>& candidates) {
        for (const auto& candidate : candidates) {
            std::string normalized = ascii_lower(candidate);
            std::replace(normalized.begin(), normalized.end(), '/', '\\');
            if (normalized.find("\\onnx\\directml\\onnxruntime.dll") !=
                        std::string::npos &&
                winIsExistingFile(candidate)) {
                return candidate;
            }
        }
        return {};
    }
#endif

    enum class ProbeKind { None, Cuda, Dml };

    static bool isLibraryLoadErrorWin(const std::string& err, bool probe_cuda, bool probe_dml,
                                      const std::string& cand, std::string* last_error,
                                      std::string* cuda_diag, std::string* dml_diag) {
#if defined(_WIN32)
        if (err.empty()) return false;
        if (last_error) *last_error = err;
        if (probe_cuda && cuda_diag && cuda_diag->empty()) {
            *cuda_diag = std::string("LoadLibrary(") + cand + ") failed: " + err;
        }
        if (probe_dml && dml_diag && dml_diag->empty()) {
            *dml_diag = std::string("LoadLibrary(") + cand + ") failed: " + err;
        }
        return true;
#else
        (void)err; (void)probe_cuda; (void)probe_dml; (void)cand;
        (void)last_error; (void)cuda_diag; (void)dml_diag;
        return false;
#endif
    }

    static bool isLibraryLoadErrorPosix(const char* err, bool probe_cuda, const std::string& cand,
                                        std::string* last_error, std::string* cuda_diag) {
#if !defined(_WIN32)
        if (!err || !*err) return false;
        if (last_error) *last_error = err;
        if (probe_cuda && cuda_diag && cuda_diag->empty()) {
            *cuda_diag = std::string("dlopen(") + cand + ") failed: " + err;
        }
        return true;
#else
        (void)err; (void)probe_cuda; (void)cand;
        (void)last_error; (void)cuda_diag;
        return false;
#endif
    }

    bool tryLoadRuntime(const std::vector<std::string>& candidates,
                        ProbeKind probe,
                        std::string& last_error,
                        std::string& cuda_diag,
                        std::string& dml_diag,
                        bool& using_cuda,
                        bool& using_dml) {
        const bool need_cuda = probe == ProbeKind::Cuda;
        const bool need_dml = probe == ProbeKind::Dml;
        for (const auto& cand : candidates) {
            void* h = openLibrary(cand.c_str());
            if (!h) {
#if defined(_WIN32)
                const std::string err = winLastErrorString();
                isLibraryLoadErrorWin(err, need_cuda, need_dml, cand,
                                      &last_error, &cuda_diag, &dml_diag);
#else
                const char* err = dlerror();
                isLibraryLoadErrorPosix(err, need_cuda, cand,
                                        &last_error, &cuda_diag);
#endif
                continue;
            }

            auto get_base = reinterpret_cast<const OrtApiBase* (*)()>(loadSymbol(h, "OrtGetApiBase"));
            if (!get_base) {
#if defined(_WIN32)
                const std::string err = winLastErrorString();
                if (!err.empty()) last_error = err;
#else
                const char* err = dlerror();
                if (err) last_error = err;
#endif
                closeLibrary(h);
                continue;
            }

            const OrtApiBase* b = get_base();
            const OrtApi* api = nullptr;
            int api_ver = 0;
            if (b) {
                for (int v = ORT_API_VERSION; v >= 1; --v) {
                    api = b->GetApi(static_cast<uint32_t>(v));
                    if (api) {
                        api_ver = v;
                        break;
                    }
                }
            }
            if (!api) {
                last_error = "GetApi failed";
                closeLibrary(h);
                continue;
            }
            if (api_ver != ORT_API_VERSION && api_ver != 0) {
                if (last_error.empty()) {
                    last_error = "GetApi version fallback";
                }
            }

            if (need_cuda) {
                std::string ep_err;
                if (!supportsCudaEp(api, &ep_err)) {
                    if (cuda_diag.empty()) {
                        if (!ep_err.empty()) {
                            cuda_diag = std::string("loaded ") + cand + " but CUDA EP unavailable: " + ep_err;
                        } else {
                            cuda_diag = std::string("loaded ") + cand + " but CUDA EP unavailable";
                        }
                    }
                    closeLibrary(h);
                    continue;
                }
                using_cuda = true;
                using_dml = false;
            } else if (need_dml) {
                std::string ep_err;
                if (!supportsDmlEp(h, api, &ep_err)) {
                    if (dml_diag.empty()) {
                        if (!ep_err.empty()) {
                            dml_diag = std::string("loaded ") + cand + " but DML EP unavailable: " + ep_err;
                        } else {
                            dml_diag = std::string("loaded ") + cand + " but DML EP unavailable";
                        }
                    }
                    closeLibrary(h);
                    continue;
                }
                using_cuda = false;
                using_dml = true;
            } else {
                using_cuda = supportsCudaEp(api, nullptr);
#if defined(_WIN32)
                using_dml = supportsDmlEp(h, api, nullptr);
#else
                using_dml = false;
#endif
            }

            handle_ = h;
            api_ = api;
            using_cuda_ = using_cuda;
            using_dml_ = using_dml;
            return true;
        }
        return false;
    }

    OrtRuntime() {
        init();
    }

    static bool supportsCudaEp(const OrtApi* api, std::string* err_out) {
        if (!api) return false;
        if (!api->CreateSessionOptions) return false;
        if (!api->CreateCUDAProviderOptions) return false;
        if (!api->SessionOptionsAppendExecutionProvider_CUDA_V2) return false;
        if (!api->ReleaseCUDAProviderOptions) return false;

        OrtSessionOptions* opts = nullptr;
        OrtStatus* st = api->CreateSessionOptions(&opts);
        if (st) {
            if (err_out) {
                const char* msg = api->GetErrorMessage(st);
                *err_out = std::string("CreateSessionOptions failed: ") + (msg ? msg : "");
            }
            api->ReleaseStatus(st);
            return false;
        }

        OrtCUDAProviderOptionsV2* cuda_opts = nullptr;
        st = api->CreateCUDAProviderOptions(&cuda_opts);
        if (!st && cuda_opts) {
            st = api->SessionOptionsAppendExecutionProvider_CUDA_V2(opts, cuda_opts);
        }
        if (cuda_opts) api->ReleaseCUDAProviderOptions(cuda_opts);
        api->ReleaseSessionOptions(opts);

        if (!st) return true;
        if (err_out) {
            const char* msg = api->GetErrorMessage(st);
            *err_out = std::string(msg ? msg : "");
        }
        api->ReleaseStatus(st);
        return false;
    }

    static bool supportsDmlEp(void* handle, const OrtApi* api, std::string* err_out) {
#if !defined(_WIN32)
        (void)handle;
        (void)api;
        (void)err_out;
        return false;
#else
        if (!handle || !api) return false;
        if (!api->CreateSessionOptions || !api->ReleaseSessionOptions ||
            !api->DisableMemPattern || !api->SetSessionExecutionMode) {
            if (err_out) {
                *err_out = "required ORT DML session APIs are unavailable";
            }
            return false;
        }

        using AppendDmlFn = OrtStatus* (*)(OrtSessionOptions*, int);
        auto fn = reinterpret_cast<AppendDmlFn>(
                loadSymbol(handle, "OrtSessionOptionsAppendExecutionProvider_DML"));
        if (!fn) {
            fn = reinterpret_cast<AppendDmlFn>(
                    loadSymbol(handle, "SessionOptionsAppendExecutionProvider_DML"));
        }
        if (!fn) {
            if (err_out) {
                *err_out = "OrtSessionOptionsAppendExecutionProvider_DML symbol not found";
            }
            return false;
        }

        OrtSessionOptions* opts = nullptr;
        OrtStatus* st = api->CreateSessionOptions(&opts);
        if (st) {
            if (err_out) {
                const char* msg = api->GetErrorMessage(st);
                *err_out = std::string("CreateSessionOptions failed: ") + (msg ? msg : "");
            }
            api->ReleaseStatus(st);
            return false;
        }

        st = api->DisableMemPattern(opts);
        if (!st) {
            st = api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL);
        }
        if (!st) st = fn(opts, 0);
        api->ReleaseSessionOptions(opts);

        if (!st) return true;
        if (err_out) {
            const char* msg = api->GetErrorMessage(st);
            *err_out = std::string(msg ? msg : "");
        }
        api->ReleaseStatus(st);
        return false;
#endif
    }

    static std::vector<std::string> defaultOrtPathCandidatesFromModule() {
#if defined(_WIN32)
        std::vector<std::string> out;
        const std::string envOrt =
                std::getenv("QNN_RPC_ONNX_ORT_LIB") ? std::getenv("QNN_RPC_ONNX_ORT_LIB") : "";
        if (!envOrt.empty()) {
            out.push_back(envOrt);
        }
        const std::string exeDir = winGetExeDirUtf8();
        if (!exeDir.empty()) {
            const std::string lib64Dir = winJoinPath(exeDir, "lib64");
            const std::string onnxRoot = winJoinPath(lib64Dir, "onnx");
            const std::string onnxCudaDir = winJoinPath(onnxRoot, "cuda");
            const std::string onnxDmlDir = winJoinPath(onnxRoot, "directml");
            out.push_back(winJoinPath(onnxDmlDir, "onnxruntime.dll"));
            out.push_back(winJoinPath(onnxCudaDir, "onnxruntime.dll"));
            out.push_back(winJoinPath(lib64Dir, "onnxruntime.dll"));
            out.push_back(winJoinPath(exeDir, "onnxruntime.dll"));
        }
        std::vector<std::string> extraDirs;
        winAppendSearchDirsFromEnv(&extraDirs);
        for (const auto& dir : extraDirs) {
            out.push_back(winJoinPath(dir, "onnxruntime.dll"));
        }
        return out;
#else
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void*>(&OrtRuntime::Get), &info) == 0 || !info.dli_fname) {
#if defined(__APPLE__)
            return {"libonnxruntime.dylib"};
#else
            return {"libonnxruntime.so"};
#endif
        }
        std::string path(info.dli_fname);
        const auto pos = path.find_last_of('/');
        if (pos == std::string::npos) {
#if defined(__APPLE__)
            return {"libonnxruntime.dylib"};
#else
            return {"libonnxruntime.so"};
#endif
        }
        const std::string dir = path.substr(0, pos + 1);
        std::vector<std::string> out = {
#if defined(__APPLE__)
            dir + "libonnxruntime.dylib",
            dir + "../lib64/libonnxruntime.dylib",
            dir + "../../lib64/libonnxruntime.dylib",
            "libonnxruntime.dylib",
#else
            dir + "libonnxruntime.so",
            dir + "../lib64/libonnxruntime.so",
            dir + "../../lib64/libonnxruntime.so",
            "libonnxruntime.so",
#endif
        };
        appendOrtFromPrebuilt(dir, &out);
        return out;
#endif
    }

    void init() {
        const std::string requested_ep = resolve_ort_ep_request(nullptr);
        const std::string configured_ep = env_ort_ep_override();
        const bool prefer_cuda = requested_ep == "cuda";
        const bool prefer_dml = requested_ep == "dml";
        static std::atomic<bool> logged_cuda_diag{false};
        static std::atomic<bool> logged_cuda_to_dml_diag{false};
        static std::atomic<bool> logged_configured_ep{false};
        static std::atomic<bool> logged_dml_diag{false};

        std::vector<std::string> base = defaultOrtPathCandidatesFromModule();
        std::vector<std::string> cuda_candidates;
        std::vector<std::string> dml_candidates;
#if defined(_WIN32)
        if (prefer_cuda) {
            appendWinBackendDirCandidate(&cuda_candidates, "cuda");
        }
        if (prefer_cuda || prefer_dml) {
            appendWinBackendDirCandidate(&dml_candidates, "directml");
        }
#endif
        if (prefer_cuda) {
#if !defined(_WIN32) && defined(__APPLE__)
            for (const auto& c : base) {
                std::string cc = c;
                const auto pos = cc.find("libonnxruntime.dylib");
                if (pos != std::string::npos) {
                    cc.replace(pos, sizeof("libonnxruntime.dylib") - 1, "libonnxruntime_cuda.dylib");
                    appendUnique(&cuda_candidates, cc);
                }
            }
            appendUnique(&cuda_candidates, "libonnxruntime_cuda.dylib");
#elif !defined(_WIN32)
            for (const auto& c : base) {
                std::string cc = c;
                const auto pos = cc.find("libonnxruntime.so");
                if (pos != std::string::npos) {
                    cc.replace(pos, sizeof("libonnxruntime.so") - 1, "libonnxruntime_cuda.so");
                    appendUnique(&cuda_candidates, cc);
                }
            }
            appendUnique(&cuda_candidates, "libonnxruntime_cuda.so");
            appendUnique(&cuda_candidates, "libonnxruntime_cuda.so.1");
#endif
        }
        for (const auto& c : base) {
            appendUnique(&cuda_candidates, c);
            appendUnique(&dml_candidates, c);
        }

        std::string last_error;
        std::string cuda_diag;
        std::string dml_diag;
        bool using_cuda = false;
        bool using_dml = false;

#if defined(_WIN32)
        if (prefer_cuda) {
            const std::string dml_preload =
                    findDmlOrtCandidate(dml_candidates);
            if (!dml_preload.empty()) {
                dml_preload_handle_ = openLibrary(dml_preload.c_str());
                if (!dml_preload_handle_) {
                    LOG(WARNING)
                            << "qnn-rpc-onnx: failed to preload handtracking DML runtime: "
                            << dml_preload;
                }
            }
        }
#endif

        bool loaded = false;
        if (prefer_cuda) {
            loaded = tryLoadRuntime(cuda_candidates, ProbeKind::Cuda,
                                    last_error, cuda_diag, dml_diag,
                                    using_cuda, using_dml);
        }

#if defined(_WIN32)
        if (!loaded && prefer_cuda) {
            loaded = tryLoadRuntime(dml_candidates, ProbeKind::Dml,
                                    last_error, cuda_diag, dml_diag,
                                    using_cuda, using_dml);
            if (loaded) {
                bool expected = false;
                if (logged_cuda_to_dml_diag.compare_exchange_strong(expected, true)) {
                    const std::string& diag = !cuda_diag.empty() ? cuda_diag : last_error;
                    if (!diag.empty()) {
                        LOG(WARNING) << "qnn-rpc-onnx: default CUDA strategy unavailable, DML runtime active: "
                                     << diag;
                    } else {
                        LOG(WARNING) << "qnn-rpc-onnx: default CUDA strategy unavailable, DML runtime active";
                    }
                }
            }
        }
#endif

        if (!loaded && prefer_cuda) {
            bool expected = false;
            if (logged_cuda_diag.compare_exchange_strong(expected, true)) {
                if (!cuda_diag.empty()) {
                    LOG(WARNING) << "qnn-rpc-onnx: default CUDA strategy unavailable, falling back to CPU: "
                                 << cuda_diag;
                } else if (!last_error.empty()) {
                    LOG(WARNING) << "qnn-rpc-onnx: default CUDA strategy unavailable, falling back to CPU: "
                                 << last_error;
                } else {
                    LOG(WARNING) << "qnn-rpc-onnx: default CUDA strategy unavailable, falling back to CPU";
                }
            }
        }

        if (!loaded && prefer_dml) {
            loaded = tryLoadRuntime(dml_candidates, ProbeKind::Dml,
                                    last_error, cuda_diag, dml_diag,
                                    using_cuda, using_dml);
            if (!loaded) {
                bool expected = false;
                if (logged_dml_diag.compare_exchange_strong(expected, true)) {
                    if (!dml_diag.empty()) {
                        LOG(WARNING) << "qnn-rpc-onnx: default DML strategy unavailable, falling back to CPU: "
                                     << dml_diag;
                    } else if (!last_error.empty()) {
                        LOG(WARNING) << "qnn-rpc-onnx: default DML strategy unavailable, falling back to CPU: "
                                     << last_error;
                    } else {
                        LOG(WARNING) << "qnn-rpc-onnx: default DML strategy unavailable, falling back to CPU";
                    }
                }
            }
        }

        if (!loaded) {
            loaded = tryLoadRuntime(base, ProbeKind::None,
                                    last_error, cuda_diag, dml_diag,
                                    using_cuda, using_dml);
        }

        if (!loaded) {
            error_ = std::string("qnn-rpc-onnx: ORT load failed: ") + last_error;
            LOG(ERROR) << error_;
            return;
        }

        if (!configured_ep.empty()) {
            bool expected = false;
            if (logged_configured_ep.compare_exchange_strong(expected, true)) {
                LOG(INFO) << "qnn-rpc-onnx: configured ORT EP '" << configured_ep
                          << "', runtime active = " << ort_runtime_ep_label(using_cuda_, using_dml_);
            }
        }

        OrtStatus* st = api_->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "qnn_rpc_onnx", &env_);
        if (st) {
            const char* msg = api_->GetErrorMessage(st);
            error_ = std::string("qnn-rpc-onnx: CreateEnv failed: ") + (msg ? msg : "");
            api_->ReleaseStatus(st);
            LOG(ERROR) << error_;
            env_ = nullptr;
            closeLibrary(handle_);
            handle_ = nullptr;
            api_ = nullptr;
            return;
        }

        st = api_->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &cpu_meminfo_);
        if (st) {
            const char* msg = api_->GetErrorMessage(st);
            error_ = std::string("qnn-rpc-onnx: CreateCpuMemoryInfo failed: ") + (msg ? msg : "");
            api_->ReleaseStatus(st);
            LOG(ERROR) << error_;
            api_->ReleaseEnv(env_);
            env_ = nullptr;
            closeLibrary(handle_);
            handle_ = nullptr;
            api_ = nullptr;
            cpu_meminfo_ = nullptr;
            return;
        }
    }

    ~OrtRuntime() {
        if (api_ && cpu_meminfo_) api_->ReleaseMemoryInfo(cpu_meminfo_);
        if (api_ && env_) api_->ReleaseEnv(env_);
        if (handle_) closeLibrary(handle_);
        if (dml_preload_handle_) closeLibrary(dml_preload_handle_);
    }

    void* handle_ = nullptr;
    void* dml_preload_handle_ = nullptr;
    const OrtApi* api_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtMemoryInfo* cpu_meminfo_ = nullptr;
    std::string error_;
    bool using_cuda_ = false;
    bool using_dml_ = false;
    mutable std::atomic<bool> logged_{false};
};

static void apply_ort_session_options(const OrtApi* api, OrtSessionOptions* opts, const std::string* ep_override) {
    static std::atomic<bool> logged_cuda_fail{false};
    static std::atomic<bool> logged_dml_fail{false};
    static std::atomic<bool> logged_cuda_to_dml_fallback{false};
    static std::atomic<bool> logged_coreml_fail{false};

    const std::string ep = resolve_ort_ep_request(ep_override);
    if (ep == "cpu") return;

#if defined(__APPLE__)
    auto try_append_coreml = [&]() -> bool {
        auto& rt = OrtRuntime::Get();
        if (rt.handle()) {
            using AppendCoreMLFn = OrtStatus* (*)(OrtSessionOptions*, uint32_t);
            auto fn = reinterpret_cast<AppendCoreMLFn>(
                    loadSymbol(rt.handle(), "OrtSessionOptionsAppendExecutionProvider_CoreML"));
            if (fn) {
                OrtStatus* st = fn(opts, 0);
                if (!st) return true;
                const std::string msg = std::string(api->GetErrorMessage(st) ? api->GetErrorMessage(st) : "");
                api->ReleaseStatus(st);
                bool expected = false;
                if (logged_coreml_fail.compare_exchange_strong(expected, true)) {
                    LOG(WARNING) << "qnn-rpc-onnx: CoreML append failed: CoreML_API='" << msg << "'";
                }
                return false;
            }
        }

        if (!api->SessionOptionsAppendExecutionProvider) return false;
        const char* keys[] = {"ModelFormat"};
        const char* values[] = {"NeuralNetwork"};

        OrtStatus* st = api->SessionOptionsAppendExecutionProvider(opts, "CoreMLExecutionProvider", keys, values, 1);
        if (!st) return true;
        const std::string msg1 = std::string(api->GetErrorMessage(st) ? api->GetErrorMessage(st) : "");
        api->ReleaseStatus(st);

        st = api->SessionOptionsAppendExecutionProvider(opts, "CoreML", keys, values, 1);
        if (!st) return true;
        const std::string msg2 = std::string(api->GetErrorMessage(st) ? api->GetErrorMessage(st) : "");
        api->ReleaseStatus(st);

        bool expected = false;
        if (logged_coreml_fail.compare_exchange_strong(expected, true)) {
            LOG(WARNING) << "qnn-rpc-onnx: CoreML append failed: CoreMLExecutionProvider='" << msg1
                         << "' CoreML='" << msg2 << "'";
        }
        return false;
    };

    if (ep == "coreml") {
        if (try_append_coreml()) return;
    }
#endif

#if defined(_WIN32)
    auto try_append_dml = [&]() -> bool {
        auto& rt = OrtRuntime::Get();
        if (!rt.handle() || !api->DisableMemPattern || !api->SetSessionExecutionMode) return false;

        using AppendDmlFn = OrtStatus* (*)(OrtSessionOptions*, int);
        auto fn = reinterpret_cast<AppendDmlFn>(
                loadSymbol(rt.handle(), "OrtSessionOptionsAppendExecutionProvider_DML"));
        if (!fn) {
            fn = reinterpret_cast<AppendDmlFn>(
                    loadSymbol(rt.handle(), "SessionOptionsAppendExecutionProvider_DML"));
        }
        if (!fn) return false;

        OrtStatus* st = api->DisableMemPattern(opts);
        if (!st) {
            st = api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL);
        }
        if (!st) st = fn(opts, 0);
        if (!st) return true;

        bool expected = false;
        if (logged_dml_fail.compare_exchange_strong(expected, true)) {
            const char* msg = api->GetErrorMessage(st);
            LOG(WARNING) << "qnn-rpc-onnx: DML EP requested but unavailable: " << (msg ? msg : "");
        }
        api->ReleaseStatus(st);
        return false;
    };
#endif

    if (ep == "cuda" &&
        api->CreateCUDAProviderOptions &&
        api->SessionOptionsAppendExecutionProvider_CUDA_V2 &&
        api->ReleaseCUDAProviderOptions) {
        OrtCUDAProviderOptionsV2* cuda_opts = nullptr;
        OrtStatus* st = api->CreateCUDAProviderOptions(&cuda_opts);
        if (!st && cuda_opts) st = api->SessionOptionsAppendExecutionProvider_CUDA_V2(opts, cuda_opts);
        if (cuda_opts) api->ReleaseCUDAProviderOptions(cuda_opts);
        if (!st) return;
        const char* msg = api->GetErrorMessage(st);
        const std::string cuda_msg = std::string(msg ? msg : "");
        bool expected = false;
#if defined(_WIN32)
        if (try_append_dml()) {
            api->ReleaseStatus(st);
            expected = false;
            if (logged_cuda_to_dml_fallback.compare_exchange_strong(expected, true)) {
                LOG(WARNING) << "qnn-rpc-onnx: CUDA EP unavailable, DML fallback active: "
                             << cuda_msg;
            }
            return;
        }
#endif
        if (logged_cuda_fail.compare_exchange_strong(expected, true)) {
            LOG(WARNING) << "qnn-rpc-onnx: CUDA EP requested but unavailable: " << cuda_msg;
        }
        api->ReleaseStatus(st);
    }

#if defined(_WIN32)
    if (ep == "dml") {
        if (try_append_dml()) return;
    }
#endif

    if (api->SessionOptionsAppendExecutionProvider) {
        if (ep == "dml" || ep == "cuda" || ep == "coreml" || ep == "cpu") return;
        OrtStatus* st = api->SessionOptionsAppendExecutionProvider(opts, ep.c_str(), nullptr, nullptr, 0);
        if (st) api->ReleaseStatus(st);
    }
}

static std::vector<std::string> ort_providers_for_current_config(const std::string& ep_override) {
    const std::string ep =
            ep_override.empty() ? resolve_ort_ep_request(nullptr) : resolve_ort_ep_request(&ep_override);

    auto supports_cuda = [](const OrtApi* api) -> bool {
        if (!api) return false;
        if (!api->CreateSessionOptions) return false;
        if (!api->CreateCUDAProviderOptions) return false;
        if (!api->SessionOptionsAppendExecutionProvider_CUDA_V2) return false;
        if (!api->ReleaseCUDAProviderOptions) return false;

        OrtSessionOptions* opts = nullptr;
        OrtStatus* st = api->CreateSessionOptions(&opts);
        if (st) {
            api->ReleaseStatus(st);
            return false;
        }

        OrtCUDAProviderOptionsV2* cuda_opts = nullptr;
        st = api->CreateCUDAProviderOptions(&cuda_opts);
        if (!st && cuda_opts) {
            st = api->SessionOptionsAppendExecutionProvider_CUDA_V2(opts, cuda_opts);
        }
        if (cuda_opts) api->ReleaseCUDAProviderOptions(cuda_opts);
        api->ReleaseSessionOptions(opts);

        if (!st) return true;
        api->ReleaseStatus(st);
        return false;
    };

#if defined(_WIN32)
    auto supports_dml = [](const OrtApi* api) -> bool {
        auto& rt = OrtRuntime::Get();
        return OrtRuntime::SupportsDmlEpProbe(rt.handle(), api, nullptr);
    };
#endif

#if defined(__APPLE__)
    auto supports_coreml = [](const OrtApi* api) -> bool {
        if (!api) return false;
        if (!api->CreateSessionOptions) return false;
        auto& rt = OrtRuntime::Get();
        if (!rt.handle()) return false;
        using AppendCoreMLFn = OrtStatus* (*)(OrtSessionOptions*, uint32_t);
        auto fn = reinterpret_cast<AppendCoreMLFn>(loadSymbol(rt.handle(), "OrtSessionOptionsAppendExecutionProvider_CoreML"));
        if (!fn) return false;

        OrtSessionOptions* opts = nullptr;
        OrtStatus* st_create = api->CreateSessionOptions(&opts);
        if (st_create) {
            api->ReleaseStatus(st_create);
            return false;
        }

        OrtStatus* s = fn(opts, 0);
        bool ok = (s == nullptr);
        if (s) api->ReleaseStatus(s);
        api->ReleaseSessionOptions(opts);
        return ok;
    };
#endif

    std::vector<std::string> providers;
    if (ep == "cpu") {
        providers.push_back("CPUExecutionProvider");
        return providers;
    }

#if defined(__APPLE__)
    if (ep == "coreml") {
        auto& rt = OrtRuntime::Get();
        if (rt.ok() && supports_coreml(rt.api())) {
            providers.push_back("CoreMLExecutionProvider");
            providers.push_back("CPUExecutionProvider");
            return providers;
        }
        providers.push_back("CPUExecutionProvider");
        return providers;
    }
#endif

    if (ep == "cuda") {
        auto& rt = OrtRuntime::Get();
        if (rt.ok() && supports_cuda(rt.api())) {
            providers.push_back("CUDAExecutionProvider");
            providers.push_back("CPUExecutionProvider");
            return providers;
        }
#if defined(_WIN32)
        if (rt.ok() && supports_dml(rt.api())) {
            providers.push_back("DmlExecutionProvider");
            providers.push_back("CPUExecutionProvider");
            return providers;
        }
#endif
    }

#if defined(_WIN32)
    if (ep == "dml") {
        auto& rt = OrtRuntime::Get();
        if (rt.ok() && supports_dml(rt.api())) {
            providers.push_back("DmlExecutionProvider");
            providers.push_back("CPUExecutionProvider");
            return providers;
        }
    }
#endif

    providers.push_back("CPUExecutionProvider");
    return providers;
}

struct CachedSession {
    OrtSession* session = nullptr;
    std::vector<std::string> input_names;
    std::vector<std::string> output_names;
    std::vector<const char*> input_names_c;
    std::vector<const char*> output_names_c;
    std::vector<size_t> output_bytes;
    std::vector<ONNXTensorElementDataType> output_elem;
    std::unordered_map<std::string, InputLayoutCacheEntry> input_layout_cache;

    ~CachedSession() {
        if (session) {
            const OrtApi* api = OrtRuntime::Get().api();
            if (api) api->ReleaseSession(session);
        }
    }
};

struct SessionState {
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
    std::shared_ptr<CachedSession> cached;
#else
    OrtSession* session = nullptr;
#endif
    std::string ep;
    std::vector<uint8_t> model;
};

class QnnRpcOnnxPipe : public AndroidPipe {
public:
    QnnRpcOnnxPipe(void* hwPipe, Service* svc) : AndroidPipe(hwPipe, svc) {}
    ~QnnRpcOnnxPipe() override { clearState(); }

    void onGuestClose(PipeCloseReason reason) override {
        (void)reason;
        delete this;
    }

    unsigned onGuestPoll() const override {
        unsigned flags = PIPE_POLL_OUT;
        if (!tx_.empty()) {
            flags |= PIPE_POLL_IN;
        }
        return flags;
    }

    int onGuestSend(const AndroidPipeBuffer* buffers, int numBuffers, void** newPipePtr) override {
        (void)newPipePtr;
        size_t added = 0;
        for (int i = 0; i < numBuffers; ++i) {
            rx_.insert(rx_.end(), buffers[i].data, buffers[i].data + buffers[i].size);
            added += buffers[i].size;
        }
        processRx();
        return static_cast<int>(added);
    }

    int onGuestRecv(AndroidPipeBuffer* buffers, int numBuffers) override {
        if (tx_.empty()) {
            return PIPE_ERROR_AGAIN;
        }
        size_t written = 0;
        for (int i = 0; i < numBuffers && !tx_.empty(); ++i) {
            size_t n = std::min(tx_.size(), buffers[i].size);
            memcpy(buffers[i].data, tx_.data(), n);
            tx_.erase(tx_.begin(), tx_.begin() + n);
            written += n;
        }
        return static_cast<int>(written);
    }

    void onGuestWantWakeOn(int flags) override {
        wanted_wake_ = flags;
        if ((wanted_wake_ & PIPE_WAKE_READ) && !tx_.empty()) {
            signalWake(PIPE_WAKE_READ);
        }
        if (wanted_wake_ & PIPE_WAKE_WRITE) {
            signalWake(PIPE_WAKE_WRITE);
        }
    }

    bool processMessage(const std::vector<uint8_t>& request, std::vector<uint8_t>* reply) {
        if (!reply || request.size() < 16) {
            return false;
        }
        size_t off = 0;
        uint32_t magic = 0;
        uint32_t ver_op = 0;
        uint32_t status = 0;
        uint32_t plen = 0;
        if (!read_u32(request, &off, &magic) || !read_u32(request, &off, &ver_op) ||
            !read_u32(request, &off, &status) || !read_u32(request, &off, &plen)) {
            return false;
        }
        (void)status;
        if (magic != kMagic || request.size() != 16u + plen) {
            return false;
        }
        const uint16_t version = static_cast<uint16_t>((ver_op >> 16) & 0xffff);
        const uint16_t op = static_cast<uint16_t>(ver_op & 0xffff);
        if (version != kVersion) {
            return false;
        }
        std::vector<uint8_t> payload(request.begin() + 16, request.end());
        uint32_t reply_status = 0;
        std::vector<uint8_t> reply_payload;
        handle(static_cast<Op>(op), payload, &reply_status, &reply_payload);
        reply->clear();
        reply->reserve(16 + reply_payload.size());
        write_u32(reply, kMagic);
        write_u32(reply, (static_cast<uint32_t>(kVersion) << 16) | static_cast<uint32_t>(op));
        write_u32(reply, reply_status);
        write_u32(reply, static_cast<uint32_t>(reply_payload.size()));
        if (!reply_payload.empty()) {
            write_bytes(reply, reply_payload.data(), reply_payload.size());
        }
        return true;
    }

    bool saveState(std::vector<uint8_t>* out) {
        if (!out) {
            return false;
        }
        out->clear();
        write_u32(out, 1);

        std::lock_guard<std::mutex> lk(mu_);
        write_string(out, ep_override_);
        write_u64(out, next_id_.load());
        write_u32(out, static_cast<uint32_t>(sessions_.size()));
        for (const auto& kv : sessions_) {
            write_u64(out, kv.first);
            write_string(out, kv.second.ep);
            write_u64(out, kv.second.model.size());
            if (!kv.second.model.empty()) {
                write_bytes(out, kv.second.model.data(), kv.second.model.size());
            }
        }
        return true;
    }

    bool loadState(const std::vector<uint8_t>& in) {
        struct SavedSessionState {
            uint64_t id = 0;
            std::string ep;
            std::vector<uint8_t> model;
        };

        size_t off = 0;
        uint32_t version = 0;
        if (!read_u32(in, &off, &version) || version != 1) {
            return false;
        }

        std::string epOverride;
        uint64_t nextId = 0;
        uint32_t sessionCount = 0;
        if (!read_string(in, &off, &epOverride) ||
            !read_u64(in, &off, &nextId) ||
            !read_u32(in, &off, &sessionCount)) {
            return false;
        }

        std::vector<SavedSessionState> savedSessions;
        savedSessions.reserve(sessionCount);
        for (uint32_t i = 0; i < sessionCount; ++i) {
            SavedSessionState saved;
            uint64_t modelSize = 0;
            if (!read_u64(in, &off, &saved.id) ||
                !read_string(in, &off, &saved.ep) ||
                !read_u64(in, &off, &modelSize)) {
                return false;
            }
            const uint8_t* modelBytes = nullptr;
            if (!read_bytes(in, &off, static_cast<size_t>(modelSize), &modelBytes)) {
                return false;
            }
            saved.model.assign(modelBytes, modelBytes + static_cast<size_t>(modelSize));
            savedSessions.push_back(std::move(saved));
        }
        if (off != in.size()) {
            return false;
        }

        std::unordered_map<uint64_t, SessionState> restoredSessions;
        restoredSessions.reserve(savedSessions.size());
        for (const auto& saved : savedSessions) {
            SessionState state;
            state.ep = saved.ep;
            state.model = saved.model;
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
            std::string err;
            state.cached = getOrCreateSessionCached(
                    state.model.data(), state.model.size(), state.ep, &err);
            if (!state.cached) {
                LOG(ERROR) << "qnn-rpc-onnx: failed to restore cached session: " << err;
                return false;
            }
#else
            auto& rt = OrtRuntime::Get();
            if (!rt.ok()) {
                rt.logErrorOnce();
                return false;
            }
            std::string err;
            state.session = createOrtSessionFromArrayWithEp(
                    rt.api(), rt.env(), state.model.data(), state.model.size(),
                    state.ep.empty() ? nullptr : &state.ep, &err);
            if (!state.session && state.ep.empty()) {
                std::string cpu = "cpu";
                state.session = createOrtSessionFromArrayWithEp(
                        rt.api(), rt.env(), state.model.data(), state.model.size(), &cpu, &err);
            }
            if (!state.session) {
                LOG(ERROR) << "qnn-rpc-onnx: failed to restore session: " << err;
                return false;
            }
#endif
            restoredSessions.emplace(saved.id, std::move(state));
        }

        std::lock_guard<std::mutex> lk(mu_);
        clearStateLocked();
        sessions_ = std::move(restoredSessions);
        ep_override_ = std::move(epOverride);
        next_id_.store(nextId);
        rx_.clear();
        tx_.clear();
        wanted_wake_ = 0;
        return true;
    }

private:
    static std::string trim(const std::string& s) {
        size_t b = 0;
        while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
        size_t e = s.size();
        while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
        return s.substr(b, e - b);
    }

    static std::vector<std::string> splitTokens(const std::string& s) {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s) {
            if (c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                if (!cur.empty()) {
                    out.push_back(trim(cur));
                    cur.clear();
                }
                continue;
            }
            cur.push_back(c);
        }
        if (!cur.empty()) out.push_back(trim(cur));
        out.erase(std::remove_if(out.begin(), out.end(), [](const std::string& t) { return t.empty(); }), out.end());
        return out;
    }

    bool parseEpOverride(const std::string& raw, std::string* ep_out) {
        auto tokens = splitTokens(raw);
        if (tokens.size() != 1) return false;
        std::string ep = tokens[0];
        std::transform(ep.begin(), ep.end(), ep.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ep != "cpu" && ep != "cuda" && ep != "dml" && ep != "coreml" && ep != "gpu" && ep != "auto" && ep != "default") {
            return false;
        }
        if (ep_out) *ep_out = ep;
        return true;
    }

#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
    static uint64_t fnv1a64(const uint8_t* p, size_t n) {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) {
            h ^= static_cast<uint64_t>(p[i]);
            h *= 1099511628211ull;
        }
        return h;
    }

    static std::string cacheKeyForModel(const uint8_t* model, size_t size, const std::string& ep) {
        uint64_t h = fnv1a64(model, size);
        std::string k;
        k.reserve(ep.size() + 1 + 32);
        k.append(ep);
        k.push_back(':');
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%016llx_%zu", static_cast<unsigned long long>(h), size);
        k.append(buf);
        return k;
    }
#endif

    static bool skip_string(const std::vector<uint8_t>& in, size_t* off) {
        uint32_t n = 0;
        if (!read_u32(in, off, &n)) return false;
        if (*off + n > in.size()) return false;
        *off += n;
        return true;
    }

    static OrtSession* createOrtSessionFromArrayWithEp(const OrtApi* api,
                                                       OrtEnv* env,
                                                       const uint8_t* model,
                                                       size_t size,
                                                       const std::string* ep_override,
                                                       std::string* err_out) {
        OrtSessionOptions* opts = nullptr;
        OrtStatus* st = api->CreateSessionOptions(&opts);
        if (st) {
            const char* msg = api->GetErrorMessage(st);
            if (err_out) *err_out = std::string(msg ? msg : "");
            LOG(ERROR) << "qnn-rpc-onnx: CreateSessionOptions failed: " << (msg ? msg : "");
            api->ReleaseStatus(st);
            return nullptr;
        }

        apply_ort_session_options(api, opts, ep_override);
        OrtSession* sess = nullptr;
        st = api->CreateSessionFromArray(env, model, size, opts, &sess);
        api->ReleaseSessionOptions(opts);
        if (st) {
            const char* msg = api->GetErrorMessage(st);
            if (err_out) *err_out = std::string(msg ? msg : "");
            LOG(ERROR) << "qnn-rpc-onnx: CreateSessionFromArray failed: " << (msg ? msg : "");
            api->ReleaseStatus(st);
            return nullptr;
        }
        return sess;
    }

#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
    static std::shared_ptr<CachedSession> getOrCreateSessionCached(const uint8_t* model,
                                                                   size_t size,
                                                                   const std::string& ep,
                                                                   std::string* err_out) {
        static std::mutex mu;
        static std::unordered_map<std::string, std::weak_ptr<CachedSession>> cache;
        const std::string key = cacheKeyForModel(model, size, ep);
        {
            std::lock_guard<std::mutex> lk(mu);
            auto it = cache.find(key);
            if (it != cache.end()) {
                if (auto sp = it->second.lock()) {
                    return sp;
                }
            }
        }

        auto& rt = OrtRuntime::Get();
        if (!rt.ok()) {
            rt.logErrorOnce();
            if (err_out) *err_out = "ORT runtime not OK";
            return nullptr;
        }

        std::string err;
        OrtSession* sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, ep.empty() ? nullptr : &ep, &err);
        if (!sess && ep.empty()) {
            std::string cpu = "cpu";
            sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, &cpu, &err);
        }
        if (!sess) {
            if (err_out) *err_out = err;
            return nullptr;
        }

        auto cs = std::make_shared<CachedSession>();
        cs->session = sess;
        {
            OrtAllocator* alloc = nullptr;
            OrtStatus* st = rt.api()->GetAllocatorWithDefaultOptions(&alloc);
            if (st) {
                rt.api()->ReleaseStatus(st);
                if (err_out) *err_out = "GetAllocatorWithDefaultOptions failed";
                return nullptr;
            }

            size_t in_count = 0;
            st = rt.api()->SessionGetInputCount(sess, &in_count);
            if (st) {
                rt.api()->ReleaseStatus(st);
                if (err_out) *err_out = "SessionGetInputCount failed";
                return nullptr;
            }
            cs->input_names.reserve(in_count);
            cs->input_names_c.reserve(in_count);
            for (size_t i = 0; i < in_count; ++i) {
                char* name = nullptr;
                st = rt.api()->SessionGetInputName(sess, i, alloc, &name);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    if (err_out) *err_out = "SessionGetInputName failed";
                    return nullptr;
                }
                cs->input_names.emplace_back(name ? name : "");
                rt.api()->AllocatorFree(alloc, name);
            }
            for (auto& s : cs->input_names) cs->input_names_c.push_back(s.c_str());

            size_t out_count = 0;
            st = rt.api()->SessionGetOutputCount(sess, &out_count);
            if (st) {
                rt.api()->ReleaseStatus(st);
                if (err_out) *err_out = "SessionGetOutputCount failed";
                return nullptr;
            }
            cs->output_names.reserve(out_count);
            cs->output_names_c.reserve(out_count);
            cs->output_bytes.reserve(out_count);
            cs->output_elem.reserve(out_count);
            for (size_t i = 0; i < out_count; ++i) {
                char* name = nullptr;
                st = rt.api()->SessionGetOutputName(sess, i, alloc, &name);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    if (err_out) *err_out = "SessionGetOutputName failed";
                    return nullptr;
                }
                cs->output_names.emplace_back(name ? name : "");
                rt.api()->AllocatorFree(alloc, name);

                OrtTypeInfo* type_info = nullptr;
                st = rt.api()->SessionGetOutputTypeInfo(sess, i, &type_info);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    if (err_out) *err_out = "SessionGetOutputTypeInfo failed";
                    return nullptr;
                }
                const OrtTensorTypeAndShapeInfo* tinfo = nullptr;
                st = rt.api()->CastTypeInfoToTensorInfo(type_info, &tinfo);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    rt.api()->ReleaseTypeInfo(type_info);
                    if (err_out) *err_out = "CastTypeInfoToTensorInfo failed";
                    return nullptr;
                }
                ONNXTensorElementDataType elem = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
                st = rt.api()->GetTensorElementType(tinfo, &elem);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    rt.api()->ReleaseTypeInfo(type_info);
                    if (err_out) *err_out = "GetTensorElementType failed";
                    return nullptr;
                }
                size_t elem_count = 0;
                st = rt.api()->GetTensorShapeElementCount(tinfo, &elem_count);
                if (st) {
                    rt.api()->ReleaseStatus(st);
                    rt.api()->ReleaseTypeInfo(type_info);
                    if (err_out) *err_out = "GetTensorShapeElementCount failed";
                    return nullptr;
                }
                rt.api()->ReleaseTypeInfo(type_info);
                cs->output_elem.push_back(elem);
                cs->output_bytes.push_back(elem_count * ort_elem_size(elem));
            }
            for (auto& s : cs->output_names) cs->output_names_c.push_back(s.c_str());
        }

        {
            std::lock_guard<std::mutex> lk(mu);
            cache[key] = cs;
        }
        return cs;
    }
#endif

    void processRx() {
        while (true) {
            if (rx_.size() < 16) {
                break;
            }
            size_t off = 0;
            uint32_t magic = 0;
            uint32_t ver_op = 0;
            uint32_t status = 0;
            uint32_t plen = 0;
            if (!read_u32(rx_, &off, &magic) || !read_u32(rx_, &off, &ver_op) || !read_u32(rx_, &off, &status) ||
                !read_u32(rx_, &off, &plen)) {
                rx_.clear();
                break;
            }
            if (magic != kMagic) {
                rx_.clear();
                break;
            }
            uint16_t version = static_cast<uint16_t>((ver_op >> 16) & 0xffff);
            uint16_t op = static_cast<uint16_t>(ver_op & 0xffff);
            (void)status;
            if (version != kVersion) {
                rx_.clear();
                break;
            }
            if (rx_.size() < 16 + plen) {
                break;
            }
            std::vector<uint8_t> payload;
            payload.assign(rx_.begin() + 16, rx_.begin() + 16 + plen);
            rx_.erase(rx_.begin(), rx_.begin() + 16 + plen);

            uint32_t reply_status = 0;
            std::vector<uint8_t> reply_payload;
            handle(static_cast<Op>(op), payload, &reply_status, &reply_payload);

            std::vector<uint8_t> reply;
            reply.reserve(16 + reply_payload.size());
            write_u32(&reply, kMagic);
            write_u32(&reply, (static_cast<uint32_t>(kVersion) << 16) | static_cast<uint32_t>(op));
            write_u32(&reply, reply_status);
            write_u32(&reply, static_cast<uint32_t>(reply_payload.size()));
            if (!reply_payload.empty()) {
                write_bytes(&reply, reply_payload.data(), reply_payload.size());
            }
            const bool was_empty = tx_.empty();
            tx_.insert(tx_.end(), reply.begin(), reply.end());
            if (was_empty && !tx_.empty()) {
                signalWake(PIPE_WAKE_READ);
            }
        }
    }

    void handle(Op op, const std::vector<uint8_t>& payload, uint32_t* status, std::vector<uint8_t>* out) {
        if (!isEnabled()) {
            *status = 2;
            return;
        }

        switch (op) {
            case Op::kHello: {
                *status = 0;
                return;
            }
            case Op::kOrtGetProviders: {
                std::string ep;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    ep = ep_override_;
                }
                const auto providers = ort_providers_for_current_config(ep);
                write_u32(out, static_cast<uint32_t>(providers.size()));
                for (const auto& p : providers) {
                    write_string(out, p);
                }
                *status = 0;
                return;
            }
            case Op::kOrtSetEp: {
                size_t off = 0;
                std::string ep;
                if (!read_string(payload, &off, &ep)) {
                    *status = 1;
                    return;
                }
                std::string parsed;
                if (!parseEpOverride(ep, &parsed)) {
                    *status = 1;
                    return;
                }
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    ep_override_ = parsed;
                }
                *status = 0;
                return;
            }
            case Op::kBackendCreate:
            case Op::kDeviceCreate: {
                uint64_t id = next_id_.fetch_add(1);
                write_u64(out, id);
                *status = 0;
                return;
            }
            case Op::kBackendFree:
            case Op::kDeviceFree: {
                *status = 0;
                return;
            }
            case Op::kContextFree: {
                size_t off = 0;
                uint64_t id = 0;
                if (!read_u64(payload, &off, &id)) {
                    *status = 1;
                    return;
                }
                freeSession(id);
                *status = 0;
                return;
            }
            case Op::kContextCreateFromBinary: {
                size_t off = 0;
                uint64_t backend = 0;
                uint64_t device = 0;
                uint64_t model_size = 0;
                if (!read_u64(payload, &off, &backend) || !read_u64(payload, &off, &device) ||
                    !read_u64(payload, &off, &model_size)) {
                    *status = 1;
                    return;
                }
                (void)backend;
                (void)device;
                const uint8_t* model = nullptr;
                if (!read_bytes(payload, &off, static_cast<size_t>(model_size), &model)) {
                    *status = 1;
                    return;
                }
                uint64_t ctx_id = createSession(model, static_cast<size_t>(model_size));
                if (ctx_id == 0) {
                    *status = 1;
                    return;
                }
                write_u64(out, ctx_id);
                *status = 0;
                return;
            }
            case Op::kGraphRetrieve: {
                size_t off = 0;
                uint64_t ctx_id = 0;
                std::string graph_name;
                if (!read_u64(payload, &off, &ctx_id) || !read_string(payload, &off, &graph_name)) {
                    *status = 1;
                    return;
                }
                (void)graph_name;
                write_u64(out, ctx_id);
                *status = 0;
                return;
            }
            case Op::kSystemContextGetBinaryInfo: {
                size_t off = 0;
                uint64_t model_size = 0;
                if (!read_u64(payload, &off, &model_size)) {
                    *status = 1;
                    return;
                }
                const uint8_t* model = nullptr;
                if (!read_bytes(payload, &off, static_cast<size_t>(model_size), &model)) {
                    *status = 1;
                    return;
                }
                if (!getBinaryInfo(model, static_cast<size_t>(model_size), out)) {
                    *status = 1;
                    return;
                }
                *status = 0;
                return;
            }
            case Op::kGraphExecute: {
                size_t off = 0;
                uint64_t graph_id = 0;
                if (!read_u64(payload, &off, &graph_id)) {
                    *status = 1;
                    return;
                }
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
                auto cs = getCachedSession(graph_id);
                if (!cs || !cs->session) {
                    *status = 1;
                    return;
                }
                if (!runGraph(cs.get(), payload, off, out)) {
                    *status = 1;
                    return;
                }
#else
                SessionState* ss = getSession(graph_id);
                if (!ss || !ss->session) {
                    *status = 1;
                    return;
                }
                if (!runGraph(ss->session, payload, off, out)) {
                    *status = 1;
                    return;
                }
#endif
                *status = 0;
                return;
            }
            default: {
                *status = 2;
                return;
            }
        }
    }

    static bool isEnabled() { return true; }

    uint64_t createSession(const uint8_t* model, size_t size) {
        std::string ep;
        {
            std::lock_guard<std::mutex> lk(mu_);
            ep = ep_override_;
        }
        uint64_t id = next_id_.fetch_add(1);
        std::string err;
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
        auto cs = getOrCreateSessionCached(model, size, ep, &err);
        if (!cs) {
            LOG(ERROR) << "qnn-rpc-onnx: CreateSessionFromArray failed: " << err;
            return 0;
        }
        std::lock_guard<std::mutex> lk(mu_);
        auto& state = sessions_[id];
        state.cached = cs;
        state.ep = ep;
        state.model.assign(model, model + size);
#else
        auto& rt = OrtRuntime::Get();
        if (!rt.ok()) {
            rt.logErrorOnce();
            return 0;
        }
        OrtSession* sess =
                createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, ep.empty() ? nullptr : &ep, &err);
        if (!sess && ep.empty()) {
            std::string cpu = "cpu";
            sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, &cpu, &err);
        }
        if (!sess) {
            LOG(ERROR) << "qnn-rpc-onnx: CreateSessionFromArray failed: " << err;
            return 0;
        }
        std::lock_guard<std::mutex> lk(mu_);
        auto& state = sessions_[id];
        state.session = sess;
        state.ep = ep;
        state.model.assign(model, model + size);
#endif
        return id;
    }


#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
    std::shared_ptr<CachedSession> getCachedSession(uint64_t id) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return nullptr;
        return it->second.cached;
    }
#else
    SessionState* getSession(uint64_t id) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return nullptr;
        return &it->second;
    }
#endif

    void freeSession(uint64_t id) {
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = sessions_.find(id);
            if (it == sessions_.end()) return;
            sessions_.erase(it);
        }
#else
        OrtSession* sess = nullptr;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = sessions_.find(id);
            if (it == sessions_.end()) return;
            sess = it->second.session;
            sessions_.erase(it);
        }
        if (sess) {
            auto* api = OrtRuntime::Get().api();
            if (api) api->ReleaseSession(sess);
        }
#endif
    }

    void clearState() {
        std::lock_guard<std::mutex> lk(mu_);
        clearStateLocked();
    }

    void clearStateLocked() {
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
        sessions_.clear();
#else
        auto* api = OrtRuntime::Get().api();
        for (auto& kv : sessions_) {
            if (api && kv.second.session) {
                api->ReleaseSession(kv.second.session);
            }
        }
        sessions_.clear();
#endif
        ep_override_.clear();
        next_id_.store(1);
        rx_.clear();
        tx_.clear();
        wanted_wake_ = 0;
    }

    bool getBinaryInfo(const uint8_t* model, size_t size, std::vector<uint8_t>* out) {
        auto& rt = OrtRuntime::Get();
        if (!rt.ok()) {
            rt.logErrorOnce();
            return false;
        }
        std::string err;
        std::string cpu = "cpu";
        OrtSession* sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, &cpu, &err);
        if (!sess) {
            std::string ep;
            {
                std::lock_guard<std::mutex> lk(mu_);
                ep = ep_override_;
            }
            if (!ep.empty()) {
                sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, &ep, &err);
            } else {
                sess = createOrtSessionFromArrayWithEp(rt.api(), rt.env(), model, size, nullptr, &err);
            }
        }
        if (!sess) {
            LOG(ERROR) << "qnn-rpc-onnx: binaryInfo CreateSessionFromArray failed: " << err;
            return false;
        }

        write_string(out, "graph_0");
        if (!writeIo(rt.api(), sess, true, out)) {
            rt.api()->ReleaseSession(sess);
            return false;
        }
        if (!writeIo(rt.api(), sess, false, out)) {
            rt.api()->ReleaseSession(sess);
            return false;
        }

        rt.api()->ReleaseSession(sess);
        return true;
    }

    static bool writeIo(const OrtApi* api, OrtSession* sess, bool isInput, std::vector<uint8_t>* out) {
        OrtAllocator* alloc = nullptr;
        OrtStatus* st = api->GetAllocatorWithDefaultOptions(&alloc);
        if (st) {
            api->ReleaseStatus(st);
            return false;
        }

        size_t count = 0;
        st = isInput ? api->SessionGetInputCount(sess, &count) : api->SessionGetOutputCount(sess, &count);
        if (st) {
            api->ReleaseStatus(st);
            return false;
        }

        write_u32(out, static_cast<uint32_t>(count));

        for (size_t i = 0; i < count; ++i) {
            char* name = nullptr;
            st = isInput ? api->SessionGetInputName(sess, i, alloc, &name) : api->SessionGetOutputName(sess, i, alloc, &name);
            if (st) {
                api->ReleaseStatus(st);
                return false;
            }

            OrtTypeInfo* type_info = nullptr;
            st = isInput ? api->SessionGetInputTypeInfo(sess, i, &type_info) : api->SessionGetOutputTypeInfo(sess, i, &type_info);
            if (st) {
                api->AllocatorFree(alloc, name);
                api->ReleaseStatus(st);
                return false;
            }

            const OrtTensorTypeAndShapeInfo* tinfo = nullptr;
            st = api->CastTypeInfoToTensorInfo(type_info, &tinfo);
            if (st) {
                api->ReleaseTypeInfo(type_info);
                api->AllocatorFree(alloc, name);
                api->ReleaseStatus(st);
                return false;
            }

            ONNXTensorElementDataType elem = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
            st = api->GetTensorElementType(tinfo, &elem);
            if (st) {
                api->ReleaseTypeInfo(type_info);
                api->AllocatorFree(alloc, name);
                api->ReleaseStatus(st);
                return false;
            }

            size_t rank = 0;
            st = api->GetDimensionsCount(tinfo, &rank);
            if (st) {
                api->ReleaseTypeInfo(type_info);
                api->AllocatorFree(alloc, name);
                api->ReleaseStatus(st);
                return false;
            }

            std::vector<int64_t> dims(rank);
            if (rank != 0) {
                st = api->GetDimensions(tinfo, dims.data(), rank);
                if (st) {
                    api->ReleaseTypeInfo(type_info);
                    api->AllocatorFree(alloc, name);
                    api->ReleaseStatus(st);
                    return false;
                }
            }

            write_string(out, name ? std::string(name) : std::string());
            write_u32(out, qnn_dtype_from_ort(elem));
            write_u32(out, static_cast<uint32_t>(rank));
            for (size_t r = 0; r < rank; ++r) {
                uint32_t d = (dims[r] <= 0) ? 1u : static_cast<uint32_t>(dims[r]);
                write_u32(out, d);
            }

            api->ReleaseTypeInfo(type_info);
            api->AllocatorFree(alloc, name);
        }

        return true;
    }

    static bool runGraph(
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
            CachedSession* cs,
#else
            OrtSession* sess,
#endif
            const std::vector<uint8_t>& payload,
            size_t off,
            std::vector<uint8_t>* out) {
        auto& rt = OrtRuntime::Get();
        if (!rt.ok()) {
            rt.logErrorOnce();
            return false;
        }
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
        OrtSession* sess = cs ? cs->session : nullptr;
#endif
        if (!sess) return false;

        uint32_t num_inputs = 0;
        if (!read_u32(payload, &off, &num_inputs)) {
            return false;
        }

        OrtMemoryInfo* meminfo = rt.cpuMemInfo();
        if (!meminfo) return false;
        OrtStatus* st = nullptr;

        std::vector<const char*> input_names;
        std::vector<std::vector<uint8_t>> input_name_storage;
        std::vector<OrtValue*> input_values;
        std::vector<DecodedInputTensor> decoded_inputs;

        input_names.reserve(num_inputs);
        input_name_storage.reserve(num_inputs);
        input_values.reserve(num_inputs);
        decoded_inputs.reserve(num_inputs);

        for (uint32_t i = 0; i < num_inputs; ++i) {
            uint32_t version = 0;
            uint32_t id = 0;
            uint32_t type = 0;
            uint32_t dataFormat = 0;
            uint32_t qnn_dtype = 0;
            uint32_t memType = 0;
            uint32_t rank = 0;
            std::string name;
            uint32_t encDef = 0;
            uint32_t enc = 0;
            const uint8_t* scale_p = nullptr;
            float scale = 0.0f;
            int32_t offset_i = 0;
            uint32_t dataSize = 0;

            if (!read_u32(payload, &off, &version) || !read_u32(payload, &off, &id) || !read_u32(payload, &off, &type) ||
                !read_u32(payload, &off, &dataFormat) || !read_u32(payload, &off, &qnn_dtype) ||
                !read_u32(payload, &off, &memType) || !read_u32(payload, &off, &rank) ||
                !read_string(payload, &off, &name) || !read_u32(payload, &off, &encDef) ||
                !read_u32(payload, &off, &enc) || !read_bytes(payload, &off, sizeof(float), &scale_p) ||
                !read_i32(payload, &off, &offset_i) || !read_u32(payload, &off, &dataSize)) {
                return false;
            }
            memcpy(&scale, scale_p, sizeof(float));
            (void)version;
            (void)id;
            (void)type;
            (void)dataFormat;
            (void)memType;
            (void)encDef;
            (void)enc;
            (void)scale;
            (void)offset_i;

            std::vector<int64_t> dims;
            dims.reserve(rank);
            for (uint32_t r = 0; r < rank; ++r) {
                uint32_t d = 0;
                if (!read_u32(payload, &off, &d)) {
                    return false;
                }
                dims.push_back(static_cast<int64_t>(d));
            }

            uint32_t memHandleId = 0;
            uint32_t blobSize = 0;
            if (!read_u32(payload, &off, &memHandleId) || !read_u32(payload, &off, &blobSize)) {
                return false;
            }
            (void)memHandleId;

            const uint8_t* blob = nullptr;
            if (!read_bytes(payload, &off, blobSize, &blob)) {
                return false;
            }

            DecodedInputTensor decoded;
            decoded.name = name;
            decoded.incoming_qnn_dtype = qnn_dtype;
            decoded.incoming_dims = std::move(dims);
            decoded.blob = blob;
            decoded.blob_size = blobSize;
            InputLayoutCacheEntry* layout_cache_entry = nullptr;
#if QNN_RPC_ONNX_ENABLE_SESSION_CACHE
            if (cs) {
                layout_cache_entry = &cs->input_layout_cache[decoded.name];
                decoded.cached_layout = layout_cache_entry;
                if (layout_cache_entry->valid) {
                    decoded.expected = layout_cache_entry->expected;
                }
            }
#endif
            if (decoded.expected.dims.empty()) {
                query_input_meta(rt.api(), sess, decoded.name, &decoded.expected);
                if (layout_cache_entry) {
                    layout_cache_entry->expected = decoded.expected;
                    layout_cache_entry->valid = !decoded.expected.dims.empty();
                }
            }
            decoded_inputs.push_back(std::move(decoded));
        }

        uint32_t num_outputs = 0;
        if (!read_u32(payload, &off, &num_outputs)) {
            for (auto* v : input_values) rt.api()->ReleaseValue(v);
            return false;
        }

        std::vector<const char*> output_names;
        std::vector<std::vector<uint8_t>> output_name_storage;
        std::vector<std::string> requested_output_names;
        std::vector<uint32_t> requested_output_qnn_dtype;
        std::vector<uint32_t> requested_output_data_size;
        output_names.reserve(num_outputs);
        output_name_storage.reserve(num_outputs);
        requested_output_names.reserve(num_outputs);
        requested_output_qnn_dtype.reserve(num_outputs);
        requested_output_data_size.reserve(num_outputs);
        for (uint32_t i = 0; i < num_outputs; ++i) {
            uint32_t version = 0;
            uint32_t id = 0;
            uint32_t type = 0;
            uint32_t dataFormat = 0;
            uint32_t qnn_dtype = 0;
            uint32_t memType = 0;
            uint32_t rank = 0;
            std::string name;
            uint32_t encDef = 0;
            uint32_t enc = 0;
            const uint8_t* scale_p = nullptr;
            float scale = 0.0f;
            int32_t offset_i = 0;
            uint32_t dataSize = 0;

            if (!read_u32(payload, &off, &version) || !read_u32(payload, &off, &id) || !read_u32(payload, &off, &type) ||
                !read_u32(payload, &off, &dataFormat) || !read_u32(payload, &off, &qnn_dtype) ||
                !read_u32(payload, &off, &memType) || !read_u32(payload, &off, &rank) ||
                !read_string(payload, &off, &name) || !read_u32(payload, &off, &encDef) ||
                !read_u32(payload, &off, &enc) || !read_bytes(payload, &off, sizeof(float), &scale_p) ||
                !read_i32(payload, &off, &offset_i) || !read_u32(payload, &off, &dataSize)) {
                for (auto* v : input_values) rt.api()->ReleaseValue(v);
                return false;
            }
            memcpy(&scale, scale_p, sizeof(float));
            (void)version;
            (void)id;
            (void)type;
            (void)dataFormat;
            (void)qnn_dtype;
            (void)memType;
            (void)encDef;
            (void)enc;
            (void)scale;
            (void)offset_i;

            for (uint32_t r = 0; r < rank; ++r) {
                uint32_t d = 0;
                if (!read_u32(payload, &off, &d)) {
                    for (auto* v : input_values) rt.api()->ReleaseValue(v);
                    return false;
                }
            }

            uint32_t memHandleId = 0;
            uint32_t blobSize = 0;
            if (!read_u32(payload, &off, &memHandleId) || !read_u32(payload, &off, &blobSize)) {
                for (auto* v : input_values) rt.api()->ReleaseValue(v);
                return false;
            }
            const uint8_t* blob = nullptr;
            if (!read_bytes(payload, &off, blobSize, &blob)) {
                for (auto* v : input_values) rt.api()->ReleaseValue(v);
                return false;
            }
            (void)memHandleId;
            (void)blob;

            output_name_storage.emplace_back(name.begin(), name.end());
            output_name_storage.back().push_back(0);
            output_names.push_back(reinterpret_cast<const char*>(output_name_storage.back().data()));
            requested_output_names.push_back(name);
            requested_output_qnn_dtype.push_back(qnn_dtype);
            requested_output_data_size.push_back(dataSize);
        }

        input_name_storage.clear();
        input_names.clear();
        for (const auto& in : decoded_inputs) {
            input_name_storage.emplace_back(in.name.begin(), in.name.end());
            input_name_storage.back().push_back(0);
            input_names.push_back(reinterpret_cast<const char*>(input_name_storage.back().data()));
        }

        const InputCompatMode compat = compat_mode();
        const std::string forced_tag = forced_compat_tag();
        bool disable_active_compat_probe = false;
#if defined(_WIN32)
        if (compat != InputCompatMode::Strict) {
            disable_active_compat_probe = rt.usingCuda() || rt.usingDml();
        }
#endif
        std::vector<InputCandidate> chosen_candidates;
        chosen_candidates.reserve(decoded_inputs.size());
        for (const auto& in : decoded_inputs) {
            auto candidates = generate_compat_candidates(in, compat);
            const InputCandidate* forced_candidate = find_candidate_by_tag(candidates, forced_tag);
            const InputCandidate* cached_candidate =
                (!forced_tag.empty() || !in.cached_layout)
                    ? nullptr
                    : find_candidate_by_tag(candidates, in.cached_layout->selected_tag);
            if (forced_candidate) {
                chosen_candidates.push_back(*forced_candidate);
            } else if (cached_candidate) {
                chosen_candidates.push_back(*cached_candidate);
            } else {
                chosen_candidates.push_back(std::move(candidates.front()));
            }
        }
        if (compat != InputCompatMode::Strict && decoded_inputs.size() == 1) {
            const auto candidates = generate_compat_candidates(decoded_inputs.front(), compat);
            const InputCandidate* forced_candidate = find_candidate_by_tag(candidates, forced_tag);
            const InputCandidate* cached_candidate =
                (!forced_tag.empty() || !decoded_inputs.front().cached_layout)
                    ? nullptr
                    : decoded_inputs.front().cached_layout
                    ? find_candidate_by_tag(candidates, decoded_inputs.front().cached_layout->selected_tag)
                    : nullptr;
            if (forced_candidate != nullptr) {
                chosen_candidates[0] = *forced_candidate;
            } else if (cached_candidate != nullptr) {
                chosen_candidates[0] = *cached_candidate;
            } else if (disable_active_compat_probe) {
            } else if (candidates.size() > 1) {
                double best_score = -std::numeric_limits<double>::infinity();
                size_t best_index = 0;
                for (size_t i = 0; i < candidates.size(); ++i) {
                    std::vector<const char*> probe_names;
                    std::vector<OrtValue*> probe_inputs;
                    if (!build_input_values(rt.api(), meminfo, input_names, std::vector<InputCandidate>{candidates[i]}, &probe_names, &probe_inputs)) {
                        continue;
                    }
                    std::vector<OrtValue*> probe_outputs(num_outputs, nullptr);
                    st = rt.api()->Run(sess,
                                      nullptr,
                                      probe_names.data(),
                                      probe_inputs.data(),
                                      probe_inputs.size(),
                                      output_names.data(),
                                      probe_outputs.size(),
                                      probe_outputs.data());
                    if (!st) {
                        const double score = score_output_values(rt.api(), probe_outputs);
                        if (score > best_score) {
                            best_score = score;
                            best_index = i;
                        }
                    } else {
                        rt.api()->ReleaseStatus(st);
                        st = nullptr;
                    }
                    release_ort_values(rt.api(), &probe_inputs);
                    release_ort_values(rt.api(), &probe_outputs);
                }
                chosen_candidates[0] = candidates[best_index];
                if (decoded_inputs.front().cached_layout) {
                    const_cast<InputLayoutCacheEntry*>(decoded_inputs.front().cached_layout)->selected_tag =
                        chosen_candidates[0].tag;
                    const_cast<InputLayoutCacheEntry*>(decoded_inputs.front().cached_layout)->valid = true;
                    const_cast<InputLayoutCacheEntry*>(decoded_inputs.front().cached_layout)->expected =
                        decoded_inputs.front().expected;
                }
            }
        }

        std::vector<const char*> selected_input_names;
        if (!build_input_values(rt.api(), meminfo, input_names, chosen_candidates, &selected_input_names, &input_values)) {
            return false;
        }
        input_names = std::move(selected_input_names);

        std::vector<OrtValue*> output_values(num_outputs, nullptr);
        st = rt.api()->Run(sess,
                          nullptr,
                          input_names.data(),
                          input_values.data(),
                          input_values.size(),
                          output_names.data(),
                          output_values.size(),
                          output_values.data());
        if (st) {
            const char* msg = rt.api()->GetErrorMessage(st);
            LOG(ERROR) << "qnn-rpc-onnx: Run failed: " << (msg ? msg : "");
            rt.api()->ReleaseStatus(st);
            release_ort_values(rt.api(), &input_values);
            release_ort_values(rt.api(), &output_values);
            return false;
        }

        write_u32(out, static_cast<uint32_t>(output_values.size()));
        for (size_t i = 0; i < output_values.size(); ++i) {
            auto* ov = output_values[i];
            void* out_ptr = nullptr;
            st = rt.api()->GetTensorMutableData(ov, &out_ptr);
            if (st) {
                rt.api()->ReleaseStatus(st);
                release_ort_values(rt.api(), &input_values);
                release_ort_values(rt.api(), &output_values);
                return false;
            }
            OrtTensorTypeAndShapeInfo* info = nullptr;
            st = rt.api()->GetTensorTypeAndShape(ov, &info);
            if (st) {
                rt.api()->ReleaseStatus(st);
                release_ort_values(rt.api(), &input_values);
                release_ort_values(rt.api(), &output_values);
                return false;
            }

            size_t elem_count = 0;
            st = rt.api()->GetTensorShapeElementCount(info, &elem_count);
            if (st) {
                rt.api()->ReleaseTensorTypeAndShapeInfo(info);
                rt.api()->ReleaseStatus(st);
                release_ort_values(rt.api(), &input_values);
                release_ort_values(rt.api(), &output_values);
                return false;
            }

            ONNXTensorElementDataType elem = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
            st = rt.api()->GetTensorElementType(info, &elem);
            rt.api()->ReleaseTensorTypeAndShapeInfo(info);
            if (st) {
                rt.api()->ReleaseStatus(st);
                release_ort_values(rt.api(), &input_values);
                release_ort_values(rt.api(), &output_values);
                return false;
            }

            size_t bytes = elem_count * ort_elem_size(elem);
            write_u32(out, static_cast<uint32_t>(bytes));
            if (bytes != 0) {
                write_bytes(out, out_ptr, bytes);
            }
        }

        release_ort_values(rt.api(), &input_values);
        release_ort_values(rt.api(), &output_values);
        return true;
    }

private:
    std::vector<uint8_t> rx_;
    std::vector<uint8_t> tx_;

    int wanted_wake_ = 0;

    std::mutex mu_;
    std::string ep_override_;
    std::unordered_map<uint64_t, SessionState> sessions_;
    std::atomic<uint64_t> next_id_{1};
};

class QnnRpcOnnxPipeService : public AndroidPipe::Service {
public:
    QnnRpcOnnxPipeService() : AndroidPipe::Service("qnn-rpc-onnx") {}

    AndroidPipe* create(void* hwPipe, const char* args, AndroidPipeFlags flags) override {
        (void)args;
        (void)flags;
        return new QnnRpcOnnxPipe(hwPipe, this);
    }
};

}  // namespace

}  // namespace emulation
}  // namespace android

extern "C" void android_init_qnn_rpc_onnx_pipe(void) {
    android::AndroidPipe::Service::add(
            std::make_unique<android::emulation::QnnRpcOnnxPipeService>());
}

namespace {

std::mutex& qnn_rpc_onnx_contexts_lock() {
    static std::mutex contexts_mu;
    return contexts_mu;
}

std::unordered_map<uint64_t, std::unique_ptr<android::emulation::QnnRpcOnnxPipe>>&
qnn_rpc_onnx_contexts() {
    static std::unordered_map<uint64_t,
                              std::unique_ptr<android::emulation::QnnRpcOnnxPipe>>
            contexts;
    return contexts;
}

android::emulation::QnnRpcOnnxPipe& qnn_rpc_onnx_get_or_create_context(uint64_t context_id) {
    auto& core = qnn_rpc_onnx_contexts()[context_id];
    if (!core) {
        core = std::make_unique<android::emulation::QnnRpcOnnxPipe>(nullptr, nullptr);
    }
    return *core;
}

}  // namespace

bool android::emulation::qnn_rpc_onnx_process_message(const std::vector<uint8_t>& request,
                                                      std::vector<uint8_t>* reply) {
    static android::emulation::QnnRpcOnnxPipe core(nullptr, nullptr);
    static std::mutex core_mu;
    std::lock_guard<std::mutex> lk(core_mu);
    return core.processMessage(request, reply);
}

bool android::emulation::qnn_rpc_onnx_process_message_for_context(
        uint64_t context_id,
        const std::vector<uint8_t>& request,
        std::vector<uint8_t>* reply) {
    std::lock_guard<std::mutex> lk(qnn_rpc_onnx_contexts_lock());
    return qnn_rpc_onnx_get_or_create_context(context_id).processMessage(request, reply);
}

bool android::emulation::qnn_rpc_onnx_save_context(uint64_t context_id,
                                                   std::vector<uint8_t>* out) {
    std::lock_guard<std::mutex> lk(qnn_rpc_onnx_contexts_lock());
    return qnn_rpc_onnx_get_or_create_context(context_id).saveState(out);
}

bool android::emulation::qnn_rpc_onnx_load_context(uint64_t context_id,
                                                   const std::vector<uint8_t>& in) {
    std::lock_guard<std::mutex> lk(qnn_rpc_onnx_contexts_lock());
    return qnn_rpc_onnx_get_or_create_context(context_id).loadState(in);
}

void android::emulation::qnn_rpc_onnx_destroy_context(uint64_t context_id) {
    std::lock_guard<std::mutex> lk(qnn_rpc_onnx_contexts_lock());
    qnn_rpc_onnx_contexts().erase(context_id);
}
