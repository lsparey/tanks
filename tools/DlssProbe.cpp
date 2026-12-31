// What can be checked of DLSS on Windows without a card that has it: that NVIDIA's files can be
// fetched, are the right ones and signed, that a spoilt one is refused, and that their library loads
// and stops, more than once. Fetching them accepts NVIDIA's RTX SDKs licence. Used by the Windows
// workflow; it leaves the files where the game looks for them.
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include "io/DlssFiles.h"
#include "render/Streamline.h"

using DlssFiles::Download;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
void wait(const Download& download, Download::Stage busy) {
    while (download.stage() == busy) std::this_thread::sleep_for(std::chrono::milliseconds(20));
}
}

int main() {
    try {
        const auto folder = DlssFiles::folder();
        require(!folder.empty(), "There is nowhere to put them");
        for (int turn = 0; turn < 2; ++turn) {
            const auto began = std::chrono::steady_clock::now();
            Download download(folder);
            wait(download, Download::Stage::FetchingLicence);
            require(download.stage() == Download::Stage::Licence, "No licence: " + download.why());
            download.accept();
            wait(download, Download::Stage::Fetching);
            require(download.stage() == Download::Stage::Done, "Not fetched: " + download.why());
            require(DlssFiles::installed(folder), "They are not all right");
            std::cout << "Fetched in " << std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() << " s\n";
            if (turn) break;
            // Spoilt in one place, which must be noticed and put right by the second turn.
            const auto library = folder / "sl.common.dll";
            {
                std::fstream file(library, std::ios::in | std::ios::out | std::ios::binary);
                file.seekp(300000);
                file.put('x').put('y').put('z');
            }
            require(!DlssFiles::installed(folder), "A spoilt file was not noticed");
            require(!DlssFiles::signedByNvidia(library), "A spoilt file still counts as signed");
        }
        std::string first;
        for (int turn = 0; turn < 3; ++turn) {
            Streamline::load();
            std::cout << "Start " << turn + 1 << ": " << Streamline::status() << '\n';
            require(!Streamline::missing(), "It was not tried");
            require(Streamline::status() != "its library could not be loaded", "The library does not load");
            if (!turn) first = Streamline::status();
            require(Streamline::status() == first, "It does not start afresh each time");
            for (const auto& name : Streamline::instanceExtensions()) std::cout << "  wants " << name << '\n';
            Streamline::unload();
            Streamline::tryAgain();  // no card was connected, so it never got to say that it worked
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "DLSS files and library are as expected\n";
}
