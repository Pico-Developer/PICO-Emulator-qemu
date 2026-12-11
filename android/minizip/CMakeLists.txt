android_add_executable(
  TARGET  minizip INSTALL .
  LICENSE Zlib
  LIBNAME MiniZip
  URL "https://github.com/madler/zlib/blob/v1.2.8/contrib/minizip"
  REPO "${CMAKE_CURRENT_SOURCE_DIR}"
  NOTICE "REPO/MiniZip64_info.txt"
  SRC # cmake-format: sortable
      ioapi.c
      minizip.c
      mztools.c 
      zip.c
      WINDOWS iowin32.c
  DEPS zlib)

# 添加编译选项来屏蔽警告
android_target_compile_options( minizip Clang 
                               PRIVATE 
				"-Wno-deprecated-non-prototype"
			        "-Wno-incompatible-pointer-types-discards-qualifiers"
                              )
