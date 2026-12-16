#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openshao::sync {

// Save paths are POSIX and relative to the save root. Backups, locks and
// temporary files are excluded by the implementation.
class SaveStore {
public:
    virtual ~SaveStore() = default;
    virtual bool List(std::vector<std::string>& savePaths, std::string& error) = 0;
    virtual bool Read(std::string_view savePath, std::vector<std::uint8_t>& bytes,
                      std::string& error) = 0;
    virtual bool Write(std::string_view savePath, std::span<const std::uint8_t> bytes,
                       std::string& error) = 0;
    // Removing an absent save is not an error.
    virtual bool Remove(std::string_view savePath, std::string& error) = 0;
};

}  // namespace openshao::sync
