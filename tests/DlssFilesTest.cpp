#include "io/DlssFiles.h"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using DlssFiles::Download;
using Stage = Download::Stage;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::span<const uint8_t> bytes(const std::string& s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

// The plainest thing that counts as deflated: one block, stored as it is.
std::string stored(const std::string& contents) {
    const auto n = uint16_t(contents.size()), other = uint16_t(~n);
    std::string out{'\1', char(n & 255), char(n >> 8), char(other & 255), char(other >> 8)};
    return out + contents;
}

// A stand-in for NVIDIA's zip, with two files in it.
struct Release {
    std::vector<std::string> contents, packed, hashes;
    std::string zip = "something else first";
    std::vector<DlssFiles::File> files;
    std::vector<uint64_t> asked;  // where each fetch began
    size_t dropAfter = 0;         // loses the connection after so many bytes, each time
    bool offline = false, slow = false;

    Release() {
        contents = {"You may use this. And so on.", std::string(3000, 'x') + "a library"};
        for (const std::string& c : contents) packed.push_back(stored(c));
        for (size_t i = 0; i < contents.size(); ++i) {
            hashes.push_back(DlssFiles::sha256(bytes(packed[i])));
            hashes.push_back(DlssFiles::sha256(bytes(contents[i])));
        }
        const char* names[] = {"licence.txt", "library.dll"};
        for (size_t i = 0; i < contents.size(); ++i) {
            files.push_back({names[i], zip.size(), uint32_t(packed[i].size()), uint32_t(contents[i].size()), hashes[i * 2].c_str(), hashes[i * 2 + 1].c_str()});
            zip += packed[i];
        }
    }
    DlssFiles::Fetch fetch() {
        return [this](uint64_t at, std::span<uint8_t> into, const std::function<bool(size_t)>& more, std::string& why) {
            asked.push_back(at);
            why = "lost";
            if (offline) return false;
            const size_t limit = dropAfter ? std::min(dropAfter, into.size()) : into.size();
            for (size_t have = 0; have < limit;) {
                const size_t some = std::min<size_t>(limit - have, 500);
                std::copy_n(zip.begin() + std::ptrdiff_t(at + have), some, into.begin() + std::ptrdiff_t(have));
                have += some;
                if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                if (!more(have)) return false;
            }
            return limit == into.size();
        };
    }
};

Stage settled(const Download& download) {
    for (int i = 0; i < 2000; ++i) {
        const Stage stage = download.stage();
        if (stage != Stage::FetchingLicence && stage != Stage::Fetching) return stage;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    throw std::runtime_error("The download never settled");
}
}

int main() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("tanks-dlss-files-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try {
        require(DlssFiles::sha256({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 of nothing");
        require(DlssFiles::sha256(bytes("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of abc");
        require(DlssFiles::sha256(bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
                    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "SHA-256 that needs a second block for its length");
        require(DlssFiles::sha256(bytes(std::string(1000000, 'a'))) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 of a million letters");
        const std::string twisted("\x4b\x4c\x4a\x4e\x49\x4d\x4b\xcf\xc8\xcc\xca\xce\xc9\x05\x00", 15);  // "abcdefghijklm", properly packed
        require(DlssFiles::inflated(bytes(twisted), 13) == "abcdefghijklm", "What is packed comes out again");
        require(DlssFiles::inflated(bytes(twisted), 12).empty() && DlssFiles::inflated(bytes(twisted), 14).empty(), "The wrong size is refused");

        const auto real = DlssFiles::files();
        require(real.size() == 5 && std::string(real.front().name).ends_with("license.txt"), "The licence is the first of five files");
        for (const auto& file : real) require(std::string(file.hash).size() == 64 && std::string(file.packedHash).size() == 64, "Every file is pinned");
        require(!DlssFiles::installed({}) && !DlssFiles::installed(root), "Nothing is there to begin with");

        const auto yes = [](const std::filesystem::path&) { return true; };
        {
            Release release;
            Download d(root / "a", release.files, release.fetch(), yes);
            require(settled(d) == Stage::Licence && d.licence() == release.contents[0], "The licence comes first");
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            require(release.asked.size() == 1 && !std::filesystem::exists(root / "a/library.dll"), "Nothing else is fetched until it is accepted");
            require(!DlssFiles::installed(root / "a", release.files), "Not all there yet");
            d.accept();
            require(settled(d) == Stage::Done && d.percent() == 100 && DlssFiles::installed(root / "a", release.files), "Accepting fetches the rest");
            for (const auto& entry : std::filesystem::directory_iterator(root / "a")) require(entry.path().extension() != ".new", "Nothing half finished is left");
            Release second;
            Download again(root / "a", second.files, second.fetch(), yes);
            settled(again);
            again.accept();
            require(settled(again) == Stage::Done && second.asked.empty(), "What is there already is not fetched again");
            std::ofstream(root / "a/library.dll", std::ios::app) << "more";
            require(!DlssFiles::installed(root / "a", release.files), "A changed file is noticed");
            std::ofstream(root / "a/library.dll", std::ios::binary) << std::string(release.contents[1].size(), 'x');
            require(!DlssFiles::installed(root / "a", release.files), "Even at the same size");
        }
        {
            Release release;
            release.zip[release.files[1].at + 100] = 'y';
            Download d(root / "b", release.files, release.fetch(), yes);
            settled(d);
            d.accept();
            require(settled(d) == Stage::Failed && d.why() == "library.dll: is not the file it should be", "A wrong file is refused");
            require(!std::filesystem::exists(root / "b/library.dll"), "and not kept");
        }
        {
            Release release;
            Download d(root / "c", release.files, release.fetch(), [](const std::filesystem::path&) { return false; });
            settled(d);
            d.accept();
            require(settled(d) == Stage::Failed && d.why() == "library.dll: is not signed by NVIDIA" && std::filesystem::exists(d.licenceFile()) &&
                        !std::filesystem::exists(root / "c/library.dll") && !std::filesystem::exists(root / "c/library.dll.new"), "So is one that is not signed");
        }
        {
            Release release;
            release.dropAfter = 700;
            Download d(root / "d", release.files, release.fetch(), yes);
            settled(d);
            d.accept();
            require(settled(d) == Stage::Done && release.asked.size() == 6 && release.asked[2] == release.files[1].at + 700, "A lost connection carries on from where it was");
        }
        {
            Release release;
            release.offline = true;
            Download d(root / "e", release.files, release.fetch(), yes);
            require(settled(d) == Stage::Failed && d.licence().empty() && release.asked.size() == 3, "With no connection it gives up");
            d.accept();
            require(d.stage() == Stage::Failed, "There is nothing to accept without a licence");
            release.offline = false;
            d.again();
            require(settled(d) == Stage::Licence, "and it can be tried again");
        }
        {
            Release release;
            Download d(root / "f", release.files, release.fetch(), yes);
            settled(d);
            release.slow = true;
            d.accept();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            d.stop();
            require(d.stage() == Stage::Licence && !std::filesystem::exists(root / "f/library.dll"), "It can be stopped");
            d.accept();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }  // and left while it works
        require(!std::filesystem::exists(root / "f/library.dll"), "Leaving it stops it");
        std::cout << "DLSS files tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return result;
}
