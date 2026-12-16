#pragma once
#include <string>

namespace openshao::sync {

class SaveStore;

// Opens the active save folder and holds its lock for one job. Tests implement
// it with an in-memory store.
class SaveStoreFactory {
public:
    virtual ~SaveStoreFactory() = default;
    // Returns nullptr on failure; `busy` reports another process owns the folder.
    virtual SaveStore* Open(std::string& error, bool& busy) = 0;
    virtual void Close() = 0;
};

}  // namespace openshao::sync
