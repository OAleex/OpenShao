#pragma once
#include <chrono>
#include <filesystem>
#include <string>

namespace openshao::paths {
// lock_timeout lets a replacement process wait for the exiting session to release the data folder.
bool Initialize(const std::filesystem::path& executable, bool isolated,
                const std::filesystem::path& requested, std::string& error, bool read_only = false,
                std::chrono::milliseconds lock_timeout = std::chrono::milliseconds(0));
const std::filesystem::path& Root();
std::filesystem::path Config();
std::filesystem::path Logs();
std::filesystem::path Cache();
std::filesystem::path Crashes();
std::filesystem::path Captures();
std::filesystem::path Selection();
std::filesystem::path Mods();
const std::filesystem::path& SaveRoot();
const std::string& MoveWarning();
bool ChangeFolders(const std::filesystem::path& data, const std::filesystem::path& saves, std::string& error);
bool DataFolderOverridden();
// Lets a replacement process, such as the updated executable, lock the data folder.
void ReleaseDataLock();
// True after Initialize failed because another OpenShao process uses the data folder.
bool DataInUse();
std::string Description();
void ReportError(const std::wstring& reason, const std::filesystem::path& dump = {});
}
