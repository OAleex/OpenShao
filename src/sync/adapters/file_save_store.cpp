#include "file_save_store.h"
#include "file_ops.h"
#include "sync/domain/path.h"
#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <iterator>
#include <utility>

namespace fs = std::filesystem;

namespace openshao::sync {
namespace {

std::string Fold(std::string value) {
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

std::string Posix(const fs::path& relative) {
    std::string out;
    for (const auto& part : relative) {
        if (!out.empty()) out.push_back('/');
        out += files::Utf8(part);
    }
    return out;
}

bool EndsWith(const std::string& value, std::string_view suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool Skipped(const fs::path& relative) {
    for (const auto& part : relative) {
        const std::string name = Fold(files::Utf8(part));
        if (!name.empty() && name.front() == '.') return true;
        if (name.find(".writing-") != std::string::npos) return true;
        if (name.find(".damaged-") != std::string::npos) return true;
        if (EndsWith(name, ".tmp") || EndsWith(name, ".old") || EndsWith(name, ".new")) return true;
    }
    return false;
}

bool UnderSaveArea(const fs::path& relative) {
    auto part = relative.begin();
    if (part == relative.end() || Fold(files::Utf8(*part)) != "e") return false;
    ++part;
    return part != relative.end() && Fold(files::Utf8(*part)) == "udata";
}

bool IsPageName(const std::string& folded) {
    constexpr std::string_view prefix = "openshao-save-page-";
    if (folded.size() != prefix.size() + 6 || !folded.starts_with(prefix)) return false;
    return std::isdigit(static_cast<unsigned char>(folded[prefix.size()])) &&
           std::isdigit(static_cast<unsigned char>(folded[prefix.size() + 1])) &&
           folded.substr(prefix.size() + 2) == ".bin";
}

// Root save files sit beside the console drives, not under E/UDATA.
bool SaveRootFile(const fs::path& relative) {
    if (std::distance(relative.begin(), relative.end()) != 1) return false;
    const std::string name = Fold(files::Utf8(*relative.begin()));
    return IsPageName(name) || name == "openshao-monk.bin" ||
           name == "openshao-survival-unlock.dat";
}

// Only the save tree is scanned; other console folders never hold saves.
bool SaveDirectory(const fs::path& relative) {
    auto part = relative.begin();
    if (part == relative.end() || Fold(files::Utf8(*part)) != "e") return false;
    ++part;
    return part == relative.end() || Fold(files::Utf8(*part)) == "udata";
}

bool ReadFile(const fs::path& path, std::vector<std::uint8_t>& bytes, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        error = ec ? "cannot inspect " + files::Utf8(path) : "not a regular save file";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot read " + files::Utf8(path);
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    if (input.bad()) {
        error = "cannot read " + files::Utf8(path);
        return false;
    }
    return true;
}

}  // namespace

FileSaveStore::FileSaveStore(fs::path saveRoot) : root_(std::move(saveRoot)) {}

bool FileSaveStore::Open(std::string& error, bool& busy) {
    busy = false;
    error.clear();
    if (open_) return true;
    std::error_code ec;
    if (root_.empty()) {
        error = "save folder is not configured";
        return false;
    }
    root_ = fs::absolute(root_).lexically_normal();
    fs::create_directories(root_, ec);
    if (ec) {
        error = "cannot create the save folder";
        return false;
    }
    if (!lock_.Acquire(root_, error, &busy)) return false;
    open_ = true;
    return true;
}

bool FileSaveStore::List(std::vector<std::string>& savePaths, std::string& error) {
    savePaths.clear();
    error.clear();
    if (!open_) {
        error = "save folder is not locked";
        return false;
    }
    std::error_code ec;
    fs::recursive_directory_iterator it(
        root_, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        error = "cannot read the save folder";
        return false;
    }
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            error = "cannot read the save folder";
            return false;
        }
        const fs::path relative = it->path().lexically_relative(root_);
        if (relative.empty() || Skipped(relative)) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            ec.clear();
            continue;
        }
        if (it->is_symlink(ec)) {
            error = "symbolic links are not supported in the save folder";
            return false;
        }
        if (it->is_directory(ec)) {
            if (!SaveDirectory(relative)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        if (!UnderSaveArea(relative) && !SaveRootFile(relative)) continue;
        const std::string path = Posix(relative);
        if (!files::SafeRelative(path)) {
            error = "the save folder contains an unsupported name";
            return false;
        }
        savePaths.push_back(path);
    }
    std::sort(savePaths.begin(), savePaths.end());
    return true;
}

fs::path FileSaveStore::Resolve(std::string_view savePath, std::string& error) const {
    if (!open_) {
        error = "save folder is not locked";
        return {};
    }
    if (!files::SafeRelative(savePath)) {
        error = "unsafe save path";
        return {};
    }
    const fs::path file = root_ / files::FromUtf8(savePath);
    if (!files::Within(file, root_)) {
        error = "save path escapes the save folder";
        return {};
    }
    return file;
}

bool FileSaveStore::Read(std::string_view savePath, std::vector<std::uint8_t>& bytes,
                         std::string& error) {
    bytes.clear();
    error.clear();
    const fs::path file = Resolve(savePath, error);
    if (file.empty()) return false;
    return ReadFile(file, bytes, error);
}

bool FileSaveStore::Write(std::string_view savePath, std::span<const std::uint8_t> bytes,
                          std::string& error) {
    error.clear();
    const fs::path file = Resolve(savePath, error);
    if (file.empty()) return false;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
        error = "cannot create the save folder";
        return false;
    }
    try {
        std::string_view text;
        if (!bytes.empty())
            text = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        files::AtomicWrite(file, text);
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
    return true;
}

bool FileSaveStore::Remove(std::string_view savePath, std::string& error) {
    error.clear();
    const fs::path file = Resolve(savePath, error);
    if (file.empty()) return false;
    std::error_code ec;
    fs::remove(file, ec);
    if (ec) {
        error = "cannot remove a save file";
        return false;
    }
    return true;
}

}  // namespace openshao::sync
