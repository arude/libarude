///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Watching directory trees: arude::fs::watch, with its options
/// arude::fs::watch_options and its signals arude::fs::watch_sigs.
///
#pragma once

#include "arude/exception.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/scope_owner.hpp"
#include "arude/fs/change.hpp"
#include "arude/fs/detail/notifier.hpp"
#include "arude/fs/detail/scan_pass.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <concepts>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <stop_token>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace arude::fs
{

///
/// How an arude::fs::watch finds changes.
///
/// By default a watch relies on the operating system's change notifications
/// alone, and scans everything only when it starts and when rescan() is
/// called. Full scans at intervals are there to turn on where that is not
/// enough: where notifications are not available, or as a safety net for
/// anything they miss.
///
struct watch_options final
{
  ///
  /// Whether to use the operating system's change notifications: when one
  /// says a directory changed, only that directory is read again, along with
  /// anything new in it. inotify on Linux, FSEvents on macOS and
  /// ReadDirectoryChangesW on Windows.
  ///
  bool notify = true;

  ///
  /// How long to wait after a notification before reading anything, so that
  /// a burst of them, as a copy in progress sends, is handled in one go. The
  /// wait starts at the first of them and is not extended by later ones.
  ///
  /// It also keeps the two halves of a move together. A move from one
  /// directory to another is notified for each directory, on Windows in two
  /// separate deliveries, and it is reported as a move only if both are read
  /// in the same scan; otherwise it is a removal and a creation.
  ///
  std::chrono::milliseconds settle = std::chrono::milliseconds{100};

  ///
  /// How long to wait between full scans while notifications are not used:
  /// turned off, or failing, as when inotify's limit on watches is reached.
  /// Zero, the default, turns these scans off.
  ///
  std::chrono::milliseconds poll_interval = std::chrono::milliseconds::zero();

  ///
  /// How long to wait between full scans while notifications are used, as a
  /// safety net for anything they miss. Zero, the default, turns these scans
  /// off; a scan still follows a notification that some were lost.
  ///
  std::chrono::milliseconds recheck_interval = std::chrono::milliseconds::zero();

  ///
  /// The priority the directories are read at.
  ///
  exec::priority priority = exec::priority::low;
};

///
/// What an arude::fs::watch announces. Every signal is emitted on one of the
/// scheduler's threads, at the end of a scan, and scans never overlap, so no
/// two emissions run at once.
///
struct watch_sigs final
{
  ///
  /// The changes a scan found, in the order diff() gives them; the first scan
  /// reports every entry as change_kind::existing. Not emitted for a scan that
  /// found nothing, except that first one, so an empty tree is announced too.
  /// The span is valid during the emission only.
  ///
  sigslot::sig<void(std::span<const change>), sigslot::default_collector_policy_t, sigslot::multi_thread> on_changes;

  ///
  /// A directory a scan could not read. What was beneath it is kept as the
  /// previous scan found it, rather than reported removed. Emitted before
  /// on_changes.
  ///
  sigslot::sig<void(const scan_error&), sigslot::default_collector_policy_t, sigslot::multi_thread> on_scan_error;

  ///
  /// A scan has finished and its changes have been announced. Emitted after
  /// every scan, full or partial, whether or not it found anything.
  ///
  sigslot::sig<void(), sigslot::default_collector_policy_t, sigslot::multi_thread> on_scanned;
};

} // namespace arude::fs

namespace arude::fs::detail
{

///
/// Logs what went wrong in a watch where there is nobody to throw to: in its
/// queued work, in its monitor thread, or in a slot.
/// \param roots The watch's roots.
/// \param error The exception.
///
auto report_watch_error(std::span<const scan_root> roots, const std::exception_ptr& error) noexcept -> void;

///
/// What a watch's monitor thread keeps between one wait and the next.
///
struct monitor_state final
{
  std::chrono::steady_clock::time_point last_full;                ///< When the last full scan was asked for.
  requests_t pending;                                             ///< The directories notified since the last request.
  bool overflow = false;                                          ///< Whether notifications were lost since then.
  std::optional<std::chrono::steady_clock::time_point> settle_at; ///< When to act on what was notified.
};

///
/// When the monitor thread next has something to do.
/// \param state What it keeps.
/// \param interval How long to wait between full scans; zero for never.
/// \return The time; never, if empty.
///
[[nodiscard]] auto next_deadline(const monitor_state& state, std::chrono::milliseconds interval)
  -> std::optional<std::chrono::steady_clock::time_point>;

///
/// Records what a wait was told.
/// \param state What the monitor thread keeps.
/// \param heard What the wait returned.
/// \param settle How long to wait after the first notification.
/// \param now The time.
///
auto hear(
  monitor_state& state, notification heard, std::chrono::milliseconds settle, std::chrono::steady_clock::time_point now)
  -> void;

} // namespace arude::fs::detail

namespace arude::fs
{

///
/// Watches directory trees and announces what changes in them: entries
/// created, removed, modified and moved.
///
/// It finds changes the way git finds them in a working tree. A scan reads
/// the type, size, modification time and identity of every entry, and
/// compares them with what it read before; see diff() for what counts as a
/// change and how a move is told apart from a removal and a creation, even a
/// move from one root to another. The first scan reports everything that is
/// there, unless start() is handed a listing to compare with instead, such as
/// one kept from an earlier run, in which case it reports what changed while
/// nobody was watching.
///
/// Where the operating system notifies changes, a watch reads only the
/// directories they are in, which is what git's fsmonitor and a media
/// server's partial scans do; see watch_options for when it scans everything.
///
/// The work runs on schedulers from TSource, one task per directory. On a
/// thread pool the directories are read in parallel. Most of a scan's time
/// goes on waiting for metadata, which an SSD, a network share or the cache
/// serves faster when asked for several entries at once; git's
/// core.preloadIndex checks its index in parallel for the same reason. A
/// spinning disk with a cold cache may do better with less. To cap how much
/// runs at once, use an arude::exec::strand_source; with a limit of 1 the tree
/// is read one directory at a time.
///
/// \code{.cpp}
/// auto ctx = arude::exec::context{4};
/// const auto roots = std::array{
///   arude::fs::scan_root{"/srv/media/movies", {"*.part"}},
///   arude::fs::scan_root{"/srv/media/shows", {"@eaDir", "/incoming"}},
/// };
/// auto media = arude::fs::watch<arude::exec::source_ref<arude::exec::context>>{
///   roots, {}, arude::exec::source_ref{ctx}};
///
/// const auto connection = arude::sigslot::scoped_connection{media.sigs().on_changes.connect(
///   [](const std::span<const arude::fs::change> changes) -> void
///   {
///     for(const auto& change : changes)
///     {
///       std::println("{} {}", arude::enum_name(change.kind), change.path.string());
///     }
///   })};
///
/// media.start(); // Lists everything there, then reports what changes.
/// \endcode
///
/// \tparam TSource Where schedulers come from: the process-wide context by
///         default, a source_ref to a context or pool, or a strand_source.
///
/// \note A change that leaves the size and the modification time as they were
/// goes unnoticed by a scan, which can happen when a file is rewritten within
/// the resolution of the filesystem's timestamps. git calls this the racy-git
/// problem and solves it by reading contents; this does not read contents.
///
/// \note Nothing is followed across a symbolic link, so a link cannot make a
/// scan loop.
///
template<exec::scheduler_source_c TSource = exec::global_source>
// NOLINTNEXTLINE(misc-multiple-inheritance): signals and a joined scope are separate concerns, each a base.
class watch final
  : public signal_owner<watch_sigs>
  , private exec::scope_owner<watch<TSource>, TSource>
{
public:
  ///
  /// Ctor with a default-constructed source, which for global_source means
  /// the process-wide context. Nothing is scanned until start().
  /// \param roots The directories to watch, with what to leave out of each.
  ///        One may lie within another only where the other excludes it.
  /// \param options How to watch.
  ///
  explicit watch(scan_roots_c auto&& roots, watch_options options = {})
    requires std::default_initializable<TSource>;

  ///
  /// Ctor with a given source. Nothing is scanned until start().
  /// \param roots The directories to watch, with what to leave out of each.
  ///        One may lie within another only where the other excludes it.
  /// \param options How to watch.
  /// \param source Where schedulers come from.
  ///
  watch(scan_roots_c auto&& roots, watch_options options, TSource source);

  ///
  /// Ctor that builds the source in place, for one that cannot be moved, such
  /// as a strand_source. Nothing is scanned until start().
  /// \param roots The directories to watch, with what to leave out of each.
  ///        One may lie within another only where the other excludes it.
  /// \param options How to watch.
  /// \param tag Selects this ctor.
  /// \param args What the source's ctor takes.
  /// \throws What the source's ctor throws.
  ///
  watch(scan_roots_c auto&& roots, watch_options options, std::in_place_t tag, auto&&... args)
    requires std::constructible_from<TSource, decltype(args)...>;

  ///
  /// Dtor, which stops as stop() does. Must not run on one of the scheduler's
  /// threads, nor in a slot of the watch's signals.
  ///
  ~watch() noexcept;

  ///
  /// Queued work holds on to the watch, so it is not copied.
  ///
  watch(const watch&) = delete;

  ///
  /// \see watch(const watch&)
  ///
  watch(watch&&) = delete;

  ///
  /// \see watch(const watch&)
  ///
  auto operator=(const watch&) -> watch& = delete;

  ///
  /// \see watch(const watch&)
  ///
  auto operator=(watch&&) -> watch& = delete;

  ///
  /// Starts watching: queues the first scan, which reports every entry as
  /// change_kind::existing, and starts the notifications and the automatic
  /// scans.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If there are no roots, if a root's base is not
  ///         a directory, if one root lies within another that does not
  ///         exclude it, or if the watch was started or stopped before.
  /// \throws What the source throws when asked for a scheduler: for
  ///         global_source, arude::exception if the process-wide context is
  ///         not running.
  /// \throws std::system_error If what the notifications or the automatic
  ///         scans need cannot be set up.
  ///
  auto start(std::source_location location = std::source_location::current()) -> void;

  ///
  /// Starts watching from a listing taken earlier, so that the first scan
  /// reports what changed since then rather than everything that is there.
  /// \param baseline What the trees held before, as listing() or scan()
  ///        returned it.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws What start() throws.
  ///
  auto start(listing_t baseline, std::source_location location = std::source_location::current()) -> void;

  ///
  /// Asks for a full scan now. If one is running, a full one follows it;
  /// requests made while that one waits are folded into it. Does nothing once
  /// stopped.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If the watch has not been started.
  /// \throws What the source throws when asked for a scheduler.
  ///
  auto rescan(std::source_location location = std::source_location::current()) -> void;

  ///
  /// Asks for some paths to be scanned now, as when something outside knows
  /// where the trees changed. A listed directory is read again with
  /// everything beneath it. Anything else, a file, something new, or
  /// something gone, has the directory it is in read again, along with
  /// anything new there. A path in none of the roots is ignored.
  ///
  /// If a scan is running, these follow it; requests made while they wait are
  /// folded in with them. Does nothing once stopped.
  ///
  /// \param paths The paths, as the listing spells them.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If the watch has not been started.
  /// \throws What the source throws when asked for a scheduler.
  ///
  auto
  rescan(std::span<const std::filesystem::path> paths, std::source_location location = std::source_location::current())
    -> void;

  ///
  /// Asks for one path to be scanned now.
  /// \param path The path, as the listing spells it.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws What rescan(std::span<const std::filesystem::path>) throws.
  ///
  auto rescan(const std::filesystem::path& path, std::source_location location = std::source_location::current())
    -> void;

  ///
  /// Stops watching: ends the notifications and the automatic scans, drops
  /// the directories not yet read, and waits for those being read. A slot may
  /// still be called until this returns, and is not called afterwards.
  /// Calling it again does nothing; the watch cannot be started again.
  ///
  /// Must not be called on one of the scheduler's threads, nor in a slot of
  /// the watch's signals, nor from two threads at once.
  ///
  auto stop() noexcept -> void;

  ///
  /// The trees as the last finished scan found them.
  /// \return A copy of the listing; empty until the first scan finishes, or
  ///         the baseline handed to start().
  ///
  [[nodiscard]] auto listing() const -> listing_t;

  ///
  /// The directories watched.
  /// \return The roots, as handed to the ctor.
  ///
  [[nodiscard]] auto roots() const -> std::span<const scan_root>;

  ///
  /// Whether change notifications cover every directory watched.
  /// \return False before start(), when watch_options::notify is off, where
  ///         the platform offers none, and while one directory or more could
  ///         not be added to them; the watch then scans at
  ///         watch_options::poll_interval.
  ///
  [[nodiscard]] auto notified() const -> bool;

private:
  using scope_owner_t = exec::scope_owner<watch, TSource>;
  using clock_t = std::chrono::steady_clock;

  ///
  /// What start() does, with or without a baseline.
  /// \param baseline The listing to compare the first scan with.
  /// \param first Whether the first scan reports everything as existing.
  /// \param location The call site a failure reports.
  ///
  auto begin(listing_t baseline, bool first, std::source_location location) -> void;

  ///
  /// Throws unless the watch has been started.
  /// \param location The call site a failure reports.
  ///
  auto check_started(std::source_location location) const -> void;

  ///
  /// Starts a full scan unless one is running.
  /// \param follow Whether a scan running now is to be followed by a full one.
  ///
  auto request_full(bool follow) -> void;

  ///
  /// Starts a partial scan, or has one follow the scan running now.
  /// \param requests What to read.
  ///
  auto request_partial(detail::requests_t requests) -> void;

  ///
  /// Starts a scan. Called only while no other runs.
  /// \param requests What a partial scan reads; null for a full scan.
  ///
  auto start_pass(const detail::requests_t* requests) -> void;

  ///
  /// The first task of a scan, on one of the scheduler's threads: queues the
  /// directories it starts from.
  ///
  auto run_pass() noexcept -> void;

  ///
  /// Queues the reading of one directory of the scan in progress.
  /// \param task The directory.
  ///
  auto queue_task(const detail::scan_task& task) -> void;

  ///
  /// Reads a directory and everything beneath it on the calling thread, for
  /// when there is nowhere to queue it.
  /// \param task The directory.
  ///
  auto read_here(const detail::scan_task& task) noexcept -> void;

  ///
  /// Reads one directory of the scan in progress, queues its subdirectories,
  /// and completes the scan if it was the last.
  /// \param task The directory.
  ///
  auto scan_directory(const detail::scan_task& task) noexcept -> void;

  ///
  /// Compares what the scan found with what was there before, announces the
  /// changes, and starts the next scan if one was asked for meanwhile.
  ///
  auto complete_pass() noexcept -> void;

  ///
  /// Compares what the scan found with what was there before, applies it to
  /// the listing, and announces the changes.
  ///
  auto announce_pass() noexcept -> void;

  ///
  /// Marks the watch as no longer scanning.
  ///
  auto idle() -> void;

  ///
  /// The body of the thread behind the notifications and the automatic
  /// scans.
  /// \param token Requested by stop().
  ///
  auto run_monitor(const std::stop_token& token) -> void;

  ///
  /// Asks for the scan what was notified calls for.
  /// \param state What the monitor thread keeps, which this resets.
  ///
  auto request_heard(detail::monitor_state& state) -> void;

  std::vector<scan_root> roots_;
  watch_options options_;

  mutable std::mutex mutex_;
  listing_t listing_;
  detail::requests_t requested_;
  bool started_ = false;
  bool running_ = false;
  bool again_ = false;
  bool first_ = true;

  std::atomic<bool> stopped_ = false;

  // Set by start(), under the lock, before anything uses it.
  std::unique_ptr<detail::notifier> notifier_;

  // Replaced only while no scan runs, and otherwise used only by the scan's
  // own tasks, so it needs no lock.
  std::unique_ptr<detail::scan_pass> pass_;

  std::jthread monitor_;
};

///
///
template<exec::scheduler_source_c TSource>
watch<TSource>::watch(scan_roots_c auto&& roots, watch_options options)
  requires std::default_initializable<TSource>
  : roots_{detail::to_scan_roots(std::forward<decltype(roots)>(roots))}
  , options_{options}
{
}

///
///
template<exec::scheduler_source_c TSource>
watch<TSource>::watch(scan_roots_c auto&& roots, watch_options options, TSource source)
  : scope_owner_t{std::move(source)}
  , roots_{detail::to_scan_roots(std::forward<decltype(roots)>(roots))}
  , options_{options}
{
}

///
///
template<exec::scheduler_source_c TSource>
watch<TSource>::watch(scan_roots_c auto&& roots, watch_options options, const std::in_place_t tag, auto&&... args)
  requires std::constructible_from<TSource, decltype(args)...>
  : scope_owner_t{tag, std::forward<decltype(args)>(args)...}
  , roots_{detail::to_scan_roots(std::forward<decltype(roots)>(roots))}
  , options_{options}
{
}

///
///
template<exec::scheduler_source_c TSource>
watch<TSource>::~watch() noexcept
{
  stop();
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::start(const std::source_location location) -> void
{
  begin({}, true, location);
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::start(listing_t baseline, const std::source_location location) -> void
{
  begin(std::move(baseline), false, location);
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::rescan(const std::source_location location) -> void
{
  check_started(location);
  request_full(true);
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::rescan(const std::span<const std::filesystem::path> paths, const std::source_location location)
  -> void
{
  check_started(location);
  auto requests = detail::requests_t{};
  for(const auto& path : paths)
  {
    requests.insert_or_assign(path, true);
  }
  request_partial(std::move(requests));
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::rescan(const std::filesystem::path& path, const std::source_location location) -> void
{
  rescan(std::span{&path, 1}, location);
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::stop() noexcept -> void
{
  stopped_.store(true);
  monitor_.request_stop();
  if(monitor_.joinable())
  {
    monitor_.join();
  }
  this->join_queued_work();
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::listing() const -> listing_t
{
  const auto lock = std::scoped_lock{mutex_};
  return listing_;
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::roots() const -> std::span<const scan_root>
{
  return roots_;
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::notified() const -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  return notifier_ && notifier_->complete();
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::begin(listing_t baseline, const bool first, const std::source_location location) -> void
{
  if(roots_.empty())
  {
    throw exception<void>{"arude: fs::watch: no directories to watch.", location};
  }
  for(const auto& root : roots_)
  {
    auto error = std::error_code{};
    if(!std::filesystem::is_directory(root.base(), error))
    {
      throw exception<void>{std::format("arude: fs::watch: '{}' is not a directory.", root.base().string()), location};
    }
  }
  if(const auto nested = detail::find_nested(roots_))
  {
    throw exception<void>{
      std::format(
        "arude: fs::watch: '{}' lies within '{}' without being excluded from it.",
        roots_.at(nested->second).base().string(),
        roots_.at(nested->first).base().string()),
      location};
  }

  {
    const auto lock = std::scoped_lock{mutex_};
    if(started_ || stopped_.load())
    {
      throw exception<void>{"arude: fs::watch: start() called on a watch started or stopped before.", location};
    }
    notifier_ = std::make_unique<detail::notifier>(options_.notify, roots_);
    started_ = true;
    running_ = true;
    first_ = first;
    listing_ = std::move(baseline);
  }

  try
  {
    start_pass(nullptr);
  }
  catch(...)
  {
    idle();
    throw;
  }

  if(notifier_->active() ||
     options_.poll_interval > std::chrono::milliseconds::zero() ||
     options_.recheck_interval > std::chrono::milliseconds::zero())
  {
    monitor_ = std::jthread{[this](const std::stop_token& token) -> void { run_monitor(token); }};
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::check_started(const std::source_location location) const -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(!started_)
  {
    throw exception<void>{"arude: fs::watch: rescan() called before start().", location};
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::request_full(const bool follow) -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    if(stopped_.load())
    {
      return;
    }
    if(running_)
    {
      again_ = again_ || follow;
      return;
    }
    running_ = true;
  }

  try
  {
    start_pass(nullptr);
  }
  catch(...)
  {
    idle();
    throw;
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::request_partial(detail::requests_t requests) -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    if(stopped_.load())
    {
      return;
    }
    if(running_)
    {
      for(auto& [path, deep] : requests)
      {
        auto [known, inserted] = requested_.try_emplace(path, deep);
        known->second = known->second || deep;
      }
      return;
    }
    running_ = true;
  }

  try
  {
    start_pass(&requests);
  }
  catch(...)
  {
    idle();
    throw;
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::start_pass(const detail::requests_t* const requests) -> void
{
  // Only the scan in progress writes listing_, and none is, so it can be
  // read without the lock.
  if(requests != nullptr)
  {
    pass_ = std::make_unique<detail::scan_pass>(roots_, listing_, *requests, notifier_.get());
  }
  else
  {
    pass_ = std::make_unique<detail::scan_pass>(roots_, listing_, notifier_.get());
    notifier_->renew();
  }

  pass_->add_pending();
  try
  {
    this->queue([this] -> void { run_pass(); }, options_.priority);
  }
  catch(...)
  {
    std::ignore = pass_->finish_one();
    throw;
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::run_pass() noexcept -> void
{
  // This task counts as a directory still to be read until the end, so the
  // scan cannot complete while its first directories are still being queued.
  try
  {
    if(!stopped_.load())
    {
      for(const auto& task : pass_->tasks())
      {
        try
        {
          queue_task(task);
        }
        catch(...)
        {
          read_here(task);
        }
      }
    }
  }
  catch(...)
  {
    detail::report_watch_error(roots_, std::current_exception());
  }

  if(pass_->finish_one())
  {
    complete_pass();
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::queue_task(const detail::scan_task& task) -> void
{
  pass_->add_pending();
  try
  {
    this->queue([this, task] -> void { scan_directory(task); }, options_.priority);
  }
  catch(...)
  {
    // Never the last, since the task queuing this one is still running.
    std::ignore = pass_->finish_one();
    throw;
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::read_here(const detail::scan_task& task) noexcept -> void
{
  try
  {
    pass_->read_tree(task);
  }
  catch(...)
  {
    detail::report_watch_error(roots_, std::current_exception());
    try
    {
      // Abandoned, so what the last scan found there is kept.
      pass_->fail(task, std::make_error_code(std::errc::operation_canceled));
    }
    catch(...) // NOLINT(bugprone-empty-catch): already reported; the directory is then reported removed.
    {
    }
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::scan_directory(const detail::scan_task& task) noexcept -> void
{
  if(!stopped_.load())
  {
    try
    {
      for(const auto& next : pass_->read(task))
      {
        try
        {
          queue_task(next);
        }
        catch(...)
        {
          // Nowhere to queue it, so it is read here instead.
          read_here(next);
        }
      }
    }
    catch(...)
    {
      detail::report_watch_error(roots_, std::current_exception());
      try
      {
        // Abandoned, so what the last scan found there is kept.
        pass_->fail(task, std::make_error_code(std::errc::operation_canceled));
      }
      catch(...) // NOLINT(bugprone-empty-catch): already reported; the directory is then reported removed.
      {
      }
    }
  }

  if(pass_->finish_one())
  {
    complete_pass();
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::announce_pass() noexcept -> void
{
  try
  {
    // Only the scan in progress writes listing_ and first_, and this is the
    // end of it, so they can be read without the lock.
    auto result = pass_->finish();
    auto changes = std::vector<change>{};
    if(first_)
    {
      changes = list_existing(result.after);
    }
    else
    {
      changes = result.full ? diff(listing_, result.after) : diff(result.before, result.after);
    }

    const auto first = first_;
    {
      const auto lock = std::scoped_lock{mutex_};
      if(result.full)
      {
        listing_ = std::move(result.after);
      }
      else
      {
        for(const auto& [path, state] : result.before)
        {
          listing_.erase(path);
        }
        for(const auto& [path, state] : result.after)
        {
          listing_.insert_or_assign(path, state);
        }
      }
      first_ = false;
    }

    // A directory moved out of the trees keeps its notifications, under the
    // path it had, until it is forgotten.
    for(const auto& item : changes)
    {
      if(item.kind == change_kind::removed && item.state.type == entry_type::directory)
      {
        notifier_->forget(item.path);
      }
    }

    for(const auto& error : result.errors)
    {
      sigs().on_scan_error(error);
    }
    if(first || !changes.empty())
    {
      sigs().on_changes(changes);
    }
    sigs().on_scanned();
  }
  catch(...)
  {
    detail::report_watch_error(roots_, std::current_exception());
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::complete_pass() noexcept -> void
{
  if(!stopped_.load())
  {
    announce_pass();
  }

  auto full = false;
  auto requests = detail::requests_t{};
  {
    const auto lock = std::scoped_lock{mutex_};
    if(!stopped_.load())
    {
      full = again_;
      if(!full)
      {
        requests = std::move(requested_);
      }
    }
    requested_.clear();
    again_ = false;
    running_ = full || !requests.empty();
  }

  if(full || !requests.empty())
  {
    try
    {
      start_pass(full ? nullptr : &requests);
    }
    catch(...)
    {
      detail::report_watch_error(roots_, std::current_exception());
      idle();
    }
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::idle() -> void
{
  const auto lock = std::scoped_lock{mutex_};
  running_ = false;
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::run_monitor(const std::stop_token& token) -> void
{
  const auto wake = std::stop_callback{token, [this] -> void { notifier_->wake(); }};

  auto state = detail::monitor_state{.last_full = clock_t::now()};
  while(!token.stop_requested())
  {
    // Chosen afresh each time, since notifications can start or stop
    // covering everything with each full scan.
    const auto interval = notifier_->complete() ? options_.recheck_interval : options_.poll_interval;
    auto heard = notifier_->wait(detail::next_deadline(state, interval));
    if(token.stop_requested())
    {
      return;
    }

    const auto now = clock_t::now();
    detail::hear(state, std::move(heard), options_.settle, now);
    try
    {
      if(state.settle_at && now >= *state.settle_at)
      {
        request_heard(state);
      }
      if(interval > std::chrono::milliseconds::zero() && now >= state.last_full + interval)
      {
        state.last_full = now;
        request_full(false);
      }
    }
    catch(...)
    {
      detail::report_watch_error(roots_, std::current_exception());
    }
  }
}

///
///
template<exec::scheduler_source_c TSource>
auto watch<TSource>::request_heard(detail::monitor_state& state) -> void
{
  state.settle_at.reset();
  auto requests = std::exchange(state.pending, {});
  if(std::exchange(state.overflow, false))
  {
    // Notifications were lost, so only reading everything can tell.
    request_full(true);
  }
  else
  {
    request_partial(std::move(requests));
  }
}

} // namespace arude::fs
