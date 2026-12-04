# The configuration example: a section read from an https:// address. It
# fetches Asio and needs OpenSSL, neither of which the library itself uses, so
# it is a switch of its own and off by default; see ARUDE_BUILD_CONFIG_EXAMPLES
# in the top-level CMakeLists.

# Asio without Boost is a header tree and has no CMake of its own, so it is
# downloaded only, and its include directory named here.
CPMAddPackage(
  NAME asio
  GITHUB_REPOSITORY chriskohlhoff/asio
  GIT_TAG asio-1-39-0
  DOWNLOAD_ONLY YES)

# OpenSSL comes from the system rather than CPM; README.md here says why.
find_package(OpenSSL 3.0 REQUIRED)
find_package(Threads REQUIRED)

add_executable(arude_https_config_example https_config_example.cpp)
set_target_properties(arude_https_config_example PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                            CXX_STANDARD_REQUIRED ON
                                                            CXX_EXTENSIONS OFF)
target_include_directories(arude_https_config_example SYSTEM PRIVATE "${asio_SOURCE_DIR}/include")
target_compile_definitions(arude_https_config_example PRIVATE ASIO_STANDALONE ASIO_NO_DEPRECATED)
target_link_libraries(arude_https_config_example PRIVATE ${PROJECT_NAME} OpenSSL::SSL OpenSSL::Crypto
                                                         Threads::Threads)
