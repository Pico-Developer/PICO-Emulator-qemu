#pragma once

#include <vector>

#include "mini_chromium/base/files/file_path.h"

namespace android {
namespace crashreport {

// Prepares placeholder attachment paths that will later be populated with
// guest-provided crash artifacts and request state.
void PrepareCrashArtifactAttachments(
        std::vector<::base::FilePath>* attachments);

// Registers the guest crash artifact callback on the host pipe service.
void RegisterCrashArtifactPipe();

// Requests guest crash artifacts and returns true when at least one requested
// artifact is collected successfully.
bool CaptureCrashArtifactsBestEffort();

}  // namespace crashreport
}  // namespace android
