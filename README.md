# PICO Emulator QEMU

This repository contains the QEMU-based virtual machine core and Android
Emulator host components used by PICO Emulator. It provides CPU and memory
virtualization, virtual device emulation, guest system startup and integration
with the emulator's host services.

The repository is checked out at `external/qemu` in the complete PICO Emulator
source tree. Use the
[PICO Emulator manifest](https://github.com/Pico-Developer/PICO-Emulator-manifest)
as the entry point for obtaining all source repositories and dependencies,
platform-specific build instructions, and emulator setup and usage
documentation. Build PICO Emulator from that complete source checkout.

License scopes and third-party attribution are indexed in [LICENSES](LICENSES/README.md).

The following sections describe the upstream Android Emulator and are retained
as reference documentation.

The Android Emulator allows you to test your Android apps on a variety of virtual devices and API levels without needing physical devices. It simulates almost all features of a real Android device, including phone calls, text messages, location, network speeds, sensors, and access to the Google Play Store.

## Getting Started

* Install [Android Studio](https://developer.android.com/studio) and the required SDKs.
* Install the official emulator and create Android Virtual Devices (AVDs).
* Follow platform-specific instructions for Linux, Mac, or Windows:

  * [On Linux](android/docs/LINUX-DEV.md)
  * [On Mac](android/docs/DARWIN-DEV.md)
  * [On Windows](android/docs/WINDOWS-DEV.md)

### Sending patches

Here you can find details on [submitting patches](https://source.android.com/docs/setup/contribute/submit-patches).
