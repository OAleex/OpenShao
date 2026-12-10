#pragma once
#include "sync/ports/http_transport.h"
#include <memory>

namespace openshao::sync {

// Returns the platform HTTPS client. The sync layer never calls WinHTTP or
// libcurl directly; only this factory and the two adapter files do.
std::unique_ptr<HttpTransport> MakeHttpTransport();

}  // namespace openshao::sync
