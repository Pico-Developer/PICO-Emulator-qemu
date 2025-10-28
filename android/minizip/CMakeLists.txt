android_add_executable(
  TARGET  minizip INSTALL .
  LICENSE Apache-2.0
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

