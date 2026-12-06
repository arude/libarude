///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::watch: the first scan, the changes later scans find, partial
/// rescans, notifications, the schedulers it runs on, and what it does when
/// something goes wrong.
///

#include "arude/exception.hpp"
#include "arude/exec/context.hpp"
#include "arude/exec/exec.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/strand_source.hpp"
#include "arude/fs/change.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "arude/fs/watch.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "test/helpers/exec_shutdown_guard.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <span>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using arude::exec::context;
using arude::exec::source_ref;
using arude::fs::change;
using arude::fs::change_kind;
using arude::fs::scan_error;
using arude::fs::scan_root;

using context_watch_t = arude::fs::watch<source_ref<context>>;

///
/// Long enough for any scan here, short enough not to hang a broken run for
/// long.
///
inline constexpr auto patience = std::chrono::seconds{10};

///
/// Records what a watch announces, and lets a test wait for it.
///
/// Declare it before the watch and connect it after, so the watch is
/// destroyed first and no slot can still be running when this goes.
///
class recorder final
{
public:
  ///
  /// Connects to a watch's signals.
  /// \param sigs The watch's signals.
  ///
  auto connect(arude::fs::watch_sigs& sigs) -> void;

  ///
  /// Waits until a number of scans have finished.
  /// \param count How many, counted from the start.
  /// \return Whether they did in time.
  ///
  [[nodiscard]] auto wait_for_scans(std::size_t count) -> bool;

  ///
  /// Waits until a change has been announced.
  /// \param kind Its kind.
  /// \param path Its path.
  /// \return Whether it was in time.
  ///
  [[nodiscard]] auto wait_for_change(change_kind kind, const std::filesystem::path& path) -> bool;

  ///
  /// The changes announced since the last call.
  /// \return Them, in order.
  ///
  [[nodiscard]] auto take_changes() -> std::vector<change>;

  ///
  /// The errors announced so far.
  /// \return Them, in order.
  ///
  [[nodiscard]] auto errors() -> std::vector<scan_error>;

  ///
  /// How many times the changed signal was emitted.
  /// \return The count.
  ///
  [[nodiscard]] auto batches() -> std::size_t;

private:
  std::mutex mutex_;
  std::condition_variable changed_;
  std::vector<change> changes_;
  std::vector<scan_error> errors_;
  std::size_t scans_ = 0;
  std::size_t batches_ = 0;
  std::vector<arude::sigslot::scoped_connection> connections_;
};

///
///
auto recorder::connect(arude::fs::watch_sigs& sigs) -> void
{
  connections_.emplace_back(sigs.changed.connect(
    [this](const std::span<const change> changes) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      changes_.insert(changes_.end(), changes.begin(), changes.end());
      ++batches_;
    }));
  connections_.emplace_back(sigs.scan_failed.connect(
    [this](const scan_error& error) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      errors_.push_back(error);
    }));
  connections_.emplace_back(sigs.scanned.connect(
    [this] -> void
    {
      {
        const auto lock = std::scoped_lock{mutex_};
        ++scans_;
      }
      changed_.notify_all();
    }));
}

///
///
auto recorder::wait_for_scans(const std::size_t count) -> bool
{
  auto lock = std::unique_lock{mutex_};
  return changed_.wait_for(lock, patience, [this, count] -> bool { return scans_ >= count; });
}

///
///
auto recorder::wait_for_change(const change_kind kind, const std::filesystem::path& path) -> bool
{
  auto lock = std::unique_lock{mutex_};
  return changed_.wait_for(
    lock,
    patience,
    [this, kind, &path] -> bool
    {
      return std::ranges::any_of(
        changes_, [kind, &path](const change& item) -> bool { return item.kind == kind && item.path == path; });
    });
}

///
///
auto recorder::take_changes() -> std::vector<change>
{
  const auto lock = std::scoped_lock{mutex_};
  return std::exchange(changes_, {});
}

///
///
auto recorder::errors() -> std::vector<scan_error>
{
  const auto lock = std::scoped_lock{mutex_};
  return errors_;
}

///
///
auto recorder::batches() -> std::size_t
{
  const auto lock = std::scoped_lock{mutex_};
  return batches_;
}

///
/// A source that hands out a limited number of schedulers and then throws,
/// as one whose pool has gone would.
///
class flaky_source final
{
public:
  ///
  /// Ctor.
  /// \param ctx Where the schedulers handed out come from.
  /// \param allowed How many to hand out; counted down by every request.
  ///
  flaky_source(context& ctx, std::atomic<int>& allowed);

  ///
  /// A scheduler, while any are left.
  /// \param prio The priority to queue at.
  /// \return The scheduler.
  /// \throws std::runtime_error Once none are left.
  ///
  [[nodiscard]] auto scheduler(arude::exec::priority prio) const -> arude::exec::pool_scheduler;

private:
  context* ctx_;
  std::atomic<int>* allowed_;
};

///
///
flaky_source::flaky_source(context& ctx, std::atomic<int>& allowed)
  : ctx_{&ctx}
  , allowed_{&allowed}
{
}

///
///
auto flaky_source::scheduler(const arude::exec::priority prio) const -> arude::exec::pool_scheduler
{
  if(allowed_->fetch_sub(1) <= 0)
  {
    throw std::runtime_error{"No scheduler left."};
  }
  return ctx_->scheduler(prio);
}

///
/// Options without notifications or automatic scans, so a test decides when
/// each scan happens.
/// \return The options.
///
auto manual() -> arude::fs::watch_options
{
  return {
    .notify = false,
    .poll_interval = std::chrono::milliseconds::zero(),
    .recheck_interval = std::chrono::milliseconds::zero(),
  };
}

///
/// One root, for a watch on one directory.
/// \param path The directory.
/// \param filter Which entries to record.
/// \return The roots.
///
auto one_root(const std::filesystem::path& path, arude::fs::filter_t filter = {}) -> std::array<scan_root, 1>
{
  return {
    scan_root{path, {}, std::move(filter)}
  };
}

///
/// The listing a scan of one directory gives.
/// \param path The directory.
/// \return The listing.
///
auto scanned(const std::filesystem::path& path) -> arude::fs::listing_t
{
  return arude::fs::scan(scan_root{path}).listing;
}

///
/// Fills a directory with a small tree.
/// \param root The directory.
///
auto make_tree(const std::filesystem::path& root) -> void
{
  std::filesystem::create_directories(root / "a" / "b");
  std::filesystem::create_directories(root / "c");
  test_helpers::write_text(root / "top.txt", "top");
  test_helpers::write_text(root / "a" / "one.txt", "1");
  test_helpers::write_text(root / "a" / "b" / "two.txt", "22");
  test_helpers::write_text(root / "c" / "three.txt", "333");
}

using kinds_and_paths_t = std::vector<std::pair<change_kind, std::filesystem::path>>;

///
/// The kinds and paths of a list of changes, sorted, for comparing sets of
/// them where the order is not the point. Directories modified are left out.
/// \param changes The changes.
/// \return Their kinds and paths.
///
auto kinds_and_paths(const std::vector<change>& changes) -> kinds_and_paths_t
{
  auto result = kinds_and_paths_t{};
  for(const auto& item : changes)
  {
    // Whether a directory's modification time moves when an entry in it is
    // renamed, or when it is renamed itself, differs between filesystems.
    if(item.kind != change_kind::modified || item.state.type != arude::fs::entry_type::directory)
    {
      result.emplace_back(item.kind, item.path);
    }
  }
  std::ranges::sort(result);
  return result;
}

} // namespace

TEST_CASE("A watch first reports everything that is there", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_initial"};
  make_tree(dir.path());
  auto ctx = context{4};
  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  events.connect(watch.sigs());

  watch.start();
  REQUIRE(events.wait_for_scans(1));

  const auto changes = events.take_changes();
  const auto expected = scanned(dir.path());
  CHECK(changes == arude::fs::list_existing(expected));
  CHECK(changes.size() == 7);
  CHECK(watch.listing() == expected);
  REQUIRE(watch.roots().size() == 1);
  CHECK(watch.roots().front().base() == scan_root{dir.path()}.base());
  CHECK_FALSE(watch.notified());
  CHECK(events.errors().empty());
}

TEST_CASE("A watch reports what changed when it scans again", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_changes"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{4};
  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  std::ignore = events.take_changes();

  test_helpers::write_text(dir.file("new.txt"), "new");
  test_helpers::write_text(dir.file("top.txt"), "top, and longer");
  std::filesystem::remove(dir.path() / "c" / "three.txt");
  std::filesystem::rename(dir.path() / "a", dir.path() / "renamed");

  watch.rescan();
  REQUIRE(events.wait_for_scans(2));

  const auto renamed = base / "renamed";
  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                { change_kind::created,          base / "new.txt"},
                                                { change_kind::removed,  base / "c" / "three.txt"},
                                                {change_kind::modified,          base / "top.txt"},
                                                {   change_kind::moved,                   renamed},
                                                {   change_kind::moved,             renamed / "b"},
                                                {   change_kind::moved, renamed / "b" / "two.txt"},
                                                {   change_kind::moved,       renamed / "one.txt"},
  });
  CHECK(watch.listing() == scanned(dir.path()));
}

TEST_CASE("A watch rescans only the paths it is asked to", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_paths"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{4};
  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  std::ignore = events.take_changes();

  test_helpers::write_text(dir.path() / "a" / "b" / "two.txt", "deeper, and longer");
  test_helpers::write_text(dir.path() / "c" / "three.txt", "not looked at");
  test_helpers::write_text(dir.path() / "c" / "new.txt", "");

  watch.rescan(base / "a");
  REQUIRE(events.wait_for_scans(2));
  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::modified, base / "a" / "b" / "two.txt"}
  });

  watch.rescan(std::vector{base / "c" / "new.txt", base / "c" / "missing.txt"});
  REQUIRE(events.wait_for_scans(3));
  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                { change_kind::created,   base / "c" / "new.txt"},
                                                {change_kind::modified, base / "c" / "three.txt"},
  });
  CHECK(watch.listing() == scanned(dir.path()));
}

TEST_CASE("A watch rescans no path its excludes leave out", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_paths_excluded"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};
  auto events = recorder{};
  auto watch = context_watch_t{std::array{scan_root{dir.path(), {"*.part", "/c"}}}, manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  std::ignore = events.take_changes();

  test_helpers::write_text(dir.path() / "a" / "movie.part", "");
  test_helpers::write_text(dir.path() / "c" / "new.txt", "");
  std::filesystem::create_directories(dir.path() / "a" / "fresh");
  watch.rescan(std::vector{base / "a" / "movie.part", base / "c" / "new.txt", base / "c", base / "a" / "fresh"});
  REQUIRE(events.wait_for_scans(2));

  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::created, base / "a" / "fresh"}
  });
  CHECK(
    watch.listing() == arude::fs::scan(
                         scan_root{
                           dir.path(), {"*.part", "/c"}
  })
                         .listing);
}

TEST_CASE("A watch takes a root within a part another excludes", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_nested"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};
  auto events = recorder{};

  // As a tree of check boxes gives: everything, but not a, and yet a/b.
  const auto roots = std::vector{
    scan_root{dir.path(), {"/a"}},
    scan_root{dir.path() / "a" / "b"}
  };
  auto watch = context_watch_t{roots, manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));

  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::existing, base / "a" / "b" / "two.txt"},
                                                {change_kind::existing,                   base / "c"},
                                                {change_kind::existing,     base / "c" / "three.txt"},
                                                {change_kind::existing,             base / "top.txt"},
  });

  test_helpers::write_text(dir.path() / "a" / "b" / "new.txt", "");
  test_helpers::write_text(dir.path() / "a" / "ignored.txt", "");
  watch.rescan(std::vector{base / "a" / "b" / "new.txt", base / "a" / "ignored.txt"});
  REQUIRE(events.wait_for_scans(2));
  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::created, base / "a" / "b" / "new.txt"}
  });
}

TEST_CASE("A watch on several roots finds a move from one to another", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_roots"};
  std::filesystem::create_directories(dir.path() / "incoming");
  std::filesystem::create_directories(dir.path() / "library");
  test_helpers::write_text(dir.path() / "incoming" / "movie.mkv", "frames");
  test_helpers::write_text(dir.path() / "incoming" / "movie.mkv.part", "");
  test_helpers::write_text(dir.path() / "outside.txt", "");

  const auto roots = std::vector{
    scan_root{dir.path() / "incoming", {"*.part"}},
    scan_root{dir.path() / "library"},
  };
  auto ctx = context{2};
  auto events = recorder{};
  auto watch = context_watch_t{roots, manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::existing, roots[0].base() / "movie.mkv"}
  });

  std::filesystem::rename(dir.path() / "incoming" / "movie.mkv", dir.path() / "library" / "movie.mkv");
  watch.rescan();
  REQUIRE(events.wait_for_scans(2));

  const auto changes = events.take_changes();
  REQUIRE(changes.size() == 1);
  CHECK(changes.front().kind == change_kind::moved);
  CHECK(changes.front().path == roots[1].base() / "movie.mkv");
  CHECK(changes.front().from == roots[0].base() / "movie.mkv");
}

TEST_CASE("A watch announces the first scan of an empty tree, and no later scan that found nothing", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_empty"};
  auto ctx = context{2};
  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  events.connect(watch.sigs());

  watch.start();
  REQUIRE(events.wait_for_scans(1));
  CHECK(events.batches() == 1);

  watch.rescan();
  REQUIRE(events.wait_for_scans(2));
  CHECK(events.batches() == 1);
  CHECK(events.take_changes().empty());
}

TEST_CASE("A watch started from a baseline reports what changed since", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_baseline"};
  make_tree(dir.path());
  const auto baseline = scanned(dir.path());
  test_helpers::write_text(dir.file("while_away.txt"), "");

  auto ctx = context{2};
  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start(baseline);
  REQUIRE(events.wait_for_scans(1));

  CHECK(
    kinds_and_paths(events.take_changes()) ==
    kinds_and_paths_t{
      {change_kind::created, scan_root{dir.path()}.base() / "while_away.txt"}
  });
}

TEST_CASE("A watch scans on its own at its interval", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_interval"};
  auto ctx = context{2};
  auto events = recorder{};
  auto options = manual();
  options.poll_interval = std::chrono::milliseconds{5};
  auto watch = context_watch_t{one_root(dir.path()), options, source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));

  test_helpers::write_text(dir.file("appeared.txt"), "");
  CHECK(events.wait_for_change(change_kind::created, scan_root{dir.path()}.base() / "appeared.txt"));
}

TEST_CASE("A watch hears of changes from the system and reads only where they are", "[fs][watch][notify]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_notify"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};
  auto events = recorder{};
  // The default settle, which keeps the two halves of a move from one
  // directory to another in one scan; see watch_options::settle.
  auto options = manual();
  options.notify = true;
  options.settle = arude::fs::watch_options{}.settle;
  auto watch = context_watch_t{one_root(dir.path()), options, source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  if(!watch.notified())
  {
    // As where inotify's limit on instances has been reached; the log says.
    SKIP("No change notifications here.");
  }

  SECTION("A file created, modified, moved and removed")
  {
    test_helpers::write_text(dir.path() / "a" / "new.txt", "");
    CHECK(events.wait_for_change(change_kind::created, base / "a" / "new.txt"));
    test_helpers::write_text(dir.path() / "a" / "new.txt", "longer");
    CHECK(events.wait_for_change(change_kind::modified, base / "a" / "new.txt"));
    std::filesystem::rename(dir.path() / "a" / "new.txt", dir.path() / "c" / "new.txt");
    CHECK(events.wait_for_change(change_kind::moved, base / "c" / "new.txt"));
    std::filesystem::remove(dir.path() / "c" / "new.txt");
    CHECK(events.wait_for_change(change_kind::removed, base / "c" / "new.txt"));
  }

  SECTION("A directory created, and filled once it is watched")
  {
    std::filesystem::create_directories(dir.path() / "fresh");
    CHECK(events.wait_for_change(change_kind::created, base / "fresh"));
    test_helpers::write_text(dir.path() / "fresh" / "inner.txt", "");
    CHECK(events.wait_for_change(change_kind::created, base / "fresh" / "inner.txt"));
  }

  SECTION("A directory moved out of the tree")
  {
    const auto outside = std::filesystem::path{dir.path().string() + "_moved_out"};
    std::filesystem::rename(dir.path() / "c", outside);
    CHECK(events.wait_for_change(change_kind::removed, base / "c" / "three.txt"));
    std::filesystem::remove_all(outside);
  }

  SECTION("A directory moved within the tree, and changed beneath its new name")
  {
    std::filesystem::rename(dir.path() / "a", dir.path() / "c" / "a");
    CHECK(events.wait_for_change(change_kind::moved, base / "c" / "a" / "b" / "two.txt"));
    test_helpers::write_text(dir.path() / "c" / "a" / "b" / "later.txt", "");
    CHECK(events.wait_for_change(change_kind::created, base / "c" / "a" / "b" / "later.txt"));
  }

  watch.stop();
  CHECK(watch.listing() == scanned(dir.path()));
}

TEST_CASE("A watch ignores what it hears of excluded parts", "[fs][watch][notify]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_notify_excluded"};
  std::filesystem::create_directories(dir.path() / "keep");
  std::filesystem::create_directories(dir.path() / "skip");
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};
  auto events = recorder{};
  auto options = manual();
  options.notify = true;
  options.settle = std::chrono::milliseconds{1};
  auto watch = context_watch_t{std::array{scan_root{dir.path(), {"skip"}}}, options, source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  if(!watch.notified())
  {
    SKIP("No change notifications here.");
  }
  std::ignore = events.take_changes();

  // Notified in this order, so once the second is reported the first has
  // been dealt with too.
  test_helpers::write_text(dir.path() / "skip" / "ignored.txt", "");
  test_helpers::write_text(dir.path() / "keep" / "seen.txt", "");
  REQUIRE(events.wait_for_change(change_kind::created, base / "keep" / "seen.txt"));
  watch.stop();

  CHECK(
    kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                {change_kind::created, base / "keep" / "seen.txt"}
  });
  CHECK_FALSE(watch.listing().contains(base / "skip" / "ignored.txt"));
}

TEST_CASE("A watch with notifications scans everything at its recheck interval", "[fs][watch][notify]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_recheck"};
  auto ctx = context{2};
  auto events = recorder{};
  auto options = manual();
  options.notify = true;
  options.recheck_interval = std::chrono::milliseconds{5};
  auto watch = context_watch_t{one_root(dir.path()), options, source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  if(!watch.notified())
  {
    SKIP("No change notifications here.");
  }

  CHECK(events.wait_for_scans(5));
}

TEST_CASE("A watch's monitor acts on notifications once they have settled", "[fs][watch]")
{
  using clock_t = std::chrono::steady_clock;
  static constexpr auto settle = std::chrono::milliseconds{100};
  static constexpr auto interval = std::chrono::seconds{2};
  const auto start = clock_t::now();
  auto state = arude::fs::detail::monitor_state{.last_full = start};

  CHECK(arude::fs::detail::next_deadline(state, interval) == start + interval);
  CHECK_FALSE(arude::fs::detail::next_deadline(state, std::chrono::milliseconds::zero()));

  arude::fs::detail::hear(state, {}, settle, start);
  CHECK_FALSE(state.settle_at);

  arude::fs::detail::hear(
    state,
    {
      .directories = {"a", "b", "a"}
  },
    settle,
    start);
  CHECK(
    state.pending == arude::fs::detail::requests_t{
                       {"a", false},
                       {"b", false}
  });
  CHECK(state.settle_at == start + settle);
  CHECK(arude::fs::detail::next_deadline(state, interval) == start + settle);
  CHECK(arude::fs::detail::next_deadline(state, std::chrono::milliseconds::zero()) == start + settle);

  // Later notifications do not put it off.
  arude::fs::detail::hear(state, {.overflow = true}, settle, start + settle / 2);
  CHECK(state.overflow);
  CHECK(state.settle_at == start + settle);
}

TEST_CASE("A watch with a strand source of one reads one directory at a time", "[fs][watch][strand]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_strand"};
  make_tree(dir.path());
  auto ctx = context{4};

  auto reading = std::atomic<int>{0};
  auto most = std::atomic<int>{0};
  const auto filter = [&reading, &most](
                        [[maybe_unused]] const std::filesystem::path& relative,
                        [[maybe_unused]] const arude::fs::entry& state) -> bool
  {
    const auto now = ++reading;
    auto seen = most.load();
    while(now > seen && !most.compare_exchange_weak(seen, now))
    {
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
    --reading;
    return true;
  };

  auto events = recorder{};
  auto watch = arude::fs::watch<arude::exec::strand_source<source_ref<context>>>{
    one_root(dir.path(), filter), manual(), std::in_place, source_ref{ctx}, std::size_t{1}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));

  CHECK(most.load() == 1);
  CHECK(watch.listing() == scanned(dir.path()));
}

TEST_CASE("A watch runs on the process-wide context by default", "[fs][watch]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(2);

  const auto dir = test_helpers::temp_directory{"arude_fs_watch_global"};
  make_tree(dir.path());
  auto events = recorder{};
  auto watch = arude::fs::watch<>{std::vector{dir.path()}, manual()};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));

  CHECK(events.take_changes().size() == 7);
}

TEST_CASE("A watch refuses to start where it cannot", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_misuse"};
  test_helpers::write_text(dir.file("file.txt"), "");
  std::filesystem::create_directories(dir.path() / "inner");
  auto ctx = context{2};

  SECTION("On a root that is not a directory")
  {
    auto watch = context_watch_t{one_root(dir.file("file.txt")), manual(), source_ref{ctx}};
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
    CHECK_THROWS_AS(watch.rescan(), arude::exception<void>);
    CHECK_THROWS_AS(watch.rescan(dir.path()), arude::exception<void>);
  }

  SECTION("Without roots")
  {
    auto watch = context_watch_t{std::vector<scan_root>{}, manual(), source_ref{ctx}};
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
  }

  SECTION("On roots within one another")
  {
    auto watch = context_watch_t{
      std::vector{dir.path(), dir.path() / "inner"},
      manual(), source_ref{ctx}
    };
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
  }

  SECTION("Twice, or after a stop")
  {
    auto events = recorder{};
    auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
    events.connect(watch.sigs());
    watch.start();
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
    REQUIRE(events.wait_for_scans(1));

    watch.stop();
    watch.stop();
    CHECK_NOTHROW(watch.rescan());
    CHECK_NOTHROW(watch.rescan(dir.path()));
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
  }

  SECTION("After a stop without a start")
  {
    auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
    watch.stop();
    CHECK_THROWS_AS(watch.start(), arude::exception<void>);
  }
}

TEST_CASE("A watch folds rescans asked for while it scans into one", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_fold"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};

  // While holding, a scan waits at its first entry until released, so that
  // the requests are all made while one runs. How many scans they fold into
  // is not fixed: the scanned signal is emitted just before a scan counts as done, so
  // a request made then is folded too.
  auto holding = std::atomic<bool>{false};
  auto released = std::atomic<bool>{false};
  const auto hold = [&holding, &released](
                      [[maybe_unused]] const std::filesystem::path& relative,
                      [[maybe_unused]] const arude::fs::entry& state) -> bool
  {
    while(holding.load() && !released.load())
    {
      std::this_thread::yield();
    }
    return true;
  };

  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path(), hold), manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  std::ignore = events.take_changes();
  holding = true;

  SECTION("Full ones")
  {
    for(auto i = 0; i < 20; ++i)
    {
      watch.rescan();
    }
    test_helpers::write_text(dir.file("late.txt"), "");
    released = true;
    CHECK(events.wait_for_change(change_kind::created, base / "late.txt"));
  }

  SECTION("Partial ones")
  {
    test_helpers::write_text(dir.path() / "a" / "new.txt", "");
    test_helpers::write_text(dir.path() / "c" / "new.txt", "");
    watch.rescan(base / "a");
    watch.rescan(base / "c");
    watch.rescan(base / "a");
    released = true;
    REQUIRE(events.wait_for_change(change_kind::created, base / "a" / "new.txt"));
    REQUIRE(events.wait_for_change(change_kind::created, base / "c" / "new.txt"));
    CHECK(
      kinds_and_paths(events.take_changes()) == kinds_and_paths_t{
                                                  {change_kind::created, base / "a" / "new.txt"},
                                                  {change_kind::created, base / "c" / "new.txt"},
    });
  }

  SECTION("Partial ones, then a full one, which covers them")
  {
    watch.rescan();
    watch.rescan(base / "a");
    watch.rescan();
    released = true;
    REQUIRE(events.wait_for_scans(2));
  }

  watch.stop();
  CHECK(watch.listing() == scanned(dir.path()));
}

TEST_CASE("A watch reads a directory itself when there is nowhere to queue it", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_flaky"};
  make_tree(dir.path());
  auto ctx = context{2};

  SECTION("Partway through a scan")
  {
    auto allowed = std::atomic<int>{1}; // The scan's first task only.
    auto events = recorder{};
    auto watch = arude::fs::watch<flaky_source>{
      one_root(dir.path()), manual(), flaky_source{ctx, allowed}
    };
    events.connect(watch.sigs());
    watch.start();
    REQUIRE(events.wait_for_scans(1));

    CHECK(watch.listing() == scanned(dir.path()));
  }

  SECTION("Partway through a scan, with a filter that throws")
  {
    auto allowed = std::atomic<int>{1};
    auto events = recorder{};
    auto watch = arude::fs::watch<flaky_source>{
      one_root(
        dir.path(),
        [](const std::filesystem::path& relative, [[maybe_unused]] const arude::fs::entry& state) -> bool
        {
          if(relative.parent_path() == "c")
          {
            throw std::runtime_error{"Filter failed."};
          }
          return true;
                                                                                                         }
                ),
      manual(),
      flaky_source{ctx, allowed}
    };
    events.connect(watch.sigs());
    watch.start();
    REQUIRE(events.wait_for_scans(1));

    CHECK(events.errors().size() == 1);
  }

  SECTION("For the first task, so the scan cannot start")
  {
    auto allowed = std::atomic<int>{0};
    auto watch = arude::fs::watch<flaky_source>{
      one_root(dir.path()), manual(), flaky_source{ctx, allowed}
    };
    CHECK_THROWS_AS(watch.start(), std::runtime_error);
    CHECK_THROWS_AS(watch.rescan(), std::runtime_error);
    CHECK_THROWS_AS(watch.rescan(dir.path()), std::runtime_error);
  }

  SECTION("For the first task of a scan asked for during another")
  {
    // The first scan is held at its root until the second has been asked
    // for. Its first task and the three directories beneath the root take the
    // four schedulers there are; the second scan then finds none left, and is
    // reported rather than lost.
    auto allowed = std::atomic<int>{4};
    auto released = std::atomic<bool>{false};
    const auto hold = [&released](
                        [[maybe_unused]] const std::filesystem::path& relative,
                        [[maybe_unused]] const arude::fs::entry& state) -> bool
    {
      while(!released.load())
      {
        std::this_thread::yield();
      }
      return true;
    };

    auto events = recorder{};
    auto watch = arude::fs::watch<flaky_source>{
      one_root(dir.path(), hold), manual(), flaky_source{ctx, allowed}
    };
    events.connect(watch.sigs());
    watch.start();
    watch.rescan();
    released = true;
    REQUIRE(events.wait_for_scans(1));

    // Idle again once the failure has been reported, so a request then tries
    // afresh, and fails the same way.
    auto threw = false;
    for(auto attempt = 0; attempt < 1000 && !threw; ++attempt)
    {
      try
      {
        watch.rescan();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
      }
      catch(const std::runtime_error&)
      {
        threw = true;
      }
    }
    CHECK(threw);
  }
}

TEST_CASE("A watch keeps going when a slot throws", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_slot_throws"};
  auto ctx = context{2};
  auto events = recorder{};
  auto thrown = std::atomic<bool>{false};
  auto watch = context_watch_t{one_root(dir.path()), manual(), source_ref{ctx}};
  const auto throwing = arude::sigslot::scoped_connection{watch.sigs().changed.connect(
    [&thrown]([[maybe_unused]] const std::span<const change> changes) -> void
    {
      if(!thrown.exchange(true))
      {
        throw std::runtime_error{"Slot failed."};
      }
    })};
  events.connect(watch.sigs());

  watch.start();
  while(!thrown.load())
  {
    std::this_thread::yield();
  }

  test_helpers::write_text(dir.file("later.txt"), "");
  watch.rescan();
  CHECK(events.wait_for_change(change_kind::created, scan_root{dir.path()}.base() / "later.txt"));
}

TEST_CASE("A watch keeps what was beneath a directory it could not read", "[fs][watch]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_watch_unread"};
  make_tree(dir.path());
  const auto base = scan_root{dir.path()}.base();
  auto ctx = context{2};

  auto refuse = std::atomic<bool>{false};
  const auto filter =
    [&refuse](const std::filesystem::path& relative, [[maybe_unused]] const arude::fs::entry& state) -> bool
  {
    if(refuse.load() && relative.parent_path() == "c")
    {
      throw std::runtime_error{"Filter failed."};
    }
    return true;
  };

  auto events = recorder{};
  auto watch = context_watch_t{one_root(dir.path(), filter), manual(), source_ref{ctx}};
  events.connect(watch.sigs());
  watch.start();
  REQUIRE(events.wait_for_scans(1));
  const auto before = watch.listing();

  refuse = true;
  watch.rescan();
  REQUIRE(events.wait_for_scans(2));
  watch.rescan(base / "c");
  REQUIRE(events.wait_for_scans(3));

  const auto cancelled = scan_error{.path = base / "c", .error = std::make_error_code(std::errc::operation_canceled)};
  CHECK(events.errors() == std::vector{cancelled, cancelled});
  CHECK(watch.listing() == before);
}
