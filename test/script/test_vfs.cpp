///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::vfs, arude::script::folder_backend, require(), which loads
/// modules from a context's addon: mount, and arude.vfs.
///

#include "arude/script/context.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/script/vfs_backend.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// Writes a file, making the folders it needs.
/// \param path The file.
/// \param text What it holds.
///
auto put(const std::filesystem::path& path, const std::string_view text) -> void
{
  std::filesystem::create_directories(path.parent_path());
  test_helpers::write_text(path, text);
}

///
/// \param files A file system.
/// \param path A virtual path.
/// \return The error reading it throws.
///
auto read_error(const arude::script::vfs& files, const std::string_view path) -> arude::script::script_error
{
  try
  {
    std::ignore = files.read(path);
  }
  catch(const arude::script::exception_t& ex)
  {
    return ex.data();
  }
  FAIL("reading did not throw");
  return arude::script::script_error::runtime;
}

///
/// A backend that only reads, leaving writing to vfs_backend's defaults.
///
class reading_backend final : public arude::script::vfs_backend
{
private:
  ///
  /// \copydoc arude::script::vfs_backend::do_read
  ///
  [[nodiscard]] auto do_read(std::string_view relative) const
    -> std::expected<std::string, arude::script::script_error> override;

  ///
  /// \copydoc arude::script::vfs_backend::do_list
  ///
  [[nodiscard]] auto do_list([[maybe_unused]] std::string_view relative) const
    -> std::expected<std::vector<arude::script::vfs_entry>, arude::script::script_error> override
  {
    return {};
  }

  ///
  /// \copydoc arude::script::vfs_backend::do_info
  ///
  [[nodiscard]] auto do_info([[maybe_unused]] std::string_view relative) const
    -> std::expected<arude::script::vfs_info, arude::script::script_error> override
  {
    return {};
  }
};

///
///
auto reading_backend::do_read([[maybe_unused]] const std::string_view relative) const
  -> std::expected<std::string, arude::script::script_error>
{
  return "read";
}

} // namespace

SCENARIO("A backend that does not say it can be written is read-only", "[script][vfs]")
{
  GIVEN("a backend implementing only reading")
  {
    const auto backend = reading_backend{};

    THEN("it is not writable, refuses writes and removals, and has no files on disk")
    {
      REQUIRE(backend.read("x").value() == "read");
      REQUIRE_FALSE(backend.native_path("x").has_value());
      REQUIRE_FALSE(backend.is_writable());
      REQUIRE(
        backend.write("x", "y", arude::script::write_mode::append).error() == arude::script::script_error::read_only);
      REQUIRE(backend.remove("x").error() == arude::script::script_error::read_only);
    }
  }
}

SCENARIO("Virtual paths keep rules that make them valid on every platform", "[script][vfs]")
{
  THEN("a mount, ':/' and plain parts make a valid path")
  {
    REQUIRE(arude::script::vfs::is_valid_path("addon:/main.lua"));
    REQUIRE(arude::script::vfs::is_valid_path("data:/saves/slot_1.toml"));
    REQUIRE(arude::script::vfs::is_valid_path("music2:/a b/c.d.e"));
    REQUIRE(arude::script::vfs::is_valid_path("addon:/conway.lua"));
  }

  THEN("anything else is refused")
  {
    for(const auto* const path :
        {"",
         "main.lua",
         "addon:",
         "addon:/",
         "addon:main.lua",
         "Addon:/x",
         "2addon:/x",
         "add-on:/x",
         "addon://x",
         "addon:/a//b",
         "addon:/a/",
         "addon:/./x",
         "addon:/../x",
         "addon:/a/../x",
         "addon:/a\\b",
         "addon:/a:b",
         "addon:/what?",
         "addon:/star*",
         "addon:/pipe|",
         "addon:/quote\"",
         "addon:/less<",
         "addon:/trailing.",
         "addon:/trailing ",
         "addon:/tab\tin",
         "addon:/con",
         "addon:/CON.txt",
         "addon:/sub/nul.lua",
         "addon:/Lpt9",
         "addon:/com1.x.y"})
    {
      INFO(path);
      REQUIRE_FALSE(arude::script::vfs::is_valid_path(path));
    }
  }

  THEN("mount names are lower case letters, digits and _, starting with a letter")
  {
    REQUIRE(arude::script::vfs::is_valid_mount_name("addon"));
    REQUIRE(arude::script::vfs::is_valid_mount_name("my_mount2"));
    REQUIRE_FALSE(arude::script::vfs::is_valid_mount_name(""));
    REQUIRE_FALSE(arude::script::vfs::is_valid_mount_name("_hidden"));
    REQUIRE_FALSE(arude::script::vfs::is_valid_mount_name("Upper"));
  }
}

SCENARIO("A vfs reads files through the backends mounted on it", "[script][vfs]")
{
  GIVEN("a folder mounted as addon")
  {
    const auto folder = test_helpers::temp_directory{"vfs_read"};
    put(folder.path() / "defaults.toml", "volume = 3\n");
    put(folder.path() / "sub" / "deep.txt", "deep");
    std::filesystem::create_directories(folder.path() / "empty_dir");
    auto files = arude::script::vfs{};
    files.mount("addon", std::make_unique<arude::script::folder_backend>(folder.path()));

    THEN("files are read by their virtual path")
    {
      REQUIRE(files.is_mounted("addon"));
      REQUIRE(files.read("addon:/defaults.toml").value() == "volume = 3\n");
      REQUIRE(files.read("addon:/sub/deep.txt").value() == "deep");
    }

    THEN("a missing file, or a folder, is not found")
    {
      REQUIRE(files.read("addon:/missing.txt").error() == arude::script::script_error::not_found);
      REQUIRE(files.read("addon:/sub/missing/x.txt").error() == arude::script::script_error::not_found);
      REQUIRE(files.read("addon:/empty_dir").error() == arude::script::script_error::not_found);
    }

    THEN("a folder backend is read-only, so its paths may be read and not written")
    {
      REQUIRE_FALSE(arude::script::folder_backend{folder.path()}.is_writable());
      REQUIRE(files.allows("addon:/defaults.toml", arude::script::access::read));
      REQUIRE(files.allows("addon:/not/there.txt", arude::script::access::read));
      REQUIRE_FALSE(files.allows("addon:/defaults.toml", arude::script::access::write));
      REQUIRE_FALSE(files.allows("data:/x.txt", arude::script::access::read));
      REQUIRE_FALSE(files.allows("addon:/../escape", arude::script::access::read));
    }

    THEN("the host can find the file on disk behind a virtual path, but not behind a missing or invalid one")
    {
      REQUIRE(files.native_path("addon:/sub/deep.txt") == folder.path() / "sub" / "deep.txt");
      REQUIRE_FALSE(files.native_path("addon:/missing.txt").has_value());
      REQUIRE_FALSE(files.native_path("data:/x.txt").has_value());
      REQUIRE_FALSE(files.native_path("addon:/../escape").has_value());
    }

    THEN("an invalid path, or one naming no mount, is the caller's mistake")
    {
      REQUIRE(read_error(files, "addon:/../escape") == arude::script::script_error::invalid_path);
      REQUIRE(read_error(files, "data:/x") == arude::script::script_error::invalid_path);
    }

    THEN("a mount name that is invalid or taken, or a missing backend, is refused")
    {
      REQUIRE_THROWS_AS(
        files.mount("Addon", std::make_unique<arude::script::folder_backend>(folder.path())),
        arude::script::exception_t);
      REQUIRE_THROWS_AS(
        files.mount("addon", std::make_unique<arude::script::folder_backend>(folder.path())),
        arude::script::exception_t);
      REQUIRE_THROWS_AS(files.mount("other", nullptr), arude::script::exception_t);
    }

    WHEN("the mount is removed")
    {
      const auto removed = files.unmount("addon");

      THEN("it is gone, and removing it again finds nothing")
      {
        REQUIRE(removed);
        REQUIRE_FALSE(files.is_mounted("addon"));
        REQUIRE_FALSE(files.unmount("addon"));
      }
    }
  }

  GIVEN("a folder backend whose folder does not exist")
  {
    const auto backend = arude::script::folder_backend{"/does/not/exist/anywhere"};

    THEN("it finds no file, and remembers its root")
    {
      REQUIRE(backend.read("x.lua").error() == arude::script::script_error::not_found);
      REQUIRE(backend.root() == std::filesystem::path{"/does/not/exist/anywhere"});
    }
  }
}

SCENARIO("A folder backend lists folders", "[script][vfs]")
{
  GIVEN("a folder with files and folders")
  {
    const auto folder = test_helpers::temp_directory{"vfs_list"};
    put(folder.path() / "b.txt", "b");
    put(folder.path() / "a" / "inner.txt", "inner");
    const auto backend = arude::script::folder_backend{folder.path()};
    using arude::script::vfs_entry;

    THEN("its top and its folders list by name")
    {
      REQUIRE(
        backend.list("").value() == std::vector<vfs_entry>{
                                      vfs_entry{    .name = "a",  .directory = true},
                                      vfs_entry{.name = "b.txt", .directory = false},
      });
      REQUIRE(
        backend.list("a").value() == std::vector<vfs_entry>{
                                       vfs_entry{.name = "inner.txt", .directory = false}
      });
    }

    THEN("a file, or what is not there, is no folder to list")
    {
      REQUIRE(backend.list("b.txt").error() == arude::script::script_error::not_found);
      REQUIRE(backend.list("missing").error() == arude::script::script_error::not_found);
      REQUIRE(
        arude::script::folder_backend{folder.path() / "missing"}.list("").error() ==
        arude::script::script_error::not_found);
    }
  }
}

SCENARIO("A writable folder backend writes, adds to and removes files", "[script][vfs]")
{
  GIVEN("a vfs with a writable folder that does not exist yet, and a read-only one")
  {
    const auto folder = test_helpers::temp_directory{"vfs_writes"};
    auto files = arude::script::vfs{};
    files.mount(
      "data",
      std::make_shared<arude::script::folder_backend>(
        folder.path() / "data", arude::script::folder_access::read_write));
    files.mount("addon", std::make_shared<arude::script::folder_backend>(folder.path()));

    THEN("a file written is made with its folders, replaced whole, and added to")
    {
      REQUIRE(files.write("data:/notes/today.txt", "first").has_value());
      REQUIRE(files.read("data:/notes/today.txt").value() == "first");
      REQUIRE(files.write("data:/notes/today.txt", "second").has_value());
      REQUIRE(files.write("data:/notes/today.txt", " and third", arude::script::write_mode::append).has_value());
      REQUIRE(files.read("data:/notes/today.txt").value() == "second and third");
      REQUIRE(files.write("data:/log.txt", "a", arude::script::write_mode::append).has_value());
      REQUIRE(
        files.list("data:/").value() == std::vector<arude::script::vfs_entry>{
                                          {.name = "log.txt", .directory = false},
                                          {  .name = "notes",  .directory = true},
      });
    }

    THEN("info says what is there")
    {
      REQUIRE(files.write("data:/notes/today.txt", "12345").has_value());
      const auto file = files.info("data:/notes/today.txt").value();
      REQUIRE(file.size == 5);
      REQUIRE_FALSE(file.directory);
      REQUIRE(file.modified > std::chrono::system_clock::now() - std::chrono::hours{1});
      REQUIRE(files.info("data:/notes").value().directory);
      REQUIRE(files.info("data:/").value().directory);
      REQUIRE(files.info("data:/missing").error() == arude::script::script_error::not_found);
    }

    THEN("a name differing only in case, or a folder or file in the way, is refused")
    {
      REQUIRE(files.write("data:/notes/today.txt", "x").has_value());
      REQUIRE(files.write("data:/Notes/other.txt", "x").error() == arude::script::script_error::invalid_path);
      REQUIRE(files.write("data:/notes/TODAY.txt", "x").error() == arude::script::script_error::invalid_path);
      REQUIRE(files.write("data:/notes", "x").error() == arude::script::script_error::invalid_path);
      REQUIRE(files.write("data:/notes/today.txt/inner", "x").error() == arude::script::script_error::invalid_path);
    }

    THEN("files and empty folders are removed, and a folder with files in it is not")
    {
      REQUIRE(files.write("data:/notes/today.txt", "x").has_value());
      REQUIRE(files.remove("data:/notes").error() == arude::script::script_error::invalid_path);
      REQUIRE(files.remove("data:/notes/today.txt").has_value());
      REQUIRE(files.remove("data:/notes").has_value());
      REQUIRE(files.remove("data:/notes").error() == arude::script::script_error::not_found);
      REQUIRE(files.list("data:/").value().empty());
    }

    THEN("a read-only mount refuses writes, and a path breaking the rules throws")
    {
      REQUIRE(files.write("addon:/x.txt", "x").error() == arude::script::script_error::read_only);
      REQUIRE(files.remove("addon:/x.txt").error() == arude::script::script_error::read_only);
      REQUIRE_THROWS_AS(std::ignore = files.write("data:/", "x"), arude::script::exception_t);
      REQUIRE_THROWS_AS(std::ignore = files.list("nowhere:/"), arude::script::exception_t);
      REQUIRE(files.backend("data") != nullptr);
      REQUIRE(files.backend("nowhere") == nullptr);
      REQUIRE(files.mount_names() == std::vector<std::string>{"addon", "data"});
    }
  }

  GIVEN("a read-only folder backend used directly")
  {
    const auto folder = test_helpers::temp_directory{"vfs_read_only"};
    const auto backend = arude::script::folder_backend{folder.path()};

    THEN("it refuses to write or remove")
    {
      REQUIRE(
        backend.write("x.txt", "x", arude::script::write_mode::replace).error() ==
        arude::script::script_error::read_only);
      REQUIRE(backend.remove("x.txt").error() == arude::script::script_error::read_only);
    }
  }
}

#if !(defined _WIN32)

SCENARIO("A folder backend will not follow symbolic links or read what it may not", "[script][vfs]")
{
  GIVEN("a folder holding links and an unreadable file")
  {
    const auto folder = test_helpers::temp_directory{"vfs_links"};
    const auto outside = test_helpers::temp_directory{"vfs_outside"};
    put(outside.path() / "secret.txt", "secret");
    put(folder.path() / "locked.txt", "locked");
    std::filesystem::create_symlink(outside.path() / "secret.txt", folder.path() / "link.txt");
    std::filesystem::create_directory_symlink(outside.path(), folder.path() / "linked_dir");
    put(folder.path() / "bad:name.txt", "a name no virtual path can spell");
    std::filesystem::permissions(folder.path() / "locked.txt", std::filesystem::perms::none);
    const auto backend = arude::script::folder_backend{folder.path()};

    THEN("a link, to a file or through a folder, finds no file")
    {
      REQUIRE(backend.read("link.txt").error() == arude::script::script_error::not_found);
      REQUIRE(backend.read("linked_dir/secret.txt").error() == arude::script::script_error::not_found);
    }

    THEN("links, and names no path can spell, are left out of a listing; a linked folder cannot be listed")
    {
      REQUIRE(
        backend.list("").value() == std::vector<arude::script::vfs_entry>{
                                      {.name = "locked.txt", .directory = false}
      });
      REQUIRE(backend.list("linked_dir").error() == arude::script::script_error::not_found);
    }

    THEN("a writable backend will not write or remove through a link")
    {
      const auto writable = arude::script::folder_backend{folder.path(), arude::script::folder_access::read_write};
      REQUIRE(
        writable.write("link.txt", "x", arude::script::write_mode::replace).error() ==
        arude::script::script_error::invalid_path);
      REQUIRE(
        writable.write("linked_dir/new.txt", "x", arude::script::write_mode::replace).error() ==
        arude::script::script_error::invalid_path);
      REQUIRE(writable.remove("link.txt").error() == arude::script::script_error::not_found);
      REQUIRE(writable.info("link.txt").error() == arude::script::script_error::not_found);
      REQUIRE(std::filesystem::exists(outside.path() / "secret.txt"));
    }

    THEN("a file that cannot be opened is an I/O error")
    {
      // Root reads every file whatever its permissions, so this only means
      // something for an ordinary user.
      if(const auto probe = std::ifstream{folder.path() / "locked.txt"}; !probe)
      {
        REQUIRE(backend.read("locked.txt").error() == arude::script::script_error::io_error);
      }
    }

    std::filesystem::permissions(folder.path() / "locked.txt", std::filesystem::perms::owner_all);
  }

  GIVEN("a module that cannot be read")
  {
    const auto folder = test_helpers::temp_directory{"require_locked"};
    put(folder.path() / "locked.lua", "return 1");
    std::filesystem::permissions(folder.path() / "locked.lua", std::filesystem::perms::none);
    auto lua = arude::script::context::create();
    lua.file_system().mount("addon", std::make_unique<arude::script::folder_backend>(folder.path()));

    THEN("require says it could not be read, rather than that it is missing")
    {
      // As above, root could read it anyway.
      if(const auto probe = std::ifstream{folder.path() / "locked.lua"}; !probe)
      {
        REQUIRE_NOTHROW(lua.run(
          "local ok, err = pcall(require, 'locked') assert(not ok and err:find('could not be read'))", "locked"));
      }
    }

    std::filesystem::permissions(folder.path() / "locked.lua", std::filesystem::perms::owner_all);
  }
}

#endif // #if !(defined _WIN32)

SCENARIO("require() loads modules from the addon: mount", "[script][vfs][require]")
{
  GIVEN("a context with modules in a folder mounted as addon")
  {
    const auto folder = test_helpers::temp_directory{"require"};
    put(folder.path() / "counter.lua", "loads = (loads or 0) + 1 return {name = ..., value = 42}");
    put(folder.path() / "util" / "text.lua", "return {shout = function(s) return s:upper() end}");
    put(folder.path() / "pkg" / "init.lua", "return 'package'");
    put(folder.path() / "empty.lua", "local x = 1");
    put(folder.path() / "broken.lua", "this is not lua");
    put(folder.path() / "fails.lua", "error('module failed')");
    put(folder.path() / "loop_a.lua", "return require('loop_b')");
    put(folder.path() / "loop_b.lua", "return require('loop_a')");
    auto lua = arude::script::context::create();
    lua.file_system().mount("addon", std::make_unique<arude::script::folder_backend>(folder.path()));

    THEN("a module runs once, gets its name, and what it returns is kept")
    {
      REQUIRE_NOTHROW(lua.run(
        "local a = require('counter') local b = require('counter');"
        "assert(a == b and a.value == 42 and a.name == 'counter' and loads == 1)",
        "once"));
    }

    THEN("dots are folders, a folder's init.lua is its module, and nothing returned is true")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(require('util.text').shout('hi') == 'HI'); assert(require('pkg') == 'package');"
        "assert(require('empty') == true)",
        "paths"));
    }

    THEN("a missing module names the paths searched")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(require, 'nowhere');"
        "assert(not ok and err:find('addon:/nowhere.lua', 1, true) and err:find('addon:/nowhere/init.lua', 1, true))",
        "missing"));
    }

    THEN("a module that does not parse or fails is an error, and is not kept")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(require, 'broken') assert(not ok and err:find('addon:/broken.lua', 1, true));"
        "ok, err = pcall(require, 'fails') assert(not ok and err:find('module failed'));"
        "ok, err = pcall(require, 'fails') assert(not ok and err:find('module failed'))",
        "failures"));
    }

    THEN("a module requiring itself through another is an error, not a stack overflow")
    {
      REQUIRE_NOTHROW(
        lua.run("local ok, err = pcall(require, 'loop_a') assert(not ok and err:find('still being loaded'))", "cycle"));
    }

    THEN("names that are not module names are refused")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(not pcall(require, '')); assert(not pcall(require, '.x')); assert(not pcall(require, 'x.'));"
        "assert(not pcall(require, 'a..b')); assert(not pcall(require, '../escape'));"
        "assert(not pcall(require, 'con')); assert(not pcall(require))",
        "names"));
    }
  }

  GIVEN("a context with nothing mounted as addon")
  {
    auto lua = arude::script::context::create();

    THEN("require says it has nowhere to load from")
    {
      REQUIRE_NOTHROW(
        lua.run("local ok, err = pcall(require, 'x') assert(not ok and err:find('addon: mount'))", "unmounted"));
      REQUIRE(std::as_const(lua).file_system().is_mounted("addon") == false);
    }
  }
}

SCENARIO("arude.vfs reads, writes and lists files from scripts", "[script][vfs]")
{
  GIVEN("a context with a read-only addon: mount and a writable data: mount")
  {
    const auto folder = test_helpers::temp_directory{"arude_vfs"};
    put(folder.path() / "addon" / "readme.txt", "hello");
    auto lua = arude::script::context::create();
    lua.file_system().mount("addon", std::make_unique<arude::script::folder_backend>(folder.path() / "addon"));
    lua.file_system().mount(
      "data",
      std::make_unique<arude::script::folder_backend>(
        folder.path() / "data", arude::script::folder_access::read_write));

    THEN("files are read, written, added to, described, listed and removed")
    {
      REQUIRE_NOTHROW(lua.run(
        R"(
        local vfs = arude.vfs
        assert(vfs.read("addon:/readme.txt") == "hello")
        assert(vfs.write("data:/notes/today.txt", "first") == true)
        assert(vfs.append("data:/notes/today.txt", ", second") == true)
        assert(vfs.read("data:/notes/today.txt") == "first, second")
        local info = vfs.info("data:/notes/today.txt")
        assert(info.size == 13 and info.directory == false)
        assert(math.abs(info.modified - arude.time.wall()) < 3600)
        assert(vfs.info("data:/notes").directory and vfs.info("data:/").directory)
        assert(vfs.exists("data:/notes/today.txt") and not vfs.exists("data:/missing"))
        local entries = vfs.list("data:/")
        assert(#entries == 1 and entries[1].name == "notes" and entries[1].directory)
        assert(vfs.list("data:/notes")[1].name == "today.txt")
        assert(vfs.remove("data:/notes/today.txt") == true)
        assert(vfs.remove("data:/notes") == true)
        assert(#vfs.list("data:/") == 0)
        )",
        "files"));
    }

    THEN("a failure returns nil and an error saying what went wrong")
    {
      REQUIRE_NOTHROW(lua.run(
        R"(
        local vfs = arude.vfs
        local function expect(code, result, problem)
          assert(result == nil, "a result where " .. code .. " was expected")
          assert(problem.code == code, problem.code .. " where " .. code .. " was expected")
          assert(tostring(problem):find(code:gsub("_", " "), 1, true), tostring(problem))
        end
        expect("not_found", vfs.read("addon:/missing.txt"))
        expect("not_found", vfs.list("data:/nowhere"))
        expect("not_found", vfs.info("addon:/missing.txt"))
        expect("not_found", vfs.remove("data:/missing.txt"))
        expect("read_only", vfs.write("addon:/x.txt", "x"))
        expect("read_only", vfs.append("addon:/x.txt", "x"))
        expect("read_only", vfs.remove("addon:/readme.txt"))
        assert(vfs.write("data:/Name.txt", "x"))
        expect("invalid_path", vfs.write("data:/name.txt", "x"))
        expect("too_large", vfs.write("data:/big.txt", string.rep("x", 1024 * 1024 + 1)))
        assert(vfs.write("data:/limit.txt", string.rep("x", 1024 * 1024)))
        assert(#vfs.read("data:/limit.txt") == 1024 * 1024)
        )",
        "failures"));
    }

    THEN("a file larger than one call may move is refused")
    {
      put(folder.path() / "addon" / "big.txt", std::string(std::size_t{(1024 * 1024) + 1}, 'x'));
      REQUIRE_NOTHROW(
        lua.run("local _, problem = arude.vfs.read('addon:/big.txt') assert(problem.code == 'too_large')", "big"));
    }

    THEN("a path that breaks the rules, names no mount, or is not a string raises an error in the caller")
    {
      REQUIRE_NOTHROW(lua.run(
        R"(
        local vfs = arude.vfs
        local function refused(pattern, fn, ...)
          local ok, err = pcall(fn, ...)
          assert(not ok, "no error")
          assert(err:find(pattern, 1, true), err)
        end
        refused("is not a path on a mount", vfs.read, "nowhere:/x.txt")
        refused("is not a path on a mount", vfs.write, "data:/../x.txt", "x")
        refused("is not a path on a mount", vfs.list, "data:/a//b")
        refused("is not a path on a mount", vfs.info, "relative.txt")
        refused("is not a path on a mount", vfs.remove, "data:/")
        refused("is not a path on a mount", vfs.append, "data:/con", "x")
        refused("is not a path on a mount", vfs.exists, "nowhere:/")
        refused("takes a path as a string, not number", vfs.read, 42)
        refused("writes a string, not nil", vfs.write, "data:/x.txt")
        for _, call in ipairs({
          function() vfs.read("nowhere:/x") end,
          function() vfs.exists("nowhere:/x") end,
          function() vfs.write("data:/x", 42) end,
          function() vfs.list(false) end,
        }) do
          local _, err = pcall(call)
          assert(err:find("^position:%d+:"), err)
        end
        )",
        "position"));
    }

    THEN("arude.vfs cannot be changed")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(not pcall(function() arude.vfs.read = nil end)); assert(not pcall(function() arude.vfs = {} end))",
        "frozen"));
    }
  }
}
