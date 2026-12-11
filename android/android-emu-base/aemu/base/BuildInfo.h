// Copyright 2026 ByteDance Ltd.
//
// SPDX-License-Identifier: Apache-2.0

#pragma once

#ifndef AEMU_BUILD_INFO_PRODUCT_COMPONENT
#define AEMU_BUILD_INFO_PRODUCT_COMPONENT ""
#endif

#ifndef AEMU_BUILD_INFO_PDM_BUILD_NUMBER
#define AEMU_BUILD_INFO_PDM_BUILD_NUMBER ""
#endif

namespace android {
namespace base {

// Provides build metadata injected by the build system.
class BuildInfo final {
public:
    BuildInfo() = delete;

    // Product component used to correlate crashes with the owning product.
    static const char* productComponent() {
        return AEMU_BUILD_INFO_PRODUCT_COMPONENT;
    }

    // PDM build number used to map crash records back to a server build.
    static const char* pdmBuildNumber() {
        return AEMU_BUILD_INFO_PDM_BUILD_NUMBER;
    }
};

}  // namespace base
}  // namespace android
