# The scripting example; see README.md here. Built with
# ARUDE_BUILD_SCRIPT_EXAMPLES, which is on when libarude is the top-level
# project.

add_executable(arude_addon_host_example addon_host_example.cpp)
set_target_properties(arude_addon_host_example PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                          CXX_STANDARD_REQUIRED ON
                                                          CXX_EXTENSIONS OFF)
target_link_libraries(arude_addon_host_example PRIVATE ${PROJECT_NAME})

# It runs to the end on its own and checks what it does, so it is a test as
# well: phase 4's measure of done, that nothing an addon registered survives
# its reload, is checked on every build.
if(BUILD_TESTING)
  add_test(NAME arude_addon_host_example
           COMMAND arude_addon_host_example "${CMAKE_CURRENT_SOURCE_DIR}/addons"
                   "${CMAKE_CURRENT_BINARY_DIR}/addon_host_example_work")
endif()

# A host to attach VS Code to, through .vscode/launch.json here. It waits for
# Enter, so it is no test; and its debug server needs Asio, which a build
# with ARUDE_NO_NET has not fetched.
if(NOT ARUDE_NO_NET)
  add_executable(arude_debug_host_example debug_host_example.cpp)
  set_target_properties(arude_debug_host_example PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                            CXX_STANDARD_REQUIRED ON
                                                            CXX_EXTENSIONS OFF)
  target_link_libraries(arude_debug_host_example PRIVATE ${PROJECT_NAME})
endif()
