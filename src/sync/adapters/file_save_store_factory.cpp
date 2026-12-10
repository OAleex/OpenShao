#include "file_save_store_factory.h"
#include <utility>

namespace openshao::sync {

FileSaveStoreFactory::FileSaveStoreFactory(std::filesystem::path saveRoot)
    : root_(std::move(saveRoot)) {}

SaveStore* FileSaveStoreFactory::Open(std::string& error, bool& busy) {
    Close();
    store_ = std::make_unique<FileSaveStore>(root_);
    if (!store_->Open(error, busy)) {
        store_.reset();
        return nullptr;
    }
    return store_.get();
}

void FileSaveStoreFactory::Close() { store_.reset(); }

}  // namespace openshao::sync
