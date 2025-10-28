// Copyright 2015 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "android/version.h"
#include "aemu/base/StringFormat.h"
#include "aemu/base/Version.h"
#include "aemu/base/misc/StringUtils.h"

#include <cassert>
#include <istream>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace android {
namespace base {

static constexpr std::string_view kInvalidVersion = "invalid";

static bool isEof(std::istream& in) {
    return in.peek() == std::char_traits<char>::eof();
}

Version Version::getCurrentVersion() {
    static const Version currentVersion =
            Version(EMULATOR_FULL_VERSION_STRING);
    return currentVersion;
}

/*
 * 1. ver
 * 2. ver-build
 * 3. ver-build-release
 *
 * where ver is:
 *
 * a. major
 * b. major.minor
 * c. major.minor.micro
 *
 */
Version::Version(const char* ver) : mData() {
    auto testMatch = [](const std::string& input) -> bool {
        std::regex pattern(R"((\d+)(.\d+)?(.\d+)?(-(\d+))?(-(0|1))?)");
        return std::regex_match(input, pattern);
    };
    if (!ver || !testMatch(ver)) {
        *this = invalid();
        return;
    }

    // {ver, build, release}
    // build and release are optional
    std::vector<std::string> units = android::base::Split(ver, "-");

    // ver -> {major, minor, micro}. The last two are optional
    std::vector<std::string> verUntis = android::base::Split(units[0], ".");

    // is release
    mIsRelease = (units.size() == 3 && units.back() == "1");

    // build
    if (units.size() > 1) {
        std::get<kBuild>(mData) = std::stoul(units[1]);
    }

    // versions
    if (verUntis.size() >= 3) {
        std::get<kMicro>(mData) = std::stoul(verUntis[2]);
    }
    if (verUntis.size() >= 2) {
        std::get<kMinor>(mData) = std::stoul(verUntis[1]);
    }
    std::get<kMajor>(mData) = std::stoul(verUntis[0]);
}

std::string Version::toString() const {
    if (!isValid()) {
        return kInvalidVersion.data();
    }

    std::string res = StringFormat("%u.%u.%u", component<kMajor>(),
                                   component<kMinor>(), component<kMicro>());
    if (component<kBuild>() != kNone && component<kBuild>() != 0) {
        StringAppendFormat(&res, "-%u", component<kBuild>());
    }
    if (mIsRelease) {
        StringAppendFormat(&res, "-%d", 1);
    }
    return res;
}

Version::ComponentType& Version::component(Version::Component c) {
    // this has to be a switch: tuple isn't a container, so it doesn't
    // provide runtime indexing
    switch (c) {
        case kMajor:
            return std::get<kMajor>(mData);
        case kMinor:
            return std::get<kMinor>(mData);
        case kMicro:
            return std::get<kMicro>(mData);
        case kBuild:
            return std::get<kBuild>(mData);
    }

    assert(false);
    static ComponentType none = kNone;
    return none;
}

}  // namespace android
}  // namespace base
