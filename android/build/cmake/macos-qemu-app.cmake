if(NOT DEFINED PICO_EMULATOR_APP_DIR OR
   NOT DEFINED PICO_EMULATOR_EXECUTABLE OR
   NOT DEFINED PICO_EMULATOR_ENTITLEMENTS OR
   NOT DEFINED PICO_EMULATOR_PLIST)
  message(FATAL_ERROR "Incomplete PICO Emulator.app packaging arguments")
endif()

set(_app_contents "${PICO_EMULATOR_APP_DIR}/Contents")
set(_app_macos "${_app_contents}/MacOS")
set(_app_executable "${_app_macos}/${PICO_EMULATOR_EXECUTABLE}")
get_filename_component(_app_parent "${PICO_EMULATOR_APP_DIR}" DIRECTORY)
set(_legacy_executable "${_app_parent}/${PICO_EMULATOR_EXECUTABLE}")

# Create the standard Bundle layout and remove icon files from older builds.
file(MAKE_DIRECTORY "${_app_macos}")
file(REMOVE "${_app_contents}/Resources/mac_emulator_icon.icns")

# Move the installed executable into Contents/MacOS when packaging an install.
if(DEFINED PICO_EMULATOR_INPUT_EXECUTABLE AND
   EXISTS "${PICO_EMULATOR_INPUT_EXECUTABLE}")
  file(REMOVE "${_app_executable}")
  file(RENAME "${PICO_EMULATOR_INPUT_EXECUTABLE}" "${_app_executable}")
endif()
file(REMOVE "${_legacy_executable}")

if(NOT EXISTS "${_app_executable}")
  message(FATAL_ERROR "QEMU executable was not found: ${_app_executable}")
endif()
if(NOT EXISTS "${PICO_EMULATOR_PLIST}")
  message(FATAL_ERROR "Bundle plist was not found: ${PICO_EMULATOR_PLIST}")
endif()
if(PICO_EMULATOR_SIGN AND NOT EXISTS "${PICO_EMULATOR_ENTITLEMENTS}")
  message(FATAL_ERROR "Bundle entitlements were not found: ${PICO_EMULATOR_ENTITLEMENTS}")
endif()

# Install the generated Bundle metadata after the executable is in place.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${PICO_EMULATOR_PLIST}"
          "${_app_contents}/Info.plist"
  RESULT_VARIABLE _plist_copy_result)
if(_plist_copy_result)
  message(FATAL_ERROR "Failed to copy Bundle plist")
endif()

# Sign the complete Bundle only for native macOS builds.
if(PICO_EMULATOR_SIGN)
  if(NOT EXISTS "/usr/bin/codesign")
    message(FATAL_ERROR "codesign was not found")
  endif()
  execute_process(
    COMMAND /usr/bin/codesign
            --force
            --deep
            --sign -
            --entitlements
            "${PICO_EMULATOR_ENTITLEMENTS}"
            "${PICO_EMULATOR_APP_DIR}"
    RESULT_VARIABLE _sign_result)
  if(_sign_result)
    message(FATAL_ERROR "Failed to sign PICO Emulator.app")
  endif()
endif()
