android_grpc_service_lib(
  TARGET ui-controller-service SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/proto
  SOURCES ui_controller_service.proto)

# Lets distribute the proto file
if(OPTION_PACKAGE_PROTOCOL_FILES)
  install(FILES proto/ui_controller_service.proto DESTINATION lib)
endif()

add_subdirectory(server)
