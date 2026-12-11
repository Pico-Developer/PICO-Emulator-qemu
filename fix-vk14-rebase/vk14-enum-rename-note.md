# vk14 rebase: SELECTED_RENDERER enum rename note

## What changed

File: `android/android-ui/modules/aemu-gl-init/src/android/opengl/emugl_config.cpp`

All references to the removed/renamed `SELECTED_RENDERER_*` enum names were
updated to the names that currently exist in gfxstream's
`host/include/render-utils/renderer_enums.h`.

### Rename mapping

Effective modes (values that gfxstream still handles at runtime):

| old name | new name |
|---|---|
| `SELECTED_RENDERER_SWIFTSHADER` | `SELECTED_RENDERER_SWIFTSHADER_INDIRECT` |
| `SELECTED_RENDERER_ANGLE` | `SELECTED_RENDERER_ANGLE_INDIRECT` |

Deprecated modes (gfxstream never handled these at runtime; only the enum name
was kept as a placeholder):

| old name | new name |
|---|---|
| `SELECTED_RENDERER_OFF` | `SELECTED_RENDERER_OFF_DEPRECATED` |
| `SELECTED_RENDERER_GUEST` | `SELECTED_RENDERER_GUEST_DEPRECATED` |
| `SELECTED_RENDERER_MESA` | `SELECTED_RENDERER_MESA_DEPRECATED` |
| `SELECTED_RENDERER_ANGLE9` | `SELECTED_RENDERER_ANGLE9_DEPRECATED` |
| `SELECTED_RENDERER_ANGLE9_INDIRECT` | `SELECTED_RENDERER_ANGLE9_INDIRECT_DEPRECATED` |

Unchanged: `SELECTED_RENDERER_UNKNOWN`, `SELECTED_RENDERER_HOST`,
`SELECTED_RENDERER_SWIFTSHADER_INDIRECT`, `SELECTED_RENDERER_ANGLE_INDIRECT`,
`SELECTED_RENDERER_LAVAPIPE`, `SELECTED_RENDERER_ERROR`.

### Duplicate case removal in `emuglConfig_renderer_to_string()`

Because the rename folds `SWIFTSHADER`(5) into `SWIFTSHADER_INDIRECT`(8) and
`ANGLE`(6) into `ANGLE_INDIRECT`(9), the `switch` in
`emuglConfig_renderer_to_string()` ended up with two `case` labels for the same
value, which is a compile error (`duplicate case value`). The two legacy cases
(previously `SWIFTSHADER -> "Swiftshader"` and `ANGLE -> "Angle"`) were removed,
keeping the original `_INDIRECT` cases
(`SWIFTSHADER_INDIRECT -> "Swiftshader Indirect"`,
`ANGLE_INDIRECT -> "Angle Indirect"`). This only affects the human-readable
renderer name used for logging/display, not any rendering logic.

## Why this mapping

- The numeric values of the enum did NOT change across the gfxstream rename.
  gfxstream commit `647812b64` ("Deprecate unsupported renderer modes") only
  renamed the identifiers, keeping `OFF=2, GUEST=3, MESA=4,
  SWIFTSHADER_DEPRECATED=5, ANGLE_DEPRECATED=6, ANGLE9_DEPRECATED=7,
  SWIFTSHADER_INDIRECT=8, ANGLE_INDIRECT=9, ANGLE9_INDIRECT_DEPRECATED=10`,
  and added `LAVAPIPE=11`. So the integer passed between qemu and gfxstream is
  unchanged and there is no cross-process incompatibility.
- At runtime gfxstream only handles `SELECTED_RENDERER_HOST`,
  `SELECTED_RENDERER_SWIFTSHADER_INDIRECT`, `SELECTED_RENDERER_ANGLE_INDIRECT`,
  and `SELECTED_RENDERER_LAVAPIPE`. The effective legacy names
  (`SWIFTSHADER`, `ANGLE`) are therefore mapped to their `_INDIRECT`
  equivalents so those modes keep working; the truly dead ones are mapped to
  the `_DEPRECATED` placeholders (behavior unchanged, they were never handled).
- PICO local customization in this file is preserved as-is:
  - `force_swiftshader = false;` in `emuglConfig_init` (PICO uses the vulkan
    backend, so ANGLE does not need to be forced off).
  - `ANDROID_EMU_VK_ICD=moltenvk` under `__APPLE__` in `emuglConfig_setupEnv`.

## Upstream references

- gfxstream: `647812b64` "Deprecate unsupported renderer modes" (the rename
  that this change follows).
- qemu upstream intent: `ec04863a4e` "Remove unsupported gpu modes" (aligns the
  effective-mode mapping to `SWIFTSHADER_INDIRECT` / `ANGLE_INDIRECT`). We did
  not cherry-pick it wholesale to avoid dropping modes and to preserve the PICO
  customization; this rename lands the same enum-mapping intent with the
  smallest change.
