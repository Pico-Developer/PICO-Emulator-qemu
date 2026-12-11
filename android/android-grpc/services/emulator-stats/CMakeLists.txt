android_grpc_service_lib(
  TARGET emulator-stats-service SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/proto
  SOURCES emulator_stats.proto)

# Lets distribute the proto file
if(OPTION_PACKAGE_PROTOCOL_FILES)
  install(FILES proto/emulator_stats.proto DESTINATION lib)
endif()

add_subdirectory(server)
