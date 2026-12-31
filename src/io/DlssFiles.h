#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <thread>

// NVIDIA's own files for DLSS. They are not ours to give out, so no build of the game holds them:
// a player with a card that can use them reads NVIDIA's licence in the game and, on accepting it,
// has the game fetch them from NVIDIA's release on GitHub. Each is kept only if it is exactly the
// file named here and carries NVIDIA's signature.
namespace DlssFiles {
struct File {
    const char* name;
    uint64_t at;            // where its data starts in the release's zip, so that only what is needed is fetched
    uint32_t packed, size;  // bytes, as fetched and once unpacked
    const char* packedHash;  // SHA-256 of the same, in hexadecimal
    const char* hash;
};
// The licence comes first.
std::span<const File> files();
// The zip they are parts of.
extern const char* const kHost;
extern const char* const kPath;

std::string sha256(std::span<const uint8_t> bytes);
// Unpacks what a zip calls "deflated". Empty if it does not come to exactly this size.
std::string inflated(std::span<const uint8_t> packed, size_t size);

// The player's own folder for them.
std::filesystem::path folder();
bool matches(const std::filesystem::path& file, const File& wanted);
// Whether every one of them is there and right. It reads them all, so ask once.
bool installed(const std::filesystem::path& folder, std::span<const File> wanted = files());
// Whether the file has a valid signature by NVIDIA. Only Windows can say; elsewhere it is no.
bool signedByNvidia(const std::filesystem::path& file);

// Fetches part of the zip into `into`, calling `more` with the bytes so far, which returns false to
// stop. False if it did not get all of it, and why.
using Fetch = std::function<bool(uint64_t at, std::span<uint8_t> into, const std::function<bool(size_t)>& more, std::string& why)>;
bool fetchFromNvidia(uint64_t at, std::span<uint8_t> into, const std::function<bool(size_t)>& more, std::string& why);

// The licence and then, once accepted, the rest, on a thread of its own.
class Download {
public:
    enum class Stage { FetchingLicence, Licence, Fetching, Done, Failed };

    explicit Download(std::filesystem::path folder, std::span<const File> wanted = files(), Fetch fetch = fetchFromNvidia,
                      std::function<bool(const std::filesystem::path&)> trusted = signedByNvidia);
    ~Download();
    Download(const Download&) = delete;
    Download& operator=(const Download&) = delete;

    Stage stage() const { return stage_; }
    int percent() const;
    std::string why() const;      // after Failed
    std::string licence() const;  // from Licence on
    std::filesystem::path licenceFile() const { return folder_ / wanted_.front().name; }

    // Only does anything at Licence: nothing but the licence is fetched before this.
    void accept();
    // Back to Licence, or to the start if there is none yet. Files already fetched stay.
    void stop();
    // After Failed.
    void again();

private:
    void run(bool licenceOnly);
    bool get(const File& file, std::string& contents, std::string& why);
    void begin(bool licenceOnly);
    void finish();

    std::filesystem::path folder_;
    std::span<const File> wanted_;
    Fetch fetch_;
    std::function<bool(const std::filesystem::path&)> trusted_;
    std::thread worker_;
    std::atomic<Stage> stage_{Stage::FetchingLicence};
    std::atomic<bool> stopping_{false};
    std::atomic<uint64_t> done_{0};
    uint64_t total_ = 1;
    mutable std::mutex mutex_;  // for the two below
    std::string licence_, why_;
};
}
