# License and attribution index

The upstream [LICENSE](../LICENSE), [COPYING](../COPYING), [NOTICE](../NOTICE),
and individual source-file notices retain their original scopes. This directory
collects additional license material; it does not relicense the repository.

| Component / location | License and attribution material | Scope / source information |
| --- | --- | --- |
| QEMU | [LICENSE](../LICENSE), [COPYING](../COPYING) | Follow the original file-level terms, including GPL version restrictions. |
| Android Emulator code | [Apache-2.0](LICENSE.APACHE2), [NOTICE](../NOTICE) | Applies where declared by the original files, not to every third-party component. |
| MiniZip 1.1 / ZIP64, `android/minizip/` | [Original MiniZip documentation and Zlib terms](LICENSE.MINIZIP), [source notices](../android/minizip/) | Preserve the Gilles Vollant, Mathias Svensson, Even Rouault and other original notices, including the additional Info-ZIP attribution in applicable files. |
| protobuf26 tool copy, `android/third_party/chromium/depot_tools/third_party/protobuf26/` | [Original BSD notice](LICENSE.PROTOBUF26), [local version / rename notes](../android/third_party/chromium/depot_tools/third_party/protobuf26/README.chromium) | The local notes identify version 2.6.0 build 0. This is separate from the emulator's runtime dependency. |
| Protocol Buffers runtime dependency | [Original protobuf license](LICENSE.PROTOBUF), [build integration](../android/third_party/protobuf/CMakeLists.txt) | Source is the separate `external/protobuf` project selected by the release manifest; use its actual revision and notices. |
| utf8_range in that protobuf dependency | [Original MIT notice](LICENSE.UTF8_RANGE) | Covers utf8_range, not all protobuf code. |
| FFmpeg and linked x264/libvpx prebuilts | [Scope and source requirements](LICENSE.FFMPEG), [FFmpeg distribution notice](NOTICE.FFMPEG), [x264 notice](NOTICE.X264), [GPL text](GPL-2.0), [LGPL text](LGPL-2.1), [libvpx notice](LICENSE.VPX) | Versions and configurations vary by platform. Retain the corresponding source, patches and build materials for the exact distributed libraries. |
| Other dependencies | Existing `LICENSE.*` files here and license/NOTICE files in [android/third_party](../android/third_party/) | Component-local and file-level notices continue to apply. This table is not a replacement for their full inventory. |

The build's `android_license` / `finalize_all_licenses` mechanism aggregates
registered material into installed `NOTICE.txt` and `NOTICE.csv`. Additional
source-only material remains with its component. Binary distributors must check
the actual installed notices and satisfy each component's source and other
distribution requirements.
