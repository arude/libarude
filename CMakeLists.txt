cmake_minimum_required(VERSION 4.2)

# ---- Project ----

# Note: update this to your new project's name and version
project(
  libarude
  VERSION 0.1
  LANGUAGES CXX
)

# ---- Include guards ----

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
  message(
    FATAL_ERROR
      "In-source builds not allowed. Please make a new directory (called a build directory) and run CMake from there."
  )
endif()

# ---- Static analysis ----

# clang-tidy needs a compilation database. Always generated: it costs nothing
# and editors and language servers use it too.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---- Language standard ----

# Prefer 26, fall back to 23 where the compiler cannot do it. CMake populates
# CMAKE_CXX_COMPILE_FEATURES from the actual compiler, so this asks the
# toolchain rather than guessing from its version.
if("cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  set(arude_default_standard 26)
else()
  set(arude_default_standard 23)
endif()

set(ARUDE_CXX_STANDARD ${arude_default_standard} CACHE STRING "C++ standard to build with")
set_property(CACHE ARUDE_CXX_STANDARD PROPERTY STRINGS 23 26)
message(STATUS "libarude: building as C++${ARUDE_CXX_STANDARD}")

# ---- std::stacktrace runtime ----

include(cmake/stacktrace.cmake)

arude_find_stacktrace_library(ARUDE_STACKTRACE_LIBRARY ${ARUDE_CXX_STANDARD})

# ---- Exception base ----

# Derives arude::exception from std::runtime_error, so a std::exception handler
# catches it; see arude/exception.hpp. The setting changes the exception's base
# class and layout, and the parts of libarude compiled into it throw it, so the
# library and everything linking it have to agree. That is why it is an option
# with a PUBLIC definition rather than a macro a consumer defines for itself. A
# consumer that defines it anyway, against a library built without it, fails to
# link; see arude/detail/exception_base_check.hpp.
option(ARUDE_EXCEPTION_RUNTIME_ERROR_BASE "Derive arude exceptions from std::runtime_error" OFF)

# ---- Signal default thread policy ----

# Makes arude::sigslot::sig single-threaded where no thread policy is named;
# see arude/sigslot/thread_policy.hpp. The default is part of the type of every
# signal that does not name a policy, so a class holding one has a different
# layout under each setting, and the library and everything linking it have to
# agree. That is why it is an option with a PUBLIC definition, exactly as with
# the exception base above. A consumer that defines it anyway, against a
# library built without it, fails to link.
option(ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT "Make signals single-threaded unless told otherwise" OFF)

# ---- Coverage ----

option(ARUDE_ENABLE_COVERAGE "Build with coverage instrumentation" OFF)

# ---- Add dependencies via CPM ----
# see https://github.com/TheLartians/CPM.cmake for more info

include(cmake/CPM.cmake)

# The enum helpers are built on magic_enum. Unlike Catch2 and Google Benchmark
# below it is not optional: it is a dependency of the library itself, so it is
# fetched before any target is created rather than behind a feature switch.
#
# Its examples, tests and install rules key off whether it is the top-level
# project, so as a subproject they are already off and need no overriding here.
CPMAddPackage("gh:Neargye/magic_enum@0.10.0")

# Logging is built on spdlog, which is a dependency of the library for the same
# reason magic_enum is, and so is fetched here rather than behind a switch.
#
# Its example and install rules key off whether it is the top-level project, so
# as a subproject they are already off; its tests and benchmarks default off
# whoever builds it.

# Format through std::format rather than through fmt. This takes
# src/bundled_fmtlib_format.cpp out of spdlog's own source list, so no fmt is
# compiled and no header of it is ever included, and no separate fmt package is
# fetched either. What it cannot do is keep fmt off the disk: the bundled copy
# lives inside spdlog's repository, so it arrives with the download and then
# sits there unread.
#
# spdlog puts this definition on its target as PUBLIC, so our translation units
# inherit it and cannot disagree with the compiled library about which
# formatting back end is in use.
set(SPDLOG_USE_STD_FORMAT ON)

CPMAddPackage("gh:gabime/spdlog@1.17.0")

# With the option above spdlog builds itself as C++20, which is the floor
# std::format needs rather than the standard the rest of this project uses, and
# that is not close enough. Its format_string_t is std::format_string only
# where __cpp_lib_format reaches 202207L, which the standard libraries report
# at C++23 and not at C++20, and a plain std::string_view below that. Left
# alone, the compiled library takes one and the headers we include take the
# other, under the same name — an ODR violation whether or not a given build
# happens to survive it. Building spdlog at our standard keeps the two halves
# in step, exactly as with Catch2 below.
if(TARGET spdlog)
  set_target_properties(spdlog PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                          CXX_STANDARD_REQUIRED ON
                                          CXX_EXTENSIONS OFF)
endif()

# ---- Unicode ----

# utfcpp converts between UTF-8, UTF-16 and UTF-32 and validates each, in place
# of the <codecvt> facets and std::wstring_convert, which C++17 deprecated and
# C++26 removes. It is fetched unconditionally, like magic_enum, rather than
# behind a switch, because TagLib, which the planned media metadata reader is
# to be built on, cannot be built without it. TagLib looks for an installed
# utfcpp first and falls back to a git submodule of its own; fetching it here,
# before TagLib is ever added, means TagLib finds this copy and the submodule
# is never needed. A switch would only offer a build that breaks the moment
# TagLib arrives. It is header-only and nothing of it is compiled, so fetching
# it costs a download and nothing more.
#
# The package is named utf8cpp, which is the project name utfcpp gives itself
# and the name TagLib passes to find_package. CPM writes a package
# configuration under that name, so a find_package(utf8cpp) anywhere later in
# this build resolves to this copy rather than to whatever is installed, or to
# nothing. TagLib links utf8::cpp where that target exists and utf8cpp where it
# does not; utfcpp itself defines utf8cpp, which is enough. The long form is
# needed only to set that name: the one-line form would call it utfcpp, after
# the repository. EXCLUDE_FROM_ALL and SYSTEM are what the one-line form
# implies, so its headers' warnings stay out of ours, as with toml11 below.
CPMAddPackage(
  NAME utf8cpp
  GITHUB_REPOSITORY nemtrif/utfcpp
  VERSION 5.0.1
  EXCLUDE_FROM_ALL YES
  SYSTEM YES)

# ---- Execution ----

# arude/exec/ is built on stdexec, NVIDIA's reference implementation of the
# C++26 std::execution, and is part of the library, so stdexec is fetched as
# unconditionally as magic_enum. It is header-only and nothing of it is
# compiled here.
#
# Pinned to a release tag so that every fresh fetch gets the same source.
# v0.11.0 is the first release with the counting scopes this library uses.
# stdexec's API is still moving towards the standard, so a later tag can break
# the build. To move the pin, change VERSION and GIT_TAG together, then build
# and run the tests with every compiler CI uses. VERSION is part of CPM's cache
# key, so a new one is fetched afresh instead of reusing the old tag's copy.
# The CI caches are keyed on this file and move with it. If a needed fix exists
# only on the default branch, pin a full commit SHA rather than the branch, and
# set VERSION to the release it follows.
set(STDEXEC_BUILD_TESTS OFF)
set(STDEXEC_BUILD_EXAMPLES OFF)
set(STDEXEC_INSTALL OFF)

CPMAddPackage(
  NAME stdexec
  GITHUB_REPOSITORY NVIDIA/stdexec
  VERSION 0.11.0
  GIT_TAG v0.11.0)

# On Windows stdexec backs its parallel scheduler with the Windows thread pool,
# which brings in <windows.h> and with it the min and max macros: std::max then
# fails to compile anywhere after it, in our sources and in a consumer's.
# libarude does not use the parallel scheduler, so the definition is taken off
# the target and stdexec falls back to its portable pool. Setting
# STDEXEC_ENABLE_WINDOWS_THREAD_POOL off is not enough: stdexec adds the
# definition whatever the option says.
#
# At v0.11.0 this is a precaution, not a fix. <windows.h> arrives only where the
# parallel scheduler's implementation is compiled inline, which takes
# STDEXEC_PARALLEL_SCHEDULER_HEADER_ONLY, and that release leaves it to the
# consumer. On the default branch, from commit ab34f116 onwards, the target
# defines it, and every translation unit that includes <stdexec/execution.hpp>
# gets <windows.h>. Keep this block when moving the pin past that commit.
if(TARGET stdexec)
  get_target_property(stdexec_definitions stdexec INTERFACE_COMPILE_DEFINITIONS)
  if(stdexec_definitions)
    list(REMOVE_ITEM stdexec_definitions STDEXEC_ENABLE_WINDOWS_THREAD_POOL)
    set_property(TARGET stdexec PROPERTY INTERFACE_COMPILE_DEFINITIONS "${stdexec_definitions}")
  endif()
endif()

# ---- Configuration support ----

# Configuration support is part of libarude rather than an extra, so the option
# is a way of declining it and not a way of asking for it. Off means the four
# dependencies below are never downloaded, arude/config.hpp is not reachable,
# and nothing else changes.
option(ARUDE_NO_CONFIG "Build without the configuration support" OFF)

if(NOT ARUDE_NO_CONFIG)
  # reflect-cpp does the reflection only, through rfl::Generic; none of its
  # serialization formats is built, because each would bring a parser of its
  # own that drops comments. JSON is switched off explicitly because it is the
  # format reflect-cpp enables by default.
  set(REFLECTCPP_JSON OFF)
  set(REFLECTCPP_BUILD_SHARED OFF)
  set(REFLECTCPP_BUILD_TESTS OFF)
  set(REFLECTCPP_BUILD_BENCHMARKS OFF)

  # Patched so that MSVC can read a struct at all; the patch says why.
  #
  # UPDATE_DISCONNECTED because the patch step cannot run twice. Pinned to a
  # tag rather than a commit, the package's git update step would otherwise run
  # on every configure, and the patch step after it, which finds the patch
  # already applied and fails: an existing build directory could not be
  # configured again, not even to pick up a new source file. Disconnected, both
  # run when the package is first fetched and when its version changes. It goes
  # before PATCHES, which takes every argument after it as a patch file.
  CPMAddPackage(
    NAME reflect-cpp
    GITHUB_REPOSITORY getml/reflect-cpp
    VERSION 0.27.1
    UPDATE_DISCONNECTED YES
    PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/reflect-cpp-view-t-msvc.patch")

  # The parsed file is held in one of these three, chosen because each keeps
  # the comments of what it parses. They are included by src/config alone and
  # never by a header, so they are private dependencies. toml11 is header-only,
  # and patched to refuse a file nested too deeply to parse without overflowing
  # the stack; the patch says why, and UPDATE_DISCONNECTED is there for the
  # reason given for reflect-cpp above. EXCLUDE_FROM_ALL and SYSTEM are what the
  # one-line form implies, so its headers' warnings stay out of ours.
  #
  # pugixml and jsoncpp install their headers and static libraries even as
  # subprojects, unlike toml11, so their install rules are switched off. Being
  # private, they are compiled into this library and nothing that links it
  # needs them installed; left on, every application built on libarude would
  # install both beside itself.
  CPMAddPackage(
    NAME toml11
    GITHUB_REPOSITORY ToruNiina/toml11
    VERSION 4.4.0
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
    UPDATE_DISCONNECTED YES
    PATCHES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/toml11-nesting-depth.patch")
  CPMAddPackage(
    NAME pugixml
    GITHUB_REPOSITORY zeux/pugixml
    VERSION 1.16
    OPTIONS "PUGIXML_BUILD_TESTS OFF" "PUGIXML_INSTALL OFF"
  )
  CPMAddPackage(
    NAME jsoncpp
    GITHUB_REPOSITORY open-source-parsers/jsoncpp
    VERSION 1.9.8
    GIT_TAG 1.9.8
    OPTIONS "JSONCPP_WITH_TESTS OFF"
            "JSONCPP_WITH_INSTALL OFF"
            "JSONCPP_WITH_POST_BUILD_UNITTEST OFF"
            "JSONCPP_WITH_PKGCONFIG_SUPPORT OFF"
            "JSONCPP_WITH_CMAKE_PACKAGE OFF"
            "BUILD_SHARED_LIBS OFF"
            "BUILD_STATIC_LIBS ON"
            "BUILD_OBJECT_LIBS OFF"
  )

  # Built at our standard for the same reason Catch2 is; see the comment there.
  #
  # Position independent because src/config is compiled into this library and
  # calls into these, so a shared build of libarude links their static
  # archives into a shared object, which needs position independent code.
  foreach(config_target IN ITEMS reflectcpp pugixml-static jsoncpp_static)
    if(TARGET ${config_target})
      set_target_properties(${config_target} PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                        CXX_STANDARD_REQUIRED ON
                                                        CXX_EXTENSIONS OFF
                                                        POSITION_INDEPENDENT_CODE ON)
    endif()
  endforeach()
endif()

# ---- Networking ----

# Standalone Asio, without Boost, for the networking to be built on it.
# Fetched by default, so the option declines it, and its polarity follows that
# default exactly as ARUDE_NO_CONFIG's does: on means nothing is downloaded and
# no target is created.
option(ARUDE_NO_NET "Build without standalone Asio for networking" OFF)

if(NOT ARUDE_NO_NET)
  # Asio is header-only and has no CMake of its own, so CPM only downloads it.
  # 1.39.0 is newer than the Asio in any Boost release; nothing here has to
  # match a Boost, so it is pinned to the newest standalone one.
  #
  # The package is named asio so that any other CPMAddPackage of it in this
  # tree resolves to this one rather than fetching a second copy.
  CPMAddPackage(
    NAME asio
    GITHUB_REPOSITORY chriskohlhoff/asio
    GIT_TAG asio-1-39-0
    DOWNLOAD_ONLY YES)

  find_package(Threads REQUIRED)

  # The headers are under include/ at the top of the repository. The repository
  # also has asio/include, but that is only a symlink back to it, which a
  # Windows checkout may not keep.
  #
  # SYSTEM, so Asio's own warnings stay out of our builds and out of
  # clang-tidy's report. ASIO_NO_DEPRECATED keeps code written against it off
  # the interfaces Asio is retiring.
  #
  # Linked into the library below, PUBLIC: arude/net/ is built on it and its
  # headers include it. The script debugger's server uses it as well.
  add_library(${PROJECT_NAME}_net_asio INTERFACE)
  target_include_directories(${PROJECT_NAME}_net_asio SYSTEM INTERFACE "${asio_SOURCE_DIR}/include")
  target_compile_definitions(${PROJECT_NAME}_net_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)
  target_link_libraries(${PROJECT_NAME}_net_asio INTERFACE Threads::Threads)
endif()

# ---- Scripting ----

# Lua and LuaBridge3, for the scripting framework planned in
# docs/script-plan.md. Fetched by default, so the option declines it, with the
# polarity of ARUDE_NO_CONFIG and ARUDE_NO_NET: on means nothing is downloaded
# and no target is created.
option(ARUDE_NO_SCRIPT "Build without Lua scripting" OFF)

# Addon manifests, saved variables and settings are read and written through
# the configuration support, so scripting cannot be built without it. Refused
# here, by name, rather than left to fail later in a header.
if(NOT ARUDE_NO_SCRIPT AND ARUDE_NO_CONFIG)
  message(FATAL_ERROR "libarude: scripting needs the configuration support, which ARUDE_NO_CONFIG has "
                      "switched off. Set ARUDE_NO_SCRIPT=ON as well.")
endif()

if(NOT ARUDE_NO_SCRIPT)
  # Lua has no CMake of its own, so CPM only downloads the release tarball, and
  # the hash pins exactly what was reviewed. lua.org publishes it as the source
  # of record; the GitHub repository is a mirror of the development tree.
  CPMAddPackage(
    NAME lua
    VERSION 5.5.1
    URL https://www.lua.org/ftp/lua-5.5.1.tar.gz
    URL_HASH SHA256=1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce
    DOWNLOAD_ONLY YES)

  # Every .c file is compiled as C++. Lua then raises errors with C++
  # exceptions instead of longjmp, so an error crossing a C++ frame runs that
  # frame's destructors rather than skipping them, which longjmp would do and
  # which is undefined behaviour. The price is that Lua's symbols are mangled as
  # C++: a C Lua elsewhere in the process cannot clash with them, and equally no
  # C Lua module can be linked against them. lua.c and luac.c are the
  # stand-alone interpreter and compiler, each with a main() of its own.
  #
  # LUA_USE_POSIX lets the library use mkstemp and popen instead of the ISO C
  # fallbacks on every POSIX system, Android included. Native module loading
  # (LUA_USE_DLOPEN) stays off: the sandbox never offers package.loadlib, and it
  # would make every consumer link libdl.
  file(GLOB lua_sources CONFIGURE_DEPENDS "${lua_SOURCE_DIR}/src/*.c")
  list(FILTER lua_sources EXCLUDE REGEX "/(lua|luac)\\.c$")
  set_source_files_properties(${lua_sources} PROPERTIES LANGUAGE CXX)

  add_library(${PROJECT_NAME}_script_lua STATIC ${lua_sources})
  set_target_properties(${PROJECT_NAME}_script_lua PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                              CXX_STANDARD_REQUIRED ON
                                                              CXX_EXTENSIONS OFF
                                                              POSITION_INDEPENDENT_CODE ON)
  # SYSTEM, so Lua's headers raise no warnings in our builds or in clang-tidy's
  # report. Include lua.h, lauxlib.h and lualib.h, never lua.hpp: that wraps
  # them in extern "C", which is wrong for a Lua compiled as C++.
  target_include_directories(${PROJECT_NAME}_script_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}/src")
  if(UNIX)
    target_compile_definitions(${PROJECT_NAME}_script_lua PRIVATE LUA_USE_POSIX)
  endif()

  # LuaBridge3 is header-only. The release tarball rather than a git clone,
  # because the repository has luau, ravi and googletest as submodules that a
  # clone would fetch for nothing. It has been in release candidates since
  # 2022, so treat an upgrade as a change of its own.
  CPMAddPackage(
    NAME LuaBridge3
    VERSION 3.0-rc16
    URL https://github.com/kunitoki/LuaBridge3/archive/refs/tags/3.0-rc16.tar.gz
    URL_HASH SHA256=d8707b071263c056bb5f913e576176b3a69e4fd5920e8a058a5152fe404b6068
    DOWNLOAD_ONLY YES)

  # SYSTEM for the same reason as Lua's headers; it also hides LuaBridge3's
  # deprecated std::is_trivial at C++26. Linked into the library privately,
  # below, where the library's link dependencies are.
  add_library(${PROJECT_NAME}_script_luabridge INTERFACE)
  target_include_directories(${PROJECT_NAME}_script_luabridge SYSTEM INTERFACE "${LuaBridge3_SOURCE_DIR}/Source")
  target_link_libraries(${PROJECT_NAME}_script_luabridge INTERFACE ${PROJECT_NAME}_script_lua)
endif()

# ---- SQLite ----

# The wrapper in arude/sqlite/, built on SQLiteCpp. Opt-in for now, so unlike
# ARUDE_NO_CONFIG and ARUDE_NO_NET the option asks rather than declines, and
# off means nothing is downloaded and arude/sqlite.hpp is not reachable.
option(ARUDE_ENABLE_SQLITE "Build the SQLite wrapper, fetching SQLiteCpp and the SQLite it bundles" OFF)

if(ARUDE_ENABLE_SQLITE)
  # 3.4.0 is the C++11 maintenance line's release; the 4.x line on SQLiteCpp's
  # master has none yet. The tag has no leading v, which CPM would otherwise
  # assume, so it is named.
  #
  # SQLITECPP_INTERNAL_SQLITE compiles the SQLite amalgamation SQLiteCpp
  # bundles, so no platform needs SQLite installed, Windows included. cpplint
  # and cppcheck are off because they would run on every build, the first
  # through Python. EXCLUDE_FROM_ALL and SYSTEM keep its targets out of "all"
  # unless linked, and its headers' warnings out of ours.
  CPMAddPackage(
    NAME SQLiteCpp
    GITHUB_REPOSITORY SRombauts/SQLiteCpp
    VERSION 3.4.0
    GIT_TAG 3.4.0
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
    OPTIONS "SQLITECPP_INTERNAL_SQLITE ON"
            "SQLITECPP_RUN_CPPLINT OFF"
            "SQLITECPP_RUN_CPPCHECK OFF"
            "SQLITECPP_BUILD_TESTS OFF"
            "SQLITECPP_BUILD_EXAMPLES OFF"
            "SQLITECPP_INSTALL OFF"
            "SQLITECPP_INCLUDE_SCRIPT OFF")

  # SQLiteCpp is built at our standard for the reason Catch2 is, since
  # src/sqlite includes its headers. Position independent for the reason the
  # configuration support's libraries are: a shared libarude links them in.
  if(TARGET SQLiteCpp)
    set_target_properties(SQLiteCpp PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                               CXX_STANDARD_REQUIRED ON
                                               CXX_EXTENSIONS OFF
                                               POSITION_INDEPENDENT_CODE ON)
  endif()
  if(TARGET sqlite3)
    set_target_properties(sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON)
  endif()
endif()

# ---- Add source files ----

# Note: globbing sources is considered bad practice as CMake's generators may not detect new files
# automatically. Keep that in mind when changing files, or explicitly mention them here.
file(GLOB_RECURSE headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")
file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

# src/config holds the definitions behind arude/config/, which include
# reflect-cpp's headers and those of the three document libraries. With the
# configuration support declined none of them was fetched, so none of it can
# compile, and nothing would call it.
if(ARUDE_NO_CONFIG)
  list(FILTER sources EXCLUDE REGEX "/src/config/")
endif()

# src/script includes Lua's headers, which are not fetched when scripting was
# declined.
if(ARUDE_NO_SCRIPT)
  list(FILTER sources EXCLUDE REGEX "/src/script/")
endif()

# The debug server carries the debugger over TCP through Asio, which is not
# fetched when networking was declined. The session it carries still builds.
if(ARUDE_NO_NET)
  list(FILTER sources EXCLUDE REGEX "/src/script/debug/dap_server\\.cpp$")
endif()

# src/sqlite likewise includes SQLiteCpp, which is only fetched on request.
if(NOT ARUDE_ENABLE_SQLITE)
  list(FILTER sources EXCLUDE REGEX "/src/sqlite/")
endif()

# src/net holds the definitions behind arude/net/, which include Asio. With the
# networking declined Asio was not fetched, so the same applies.
if(ARUDE_NO_NET)
  list(FILTER sources EXCLUDE REGEX "/src/net/")
endif()

# ---- Create library ----

# Note: for header-only libraries change all PUBLIC flags to INTERFACE and create an interface
# target: add_library(${PROJECT_NAME} INTERFACE)
add_library(${PROJECT_NAME} ${headers} ${sources})
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                 CXX_STANDARD_REQUIRED ON
                                                 CXX_EXTENSIONS OFF)

# being a cross-platform target, we enforce standards conformance on MSVC
target_compile_options(${PROJECT_NAME} PUBLIC "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/permissive->")

# /Zc:__cplusplus is for spdlog's sake. spdlog tests __cplusplus directly in
# its headers, and MSVC reports 199711L without this flag whatever standard is
# actually in force. spdlog passes the flag to its own compilation and not to
# ours, so src/log.cpp would disagree with the compiled library over whether
# C++14 exists and take a different definition of spdlog::make_unique. PRIVATE,
# because only src/log.cpp includes spdlog; no header of ours does.
target_compile_options(${PROJECT_NAME} PRIVATE "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/Zc:__cplusplus>")

# The ARUDE_LOG macros in arude/log.hpp use __VA_OPT__, which MSVC's
# traditional preprocessor does not know: without this flag every use of them
# is a syntax error. PUBLIC because the macros expand in the consumer's code,
# not in ours.
target_compile_options(${PROJECT_NAME} PUBLIC "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/Zc:preprocessor>")

# --coverage is understood by both GCC and Clang and emits gcov-format data.
# PUBLIC so the test executable is instrumented and linked the same way.
#
# -fprofile-update=atomic because the tests run threads through the same
# code: plain counters race, a lost update can leave a line's count
# negative, and gcovr then refuses the whole report.
if(ARUDE_ENABLE_COVERAGE)
  target_compile_options(${PROJECT_NAME} PUBLIC --coverage -fprofile-update=atomic -O0 -g)
  target_link_options(${PROJECT_NAME} PUBLIC --coverage)
endif()

# PUBLIC: arude/exception.hpp is a header, so every consumer needs the library
# too, not just this target.
if(ARUDE_STACKTRACE_LIBRARY)
  target_link_libraries(${PROJECT_NAME} PUBLIC ${ARUDE_STACKTRACE_LIBRARY})
endif()

# FSEvents, which arude::fs::watch is told of changes by on macOS. PRIVATE,
# since no header of ours names it; a static library still passes it on to
# whatever links the library, as a link dependency only.
if(APPLE)
  target_link_libraries(${PROJECT_NAME} PRIVATE "-framework CoreServices")
endif()

# PUBLIC for the same reason: magic_enum is header-only, and a header of ours
# that includes it puts it on every consumer's include path too.
target_link_libraries(${PROJECT_NAME} PUBLIC magic_enum::magic_enum)

# magic_enum would otherwise take any enumeration with operator| and operator&
# found by ADL for a set of flags, and refuse to compile one that names a
# multi-bit value. arude/enum.hpp gives every enum in a consumer a formatter, so
# that would make std::format of a std::chars_format a compile error anywhere
# an arude header is included. libarude's own enumerations do not need
# the detection, and flags stay opt-in per enum, as they were before 0.10.
# PUBLIC because magic_enum requires its options to match in every translation
# unit, the module's included; arude/enum.hpp explains the opt-in.
#
# The range check goes for the same reason. It fails to compile an enumeration
# that names a value just past either end of the reflection range, which
# through that formatter would make std::format of a std::filesystem::perms, or
# of any uint8_t enum naming 0x80, a compile error. Without it such a value
# formats as its integer, as before 0.10.
#
# Compiler-specific reflection is forced, so magic_enum never switches to C++26
# standard reflection on its own. libarude builds as C++23 while a consumer may
# build as C++26, and the two back ends can disagree about an enumeration's
# count, names and range; the same inline entities compiled both ways in one
# program would be an ODR violation no linker reports. Revisit once libarude
# itself targets C++26.
target_compile_definitions(
  ${PROJECT_NAME} PUBLIC MAGIC_ENUM_NO_AUTO_IS_FLAGS MAGIC_ENUM_NO_CHECK_OUT_OF_RANGE
                         MAGIC_ENUM_FORCE_COMPILER_SPECIFIC_REFLECTION
)

# PUBLIC for the same reason again: the headers in arude/exec/ are senders and
# schedulers, which are templates a consumer instantiates. The target also
# carries the threading library the thread pool needs.
target_link_libraries(${PROJECT_NAME} PUBLIC STDEXEC::stdexec)

# PUBLIC for the same reason: the headers in arude/config/ include reflect-cpp's,
# and a section type is reflected in the consumer's own code when it calls
# document::get() or set(). The three document libraries are PRIVATE: only
# src/config includes them, and arude/config/detail/backend.hpp exists to keep
# them out of every header. CMake still links them into a consumer of the
# static library, as link-only dependencies.
#
# The definition goes the same way round as the option: defined only when the
# support was declined, so a consumer who builds against these headers without
# CMake gets the configuration support rather than silently losing it.
if(ARUDE_NO_CONFIG)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_NO_CONFIG)
else()
  target_link_libraries(${PROJECT_NAME} PUBLIC reflectcpp)
  target_link_libraries(${PROJECT_NAME} PRIVATE toml11::toml11 pugixml::pugixml jsoncpp_static)
endif()

# PUBLIC, because libarude puts no interface of its own over utfcpp: code that
# converts text or validates it calls utfcpp directly, whether that code is in
# a header of ours or in a consumer, so a consumer needs its headers on the
# include path. It is header-only, so that costs a consumer an include
# directory and nothing in the link.
#
# Code of ours includes the header that declares what it calls, such as
# utf8/cpp17.h, rather than utf8.h: that only includes the others, and
# misc-include-cleaner rejects it as unused.
target_link_libraries(${PROJECT_NAME} PUBLIC utf8cpp::utf8cpp)

# The Lua half of the scripting base library, compiled in as strings by
# cmake/embed_lua.cmake. Generated at build time, so editing a .lua file
# regenerates it, and into the build tree, so it is never committed.
if(NOT ARUDE_NO_SCRIPT)
  file(GLOB script_lua_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/script/lua/*.lua")
  set(script_lua_names "")
  foreach(script_lua_file IN LISTS script_lua_files)
    get_filename_component(script_lua_name "${script_lua_file}" NAME_WE)
    list(APPEND script_lua_names "${script_lua_name}")
  endforeach()
  list(JOIN script_lua_names "," script_lua_names)
  set(script_embedded_lua "${PROJECT_BINARY_DIR}/generated/script/embedded_lua.cpp")
  add_custom_command(
    OUTPUT "${script_embedded_lua}"
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}/src/script/lua" "-DROOT_DIR=${PROJECT_SOURCE_DIR}"
            "-DNAMES=${script_lua_names}" "-DOUTPUT=${script_embedded_lua}" -P "${PROJECT_SOURCE_DIR}/cmake/embed_lua.cmake"
    DEPENDS ${script_lua_files} "${PROJECT_SOURCE_DIR}/cmake/embed_lua.cmake"
    COMMENT "Embedding the Lua half of the scripting base library"
    VERBATIM)
  target_sources(${PROJECT_NAME} PRIVATE "${script_embedded_lua}")
endif()

# PUBLIC: Lua is compiled into libarude, and arude/script/bind.hpp, the
# binding builders a host instantiates, includes Lua's headers and LuaBridge3.
# Both include directories are SYSTEM, so their warnings stay out of a
# consumer's build. A host that only runs scripts never includes bind.hpp.
#
# The definition goes the same way round as the option, as ARUDE_NO_CONFIG's
# does: defined only when scripting was declined.
if(ARUDE_NO_SCRIPT)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_NO_SCRIPT)
else()
  target_link_libraries(${PROJECT_NAME} PUBLIC ${PROJECT_NAME}_script_luabridge)
endif()

# PRIVATE: SQLiteCpp, and the SQLite it brings, are behind src/sqlite, and no
# header of arude/sqlite/ includes either. CMake still links them into a
# consumer of the static library, as link-only dependencies, so a consumer
# cannot link a second SQLite beside them.
#
# The definition is PUBLIC and goes the same way round as the option: defined
# only when the wrapper was asked for, so arude/arude.hpp includes it only then.
if(ARUDE_ENABLE_SQLITE)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_ENABLE_SQLITE)
  target_link_libraries(${PROJECT_NAME} PRIVATE SQLiteCpp)
endif()

# PUBLIC: the headers in arude/net/ include Asio, and com_io's asynchronous
# operations are templates a consumer instantiates. src/script/debug's
# dap_server.cpp uses it too. The definition goes the way ARUDE_NO_CONFIG's
# does, defined only when the networking was declined, so arude/net.hpp,
# arude/script.hpp and the module leave out what is built on Asio.
if(ARUDE_NO_NET)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_NO_NET)
else()
  target_link_libraries(${PROJECT_NAME} PUBLIC ${PROJECT_NAME}_net_asio)
endif()

# PUBLIC, so the library and its consumers are built with the same exception
# base; see the option above.
if(ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)
endif()

# PUBLIC, so the library and its consumers agree on the signals' default thread
# policy; see the option above.
if(ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
  target_compile_definitions(${PROJECT_NAME} PUBLIC ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
endif()

# PRIVATE, unlike the dependencies above: spdlog is the back end behind
# src/log.cpp, and arude/log.hpp and arude/log_config.hpp are kept free of it on
# purpose. A consumer gets neither its headers nor its compile definitions.
# CMake still links the compiled spdlog into a consumer of the static library,
# as a link-only dependency, so a second spdlog library beside it would clash.
target_link_libraries(${PROJECT_NAME} PRIVATE spdlog::spdlog)

target_include_directories(
  ${PROJECT_NAME} PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
                         $<INSTALL_INTERFACE:include/${PROJECT_NAME}-${PROJECT_VERSION}>
)

# src/ as a second, private include root, for headers the library's own
# sources share and nothing else may see: src/sqlite/detail/impl.hpp holds
# SQLiteCpp's objects, which no installed header may include. Included from
# that root as docs/cpp-conventions.md asks, as "sqlite/detail/impl.hpp".
target_include_directories(${PROJECT_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/src)

# ---- C++20 module ----

# Off by default, and a separate target rather than a file set on the library:
# a target carrying CXX_MODULES needs a scanning generator even from consumers
# that never import it, so switching this on must not be able to happen by
# accident. Header consumers are unaffected either way.
option(ARUDE_BUILD_MODULE "Build the arude C++20 module interface" OFF)

if(ARUDE_BUILD_MODULE)
  # Module dependencies have to be scanned before anything is compiled, which
  # Makefiles cannot do. CMake would fail on its own later with a message that
  # says less about what to do next.
  if(NOT CMAKE_GENERATOR MATCHES "Ninja|Visual Studio")
    message(
      FATAL_ERROR
        "libarude: ARUDE_BUILD_MODULE requires a generator that scans C++ modules. "
        "The '${CMAKE_GENERATOR}' generator cannot; reconfigure with -G Ninja."
    )
  endif()

  # GCC 15.2 emits the data behind a std::source_location::current() default
  # argument as a local label, and it does not survive being emitted again in an
  # importing translation unit: the link fails with "undefined reference to
  # .Lsrc_loc1". arude/exception.hpp takes such a default on every constructor,
  # so nothing here can link under GCC. Reproduced in twelve lines with no arude
  # code involved, so this is the compiler rather than the module layout, and
  # clang 21 links the same code without complaint.
  #
  # Turn ARUDE_ALLOW_GCC_MODULE on to try anyway once GCC has fixed it.
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT ARUDE_ALLOW_GCC_MODULE)
    message(
      FATAL_ERROR
        "libarude: ARUDE_BUILD_MODULE cannot work with GCC ${CMAKE_CXX_COMPILER_VERSION}, which mangles "
        "std::source_location default arguments across a module boundary. Build the module with clang, "
        "or set ARUDE_ALLOW_GCC_MODULE=ON to try regardless."
    )
  endif()

  add_library(${PROJECT_NAME}_module)
  target_sources(${PROJECT_NAME}_module PUBLIC FILE_SET CXX_MODULES FILES src/arude.cppm)
  set_target_properties(${PROJECT_NAME}_module PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                          CXX_STANDARD_REQUIRED ON
                                                          CXX_EXTENSIONS OFF)
  # PUBLIC: importers still need the headers' out-of-line definitions, and the
  # stacktrace runtime that comes with them.
  target_link_libraries(${PROJECT_NAME}_module PUBLIC ${PROJECT_NAME})
endif()

# ---- Tests ----

# Catch2 is a test-only dependency: the library itself must not link it.
include(CTest)

if(BUILD_TESTING)
  CPMAddPackage("gh:catchorg/Catch2@3.16.1")

  # Catch2 asks only for cxx_std_14, so it compiles at a lower standard than the
  # tests that link it. Its StringMaker<std::string_view> is then declared but
  # never defined — the library half never saw std::string_view exist — and a
  # test that compares string_views fails to link. That is what broke the MSVC
  # row; the Linux rows survived it only because their default standard is high
  # enough. Building Catch2 at our standard keeps the two halves in step.
  foreach(catch_target IN ITEMS Catch2 Catch2WithMain)
    if(TARGET ${catch_target})
      set_target_properties(${catch_target} PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                       CXX_STANDARD_REQUIRED ON
                                                       CXX_EXTENSIONS OFF)
    endif()
  endforeach()

  file(GLOB_RECURSE test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test/*.cpp")

  # test/config holds translation units built against a different configuration:
  # another exception base, or no RTTI. They must stay out of the main binary:
  # each changes what a header defines, and two definitions of one entity in a
  # program is an ODR violation.
  list(FILTER test_sources EXCLUDE REGEX "/test/config/")

  # test/exec_final shuts the process-wide execution context down for good,
  # which in the main binary would take it away from every test after it.
  list(FILTER test_sources EXCLUDE REGEX "/test/exec_final/")

  # test/exec_terminate ends the process on purpose, which no test case in a
  # shared binary can do.
  list(FILTER test_sources EXCLUDE REGEX "/test/exec_terminate/")

  # test/module imports rather than includes, so it needs the module target and
  # is only built when that exists.
  list(FILTER test_sources EXCLUDE REGEX "/test/module/")

  # test/configuration covers arude/config/, which is not built at all when the
  # configuration support is declined. Named apart from test/config above,
  # which is about build configuration rather than about this feature.
  if(ARUDE_NO_CONFIG)
    list(FILTER test_sources EXCLUDE REGEX "/test/configuration/")
  endif()

  # test/net covers the networking, whose Asio is not fetched at all when it
  # was declined; the debug server's test needs Asio as well.
  if(ARUDE_NO_NET)
    list(FILTER test_sources EXCLUDE REGEX "/test/net/")
    list(FILTER test_sources EXCLUDE REGEX "/test/script/test_dap_server\\.cpp$")
  endif()

  # test/sqlite covers the SQLite wrapper, which is only built on request.
  if(NOT ARUDE_ENABLE_SQLITE)
    list(FILTER test_sources EXCLUDE REGEX "/test/sqlite/")
  endif()

  # test/script covers the scripting, whose Lua and LuaBridge3 are not fetched
  # at all when it was declined.
  if(ARUDE_NO_SCRIPT)
    list(FILTER test_sources EXCLUDE REGEX "/test/script/")
  endif()

  add_executable(${PROJECT_NAME}_test ${test_sources})
  set_target_properties(${PROJECT_NAME}_test PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                        CXX_STANDARD_REQUIRED ON
                                                        CXX_EXTENSIONS OFF)
  # The project root, so a test includes test/helpers/ from the root the way
  # docs/cpp-conventions.md asks rather than by relative path — and so
  # test/pimpl, whose owners' implementation must not be visible to the test
  # itself, can include its header the same way. The helpers are picked up by
  # the glob above and need no listing.
  target_include_directories(${PROJECT_NAME}_test PRIVATE ${PROJECT_SOURCE_DIR})
  target_link_libraries(${PROJECT_NAME}_test PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain)
  # The debugger's tests read and write the protocol's JSON, with the jsoncpp
  # the library itself uses.
  if(NOT ARUDE_NO_SCRIPT)
    target_link_libraries(${PROJECT_NAME}_test PRIVATE jsoncpp_static)
  endif()

  # catch_discover_tests registers each test case with CTest individually.
  list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
  include(Catch)
  catch_discover_tests(${PROJECT_NAME}_test)

  # ARUDE_EXCEPTION_RUNTIME_ERROR_BASE is set here rather than in the source, so
  # the file cannot be built against the wrong configuration by accident.
  add_executable(${PROJECT_NAME}_test_runtime_error_base test/config/test_runtime_error_base.cpp)
  set_target_properties(${PROJECT_NAME}_test_runtime_error_base
                        PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                   CXX_STANDARD_REQUIRED ON
                                   CXX_EXTENSIONS OFF)
  target_compile_definitions(
    ${PROJECT_NAME}_test_runtime_error_base PRIVATE ARUDE_EXCEPTION_RUNTIME_ERROR_BASE
  )
  target_link_libraries(
    ${PROJECT_NAME}_test_runtime_error_base PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain
  )
  catch_discover_tests(${PROJECT_NAME}_test_runtime_error_base)

  # A final shutdown of the process-wide execution context; see the filter
  # above for why it is a binary of its own.
  add_executable(${PROJECT_NAME}_test_exec_final test/exec_final/test_exec_final.cpp)
  set_target_properties(${PROJECT_NAME}_test_exec_final PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                                   CXX_STANDARD_REQUIRED ON
                                                                   CXX_EXTENSIONS OFF)
  target_link_libraries(${PROJECT_NAME}_test_exec_final PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain)
  catch_discover_tests(${PROJECT_NAME}_test_exec_final)

  # A scope_owner whose deriving class forgets the join must end the process.
  # The program's terminate handler exits cleanly, so no platform reports a
  # crash, and the test passes on the report naming the class: the message is
  # the proof the check fired, where an exit code alone could have come from
  # anywhere.
  add_executable(${PROJECT_NAME}_test_exec_terminate test/exec_terminate/test_unjoined_scope_owner.cpp)
  set_target_properties(${PROJECT_NAME}_test_exec_terminate PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                                       CXX_STANDARD_REQUIRED ON
                                                                       CXX_EXTENSIONS OFF)
  target_link_libraries(${PROJECT_NAME}_test_exec_terminate PRIVATE ${PROJECT_NAME})
  add_test(NAME exec_unjoined_scope_owner_terminates COMMAND ${PROJECT_NAME}_test_exec_terminate)
  set_tests_properties(
    exec_unjoined_scope_owner_terminates
    PROPERTIES PASS_REGULAR_EXPRESSION "forgetful was destroyed without calling join_queued_work\\(\\)")

  # A strand destroyed where it cannot wait for its work must end the process
  # in the same way: with work still queued, or from work running on it. One
  # program, told which case to run.
  add_executable(${PROJECT_NAME}_test_exec_abandoned_strand test/exec_terminate/test_abandoned_strand.cpp)
  set_target_properties(${PROJECT_NAME}_test_exec_abandoned_strand PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                                              CXX_STANDARD_REQUIRED ON
                                                                              CXX_EXTENSIONS OFF)
  target_link_libraries(${PROJECT_NAME}_test_exec_abandoned_strand PRIVATE ${PROJECT_NAME})
  add_test(NAME exec_strand_with_queued_work_terminates COMMAND ${PROJECT_NAME}_test_exec_abandoned_strand queued)
  set_tests_properties(exec_strand_with_queued_work_terminates
                       PROPERTIES PASS_REGULAR_EXPRESSION "destroyed with work still waiting in its queue")
  add_test(NAME exec_strand_from_own_work_terminates COMMAND ${PROJECT_NAME}_test_exec_abandoned_strand own_work)
  set_tests_properties(exec_strand_from_own_work_terminates
                       PROPERTIES PASS_REGULAR_EXPRESSION "destroyed from work running on it")

  # The signals' default thread policy, built the other way round from the
  # library. The mismatch check in arude/sigslot/thread_policy.hpp means this
  # cannot link the library, so it takes the headers alone; sigslot needs
  # nothing compiled, and the file defines the check's symbol itself.
  add_executable(${PROJECT_NAME}_test_sigslot_other_default test/config/test_sigslot_other_default.cpp)
  set_target_properties(${PROJECT_NAME}_test_sigslot_other_default
                        PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                   CXX_STANDARD_REQUIRED ON
                                   CXX_EXTENSIONS OFF)
  target_include_directories(${PROJECT_NAME}_test_sigslot_other_default PRIVATE ${PROJECT_SOURCE_DIR}/include)
  if(NOT ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
    target_compile_definitions(
      ${PROJECT_NAME}_test_sigslot_other_default PRIVATE ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT
    )
  endif()
  target_link_libraries(${PROJECT_NAME}_test_sigslot_other_default PRIVATE Catch2::Catch2WithMain)
  catch_discover_tests(${PROJECT_NAME}_test_sigslot_other_default)

  # Without RTTI, so arude/type_key.hpp compiles the branch the main binary
  # never does. The option is set here for the reason given above, and the file
  # refuses to compile if it is missing. Keyed on the front end rather than the
  # compiler, so clang-cl gets /GR- too. MSVC warns D9025 that /GR- overrides
  # the /GR CMake puts in CMAKE_CXX_FLAGS; the later option wins, as intended.
  add_executable(${PROJECT_NAME}_test_type_key_no_rtti test/config/test_type_key_no_rtti.cpp)

  # The configuration support's headers also compile without RTTI, so a
  # document reads, upgrades and writes a section in that build too. The
  # section types are reflected in this translation unit, which is where the
  # RTTI-free branch of reflect-cpp is instantiated.
  if(NOT ARUDE_NO_CONFIG)
    target_sources(${PROJECT_NAME}_test_type_key_no_rtti PRIVATE test/config/test_config_no_rtti.cpp)
  endif()
  set_target_properties(${PROJECT_NAME}_test_type_key_no_rtti
                        PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                   CXX_STANDARD_REQUIRED ON
                                   CXX_EXTENSIONS OFF)
  target_compile_options(
    ${PROJECT_NAME}_test_type_key_no_rtti
    PRIVATE $<IF:$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>,/GR-,-fno-rtti>
  )
  # The project root, so the file includes the scenarios it shares with the main
  # binary from test/helpers/ the way docs/cpp-conventions.md asks.
  target_include_directories(${PROJECT_NAME}_test_type_key_no_rtti PRIVATE ${PROJECT_SOURCE_DIR})
  target_link_libraries(
    ${PROJECT_NAME}_test_type_key_no_rtti PRIVATE ${PROJECT_NAME} Catch2::Catch2WithMain
  )
  catch_discover_tests(${PROJECT_NAME}_test_type_key_no_rtti)

  # Guards the re-export list in src/arude.cppm. A public name added to a header
  # and not listed there is invisible to module consumers and to nobody else, so
  # nothing but this test would notice.
  if(ARUDE_BUILD_MODULE)
    # header_consumer.cpp includes the header while test_module.cpp imports the
    # module, so the pair also covers the two consumption styles meeting in one
    # program.
    add_executable(
      ${PROJECT_NAME}_test_module test/module/test_module.cpp test/module/header_consumer.cpp
    )
    set_target_properties(${PROJECT_NAME}_test_module PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                                 CXX_STANDARD_REQUIRED ON
                                                                 CXX_EXTENSIONS OFF)
    # The project root, so the pair can include each other's declaration from
    # the root the way docs/cpp-conventions.md asks rather than by relative path.
    target_include_directories(${PROJECT_NAME}_test_module PRIVATE ${PROJECT_SOURCE_DIR})
    target_link_libraries(
      ${PROJECT_NAME}_test_module PRIVATE ${PROJECT_NAME}_module Catch2::Catch2WithMain
    )
    catch_discover_tests(${PROJECT_NAME}_test_module)
  endif()
endif()

# ---- Configuration examples ----

# Reading and writing configurations: a TOML file, XML in memory, and a section
# from an https:// address; see examples/config/README.md. After the tests,
# because each example also runs as one. Off by default: the HTTPS example
# fetches Asio and needs OpenSSL, which the library itself does not use.
option(ARUDE_BUILD_CONFIG_EXAMPLES "Build the configuration examples (HTTPS fetches Asio, needs OpenSSL)" OFF)

if(ARUDE_BUILD_CONFIG_EXAMPLES AND ARUDE_NO_CONFIG)
  message(FATAL_ERROR "libarude: ARUDE_BUILD_CONFIG_EXAMPLES needs the configuration support, "
                      "which ARUDE_NO_CONFIG has switched off.")
endif()

if(ARUDE_BUILD_CONFIG_EXAMPLES)
  add_subdirectory(examples/config)
endif()

# ---- Scripting example ----

# A host loading two addons, reloading one, and checking that nothing it
# registered survives; see examples/script/README.md. It needs nothing but the
# library and runs as a test, so it is on wherever libarude is the top-level
# project and scripting is built.
option(ARUDE_BUILD_SCRIPT_EXAMPLES "Build the scripting example" ${PROJECT_IS_TOP_LEVEL})

if(ARUDE_BUILD_SCRIPT_EXAMPLES AND NOT ARUDE_NO_SCRIPT)
  add_subdirectory(examples/script)
endif()

# ---- Benchmarks ----

option(ARUDE_BUILD_BENCHMARKS "Build the benchmarks" ON)

if(ARUDE_BUILD_BENCHMARKS)
  # Without these, google/benchmark builds its own test suite and pulls in
  # GoogleTest to do it.
  set(BENCHMARK_ENABLE_TESTING OFF)
  set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
  set(BENCHMARK_ENABLE_INSTALL OFF)
  CPMAddPackage("gh:google/benchmark@1.10.0")

  file(GLOB_RECURSE benchmark_sources CONFIGURE_DEPENDS
       "${CMAKE_CURRENT_SOURCE_DIR}/benchmark/*.cpp")

  add_executable(${PROJECT_NAME}_benchmark ${benchmark_sources})
  set_target_properties(${PROJECT_NAME}_benchmark PROPERTIES CXX_STANDARD ${ARUDE_CXX_STANDARD}
                                                             CXX_STANDARD_REQUIRED ON
                                                             CXX_EXTENSIONS OFF)
  # benchmark_main supplies main(); benchmark alone does not.
  target_link_libraries(
    ${PROJECT_NAME}_benchmark PRIVATE ${PROJECT_NAME} benchmark::benchmark_main
  )
endif()
