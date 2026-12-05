# The configuration examples; see README.md here. Built with
# ARUDE_BUILD_CONFIG_EXAMPLES, which is off by default.

function(arude_config_example name)
  add_executable(arude_${name} ${name}.cpp)
  set_target_properties(arude_${name} PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                 CXX_STANDARD_REQUIRED ON
                                                 CXX_EXTENSIONS OFF)
  target_link_libraries(arude_${name} PRIVATE ${PROJECT_NAME} ${ARGN})
endfunction()

# ---- Files and memory ----

# These need nothing but the library, and run to the end on their own, so each
# is a test as well: one that fails stops being an example.
foreach(example IN ITEMS toml_file_example xml_memory_example)
  arude_config_example(${example})
  if(BUILD_TESTING)
    add_test(NAME arude_${example} COMMAND arude_${example})
  endif()
endforeach()

# ---- HTTPS ----

# OpenSSL comes from the system rather than CPM; README.md here says why. The
# example needs a server to fetch from, so it is not a test.
find_package(OpenSSL 3.0 QUIET)

if(NOT OpenSSL_FOUND)
  message(STATUS "libarude: OpenSSL 3 not found, so the HTTPS configuration example is not built.")
  return()
endif()

# Asio without Boost is a header tree and has no CMake of its own, so it is
# downloaded only, and its include directory named here.
CPMAddPackage(
  NAME asio
  GITHUB_REPOSITORY chriskohlhoff/asio
  GIT_TAG asio-1-39-0
  DOWNLOAD_ONLY YES)

find_package(Threads REQUIRED)

arude_config_example(https_config_example OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
target_include_directories(arude_https_config_example SYSTEM PRIVATE "${asio_SOURCE_DIR}/include")
target_compile_definitions(arude_https_config_example PRIVATE ASIO_STANDALONE ASIO_NO_DEPRECATED)
