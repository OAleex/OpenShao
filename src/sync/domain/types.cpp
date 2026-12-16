#include "types.h"

namespace openshao::sync {

const char* ToString(SyncStatus status) {
    switch (status) {
        case SyncStatus::SignedOut: return "signed_out";
        case SyncStatus::Authorizing: return "authorizing";
        case SyncStatus::Idle: return "idle";
        case SyncStatus::Syncing: return "syncing";
        case SyncStatus::Success: return "success";
        case SyncStatus::Conflict: return "conflict";
        case SyncStatus::Offline: return "offline";
        case SyncStatus::Busy: return "busy";
        case SyncStatus::Error: return "error";
    }
    return "error";
}

const char* ToString(SyncErrorCode code) {
    switch (code) {
        case SyncErrorCode::None: return "none";
        case SyncErrorCode::Offline: return "offline";
        case SyncErrorCode::Unauthorized: return "unauthorized";
        case SyncErrorCode::Forbidden: return "forbidden";
        case SyncErrorCode::Conflict: return "conflict";
        case SyncErrorCode::CorruptRemote: return "corrupt_remote";
        case SyncErrorCode::Busy: return "busy";
        case SyncErrorCode::DiskFull: return "disk_full";
        case SyncErrorCode::Io: return "io";
        case SyncErrorCode::Protocol: return "protocol";
        case SyncErrorCode::Cancelled: return "cancelled";
        case SyncErrorCode::Unknown: return "unknown";
    }
    return "unknown";
}

}  // namespace openshao::sync
