#pragma once
#include "save_storage.h"
#include "sync/ports/save_store.h"
#include <filesystem>
#include <string>

namespace openshao::sync {

// Saves live under <saveRoot>/E/UDATA. The caller passes the active hdd folder,
// so portable and regular save locations share one enumerator.
class FileSaveStore final : public SaveStore {
public:
    explicit FileSaveStore(std::filesystem::path saveRoot);

    // Takes the save-directory lock. `busy` reports that another process, such
    // as the running game, owns it.
    bool Open(std::string& error, bool& busy);
    bool Locked() const { return open_; }

    bool List(std::vector<std::string>& savePaths, std::string& error) override;
    bool Read(std::string_view savePath, std::vector<std::uint8_t>& bytes,
              std::string& error) override;
    bool Write(std::string_view savePath, std::span<const std::uint8_t> bytes,
               std::string& error) override;
    bool Remove(std::string_view savePath, std::string& error) override;

private:
    std::filesystem::path Resolve(std::string_view savePath, std::string& error) const;

    std::filesystem::path root_;
    storage::DirectoryLock lock_;
    bool open_ = false;
};

}  // namespace openshao::sync
