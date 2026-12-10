#pragma once
#include "sync/ports/browser.h"
#include <memory>

namespace openshao::sync {

std::unique_ptr<Browser> MakeBrowser();

}  // namespace openshao::sync
