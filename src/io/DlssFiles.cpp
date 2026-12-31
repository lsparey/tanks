#include "DlssFiles.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>
#include <vector>

#include "../core/SavedSettings.h"

// Only for its unpacker. Private to this file, as Backdrop.cpp's own copy is.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>
#endif

namespace DlssFiles {
// Streamline 2.14.16. To move to another version, take all of this from its zip together, and the
// headers in third_party/streamline with it. Never the ones in its "development" folder.
const char* const kHost = "github.com";
const char* const kPath = "/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip";

std::span<const File> files() {
    static constexpr File kFiles[] = {
        {"nvngx_dlss.license.txt", 33402420, 9256, 26727, "0f7847c2f10736fd2daffc8cab9b389a209746398f12246c196b4afd5207b426",
         "3027f23ca5a46dd9cb8183fbd522983a86f64d7daac5982912bf9f214671f294"},
        {"sl.interposer.dll", 60146399, 284521, 652928, "3facb4862cf1ec926e27ed96b5389ae6b4024aadd4b15003283d076a70ce5b7e",
         "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf"},
        {"sl.common.dll", 58724780, 390611, 843904, "5c6efd01b9a9fd87b73266ea5e9b82cccf9fe823598c22d9c2ab10cef5f4e631",
         "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75"},
        {"sl.dlss.dll", 59951381, 194963, 422016, "844cb59a5e8a1bfcd269c96b88c99530f44fddb3e12e6534e8ee2cca546cb29a",
         "18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e"},
        {"nvngx_dlss.dll", 2278997, 31123363, 58956912, "54a7d985e2ace0eda8800db30ae9b13f9df7d611733dacb29077601ec94433c0",
         "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e"},
    };
    return kFiles;
}

namespace {
constexpr std::array<uint32_t, 64> kRounds = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

void hashBlock(std::array<uint32_t, 8>& state, const uint8_t* block) {
    std::array<uint32_t, 64> w;
    for (size_t i = 0; i < 16; ++i)
        w[i] = uint32_t(block[i * 4]) << 24 | uint32_t(block[i * 4 + 1]) << 16 | uint32_t(block[i * 4 + 2]) << 8 | block[i * 4 + 3];
    for (size_t i = 16; i < 64; ++i) {
        const uint32_t a = w[i - 15], b = w[i - 2];
        w[i] = w[i - 16] + (std::rotr(a, 7) ^ std::rotr(a, 18) ^ a >> 3) + w[i - 7] + (std::rotr(b, 17) ^ std::rotr(b, 19) ^ b >> 10);
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t t1 = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRounds[i] + w[i];
        const uint32_t t2 = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    const std::array<uint32_t, 8> after{a, b, c, d, e, f, g, h};
    for (size_t i = 0; i < 8; ++i) state[i] += after[i];
}

std::span<const uint8_t> bytes(const std::string& text) { return {reinterpret_cast<const uint8_t*>(text.data()), text.size()}; }

// Written beside it and moved into place, so that a file is there whole or not at all.
bool write(const std::filesystem::path& path, const std::string& contents, const std::function<bool(const std::filesystem::path&)>& trusted,
           std::string& why) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::filesystem::path unfinished = path;
    unfinished += ".new";
    {
        std::ofstream out(unfinished, std::ios::binary | std::ios::trunc);
        out.write(contents.data(), std::streamsize(contents.size()));
        out.close();
        if (!out) {
            why = "could not be saved: is the disk full?";
            std::filesystem::remove(unfinished, error);
            return false;
        }
    }
    if (trusted && !trusted(unfinished)) {
        why = "is not signed by NVIDIA";
        std::filesystem::remove(unfinished, error);
        return false;
    }
    std::filesystem::rename(unfinished, path, error);
    if (error) why = "could not be saved: " + error.message();
    return !error;
}
}  // namespace

std::string sha256(std::span<const uint8_t> data) {
    std::array<uint32_t, 8> state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const size_t whole = data.size() / 64 * 64;
    for (size_t i = 0; i < whole; i += 64) hashBlock(state, data.data() + i);
    std::array<uint8_t, 128> last{};
    const size_t left = data.size() - whole;
    std::copy_n(data.data() + whole, left, last.data());
    last[left] = 0x80;
    const size_t end = left < 56 ? 64 : 128;
    const uint64_t bits = uint64_t(data.size()) * 8;
    for (size_t i = 0; i < 8; ++i) last[end - 1 - i] = uint8_t(bits >> (8 * i));
    for (size_t i = 0; i < end; i += 64) hashBlock(state, last.data() + i);
    std::string text;
    for (uint32_t word : state)
        for (int shift = 28; shift >= 0; shift -= 4) text += "0123456789abcdef"[word >> shift & 15];
    return text;
}

std::string inflated(std::span<const uint8_t> packed, size_t size) {
    std::string out(size, '\0');
    const int got = stbi_zlib_decode_noheader_buffer(out.data(), int(size), reinterpret_cast<const char*>(packed.data()), int(packed.size()));
    if (got < 0 || size_t(got) != size) return {};
    return out;
}

std::filesystem::path folder() {
    const std::filesystem::path settings = SavedSettings::file(true);
    return settings.empty() ? settings : settings.parent_path() / "nvidia-dlss";
}

bool matches(const std::filesystem::path& path, const File& wanted) {
    std::error_code error;
    if (std::filesystem::file_size(path, error) != wanted.size || error) return false;
    std::string contents(wanted.size, '\0');
    std::ifstream in(path, std::ios::binary);
    in.read(contents.data(), std::streamsize(contents.size()));
    return in && sha256(bytes(contents)) == wanted.hash;
}

bool installed(const std::filesystem::path& folder, std::span<const File> wanted) {
    return !folder.empty() && std::all_of(wanted.begin(), wanted.end(), [&](const File& f) { return matches(folder / f.name, f); });
}

#ifdef _WIN32

bool signedByNvidia(const std::filesystem::path& file) {
    WINTRUST_FILE_INFO about{};
    about.cbStruct = sizeof(about);
    about.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &about;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND nobody = static_cast<HWND>(INVALID_HANDLE_VALUE);
    bool good = WinVerifyTrust(nobody, &action, &data) == ERROR_SUCCESS;
    if (good) {
        good = false;
        CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR* signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT* certificate = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        if (certificate) {
            wchar_t name[128]{};
            CertGetNameStringW(certificate->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, DWORD(std::size(name)));
            good = std::wstring(name) == L"NVIDIA Corporation";
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nobody, &action, &data);
    return good;
}

bool fetchFromNvidia(uint64_t at, std::span<uint8_t> into, const std::function<bool(size_t)>& more, std::string& why) {
    struct Handle {
        HINTERNET h;
        ~Handle() { if (h) WinHttpCloseHandle(h); }
        operator HINTERNET() const { return h; }
    };
    const auto failed = [&](const char* what) {
        why = std::string(what) + " (" + std::to_string(GetLastError()) + ')';
        return false;
    };
    const auto wide = [](const char* text) { return std::wstring(text, text + std::char_traits<char>::length(text)); };
    const Handle session{WinHttpOpen(L"Tanks", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session) return failed("Windows could not go online");
    // Short, as nothing can be stopped while it waits. What was fetched is kept, and it is tried again.
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    const Handle connection{WinHttpConnect(session, wide(kHost).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection) return failed("GitHub could not be reached");
    const Handle request{WinHttpOpenRequest(connection, L"GET", wide(kPath).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE)};
    if (!request) return failed("GitHub could not be asked");
    const std::wstring range = L"Range: bytes=" + std::to_wstring(at) + L"-" + std::to_wstring(at + into.size() - 1);
    if (!WinHttpSendRequest(request, range.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr))
        return failed("GitHub did not answer");
    DWORD status = 0, bytes = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != HTTP_STATUS_PARTIAL_CONTENT) {
        why = "GitHub answered " + std::to_string(status);
        return false;
    }
    for (size_t have = 0; have < into.size();) {
        DWORD got = 0;
        const DWORD want = DWORD(std::min<size_t>(into.size() - have, 256 * 1024));
        if (!WinHttpReadData(request, into.data() + have, want, &got)) return failed("the connection was lost");
        if (!got) {
            why = "the connection ended early";
            return false;
        }
        have += got;
        if (!more(have)) return false;
    }
    return true;
}

#else

bool signedByNvidia(const std::filesystem::path&) { return false; }

// Never used by a player, whose game asks for nothing here. It is for working on the menu's pages.
bool fetchFromNvidia(uint64_t at, std::span<uint8_t> into, const std::function<bool(size_t)>& more, std::string& why) {
    const std::string command = "curl -sfL --proto '=https' --max-time 300 -r " + std::to_string(at) + '-' + std::to_string(at + into.size() - 1) +
                                " 'https://" + kHost + kPath + '\'';
    std::FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) {
        why = "curl could not be started";
        return false;
    }
    size_t have = 0;
    bool stopped = false;
    while (have < into.size() && !stopped) {
        const size_t got = std::fread(into.data() + have, 1, std::min<size_t>(into.size() - have, 64 * 1024), pipe);
        if (!got) break;
        have += got;
        stopped = !more(have);
    }
    pclose(pipe);
    if (have < into.size() && !stopped) why = "the connection was lost";
    return have == into.size() && !stopped;
}

#endif

Download::Download(std::filesystem::path folder, std::span<const File> wanted, Fetch fetch, std::function<bool(const std::filesystem::path&)> trusted)
    : folder_(std::move(folder)), wanted_(wanted), fetch_(std::move(fetch)), trusted_(std::move(trusted)) {
    begin(true);
}

Download::~Download() { finish(); }

void Download::finish() {
    stopping_ = true;
    if (worker_.joinable()) worker_.join();
    stopping_ = false;
}

void Download::begin(bool licenceOnly) {
    finish();
    done_ = 0;
    total_ = 0;
    for (const File& file : licenceOnly ? wanted_.first(1) : wanted_.subspan(1)) total_ += file.packed;
    stage_ = licenceOnly ? Stage::FetchingLicence : Stage::Fetching;
    worker_ = std::thread([this, licenceOnly] { run(licenceOnly); });
}

void Download::accept() {
    if (stage_ == Stage::Licence) begin(false);
}

void Download::stop() {
    finish();
    if (stage_ == Stage::Fetching || stage_ == Stage::Failed) stage_ = licence().empty() ? Stage::Failed : Stage::Licence;
}

void Download::again() {
    if (stage_ != Stage::Failed) return;
    // Accepted already, if it got as far as that.
    begin(licence().empty());
}

int Download::percent() const { return int(std::min<uint64_t>(done_ * 100 / std::max<uint64_t>(total_, 1), 100)); }

std::string Download::why() const {
    const std::lock_guard lock(mutex_);
    return why_;
}

std::string Download::licence() const {
    const std::lock_guard lock(mutex_);
    return licence_;
}

bool Download::get(const File& file, std::string& contents, std::string& why) {
    std::vector<uint8_t> packed(file.packed);
    const uint64_t before = done_;
    size_t have = 0;
    // Carries on from where it was after a lost connection, until it gets nowhere several times running.
    for (int tries = 0; have < packed.size();) {
        const size_t from = have;
        const bool got = fetch_(file.at + from, std::span(packed).subspan(from), [&](size_t so) {
            have = from + so;
            done_ = before + have;
            return !stopping_;
        }, why);
        if (stopping_) return false;
        if (got) break;
        tries = have > from ? 0 : tries + 1;
        if (tries == 3) return false;
    }
    if (sha256(packed) == file.packedHash) contents = inflated(packed, file.size);
    if (contents.empty() || sha256(bytes(contents)) != file.hash) {
        contents.clear();
        why = "is not the file it should be";
        return false;
    }
    done_ = before + file.packed;
    return true;
}

void Download::run(bool licenceOnly) {
    for (const File& file : licenceOnly ? wanted_.first(1) : wanted_.subspan(1)) {
        const std::filesystem::path path = folder_ / file.name;
        std::string contents, why;
        bool good = matches(path, file);
        if (good) {
            done_ += file.packed;
            if (licenceOnly) {
                std::ifstream in(path, std::ios::binary);
                contents.assign(std::istreambuf_iterator<char>(in), {});
            }
        } else {
            good = get(file, contents, why) && write(path, contents, licenceOnly ? nullptr : trusted_, why);
        }
        if (stopping_) return;
        if (!good) {
            {
                const std::lock_guard lock(mutex_);
                why_ = std::string(file.name) + ": " + why;
            }
            stage_ = Stage::Failed;
            return;
        }
        if (licenceOnly) {
            const std::lock_guard lock(mutex_);
            licence_ = std::move(contents);
        }
    }
    stage_ = licenceOnly ? Stage::Licence : Stage::Done;
}
}
