#pragma once
#include "sync/adapters/file_save_store.h"
#include "sync/ports/save_store_factory.h"
#include <filesystem>
#include <memory>

namespace openshao::sync {

class FileSaveStoreFactory final : public SaveStoreFactory {
public:
    explicit FileSaveStoreFactory(std::filesystem::path saveRoot);

    SaveStore* Open(std::string& error, bool& busy) override;
    void Close() override;

private:
    std::filesystem::path root_;
    std::unique_ptr<FileSaveStore> store_;
};

}  // namespace openshao::sync
