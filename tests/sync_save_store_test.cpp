#include "file_ops.h"
#include "save_storage.h"
#include "sync/adapters/file_save_store.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void Put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string Get(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

}  // namespace

int main() {
    using namespace openshao::sync;

    const fs::path root = fs::temp_directory_path() /
                          ("openshao-sync-store-" + std::to_string(
                              std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path slot = root / "E" / "UDATA" / "4d570029";
    Put(slot / "slot" / "save.dat", "abc");
    Put(slot / "TitleMeta.xbx", "meta");
    Put(slot / "slot" / "save.dat.writing-123-0", "temp");
    Put(root / ".backups" / "E" / "UDATA" / "4d570029" / "slot" / "save.dat.1.bak", "bak");
    Put(root / "other.txt", "x");
    Put(root / "openshao-save-page-02.bin", "page");
    Put(root / "openshao-survival-unlock.dat", "unlock");
    Put(root / "openshao-save-page-02.damaged-123", "damaged");
    Put(root / "scratch.tmp", "tmp");
    Put(root / "E" / "CACHE" / "cache.bin", "cache");

    std::string error;
    bool busy = false;
    {
        FileSaveStore store(root);
        Check(store.Open(error, busy) && !busy && store.Locked(),
              "the store locks the save folder");
        std::vector<std::string> paths;
        Check(store.List(paths, error) && paths.size() == 4 &&
                  paths[0] == "E/UDATA/4d570029/TitleMeta.xbx" &&
                  paths[1] == "E/UDATA/4d570029/slot/save.dat" &&
                  paths[2] == "openshao-save-page-02.bin" &&
                  paths[3] == "openshao-survival-unlock.dat",
              "the enumerator returns the documented save set in path order");

        std::vector<std::uint8_t> bytes;
        Check(store.Read("E/UDATA/4d570029/slot/save.dat", bytes, error) &&
                  std::string(bytes.begin(), bytes.end()) == "abc",
              "existing saves read back");
        Check(!store.Read("../escape", bytes, error), "traversal reads are rejected");
        Check(!store.Read("E/UDATA/4d570029/missing.dat", bytes, error),
              "missing saves report an error");

        const std::vector<std::uint8_t> replacement{'n', 'e', 'w'};
        Check(store.Write("E/UDATA/4d570029/slot/new.dat", replacement, error) &&
                  Get(slot / "slot" / "new.dat") == "new",
              "a save writes with its parent directories");
        Check(!store.Write("../escape", replacement, error), "traversal writes are rejected");

        paths.clear();
        Check(store.List(paths, error) && paths.size() == 5 &&
                  paths[3] == "openshao-save-page-02.bin" &&
                  paths[4] == "openshao-survival-unlock.dat",
              "the enumerator sees the newly written save");

        FileSaveStore second(root);
        Check(!second.Open(error, busy) && busy, "a second store reports the folder busy");
    }

    {
        openshao::storage::DirectoryLock game;
        Check(game.Acquire(root, error), "the test acquires the save lock like the game");
        FileSaveStore blocked(root);
        Check(!blocked.Open(error, busy) && busy,
              "a running game makes the store report busy");
    }

    {
        openshao::storage::DirectoryLock game, waiting;
        Check(game.Acquire(root, error), "the test holds the save lock for the takeover check");
        Check(waiting.Acquire(root, error, &busy, std::chrono::milliseconds(50)) == false && busy,
              "a timed acquire still reports the folder in use when it cannot lock");
    }

    {
        bool acquired = false;
        std::string takeoverError;
        std::thread waiter;
        {
            openshao::storage::DirectoryLock game;
            Check(game.Acquire(root, error), "the test holds the save lock for the restart handoff");
            waiter = std::thread([&] {
                openshao::storage::DirectoryLock replacement;
                acquired = replacement.Acquire(root, takeoverError, nullptr, std::chrono::seconds(2));
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        waiter.join();
        Check(acquired, "a timed acquire takes over the folder when the previous session exits");
    }

#ifndef _WIN32
    fs::create_symlink(slot / "slot" / "save.dat", root / "E" / "UDATA" / "link.dat");
    {
        FileSaveStore store(root);
        std::vector<std::string> paths;
        Check(store.Open(error, busy), "the store opens for the symlink check");
        Check(!store.List(paths, error) && error.find("symbolic links") != std::string::npos,
              "the enumerator rejects symbolic links");
    }
    fs::remove(root / "E" / "UDATA" / "link.dat");
#endif

    fs::remove_all(root);
    if (failures)
        std::cerr << failures << " sync save store check(s) failed\n";
    else
        std::cout << "PASS: verified the save enumerator, lock handling and file access\n";
    return failures ? 1 : 0;
}
