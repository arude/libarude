///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::notifier on macOS, with FSEvents, as git's fsmonitor
/// uses it: one stream over every root's base, delivering on a dispatch queue
/// of its own, which hands what it is told to the thread waiting.
///

#if (defined __APPLE__)

  #include "arude/fs/detail/notifier.hpp"
  #include "arude/fs/scan_root.hpp"
  #include "arude/log.hpp"
  #include "arude/pimpl_owner.hpp"

  #include <CoreServices/CoreServices.h>
  #include <dispatch/dispatch.h>

  #include <chrono>
  #include <condition_variable>
  #include <cstddef>
  #include <filesystem>
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <span>
  #include <string>
  #include <string_view>
  #include <system_error>
  #include <tuple>
  #include <utility>
  #include <vector>

namespace arude::fs::detail
{

namespace
{

///
/// How long FSEvents gathers changes before delivering them, in seconds. The
/// first after a quiet spell is delivered at once regardless.
///
inline constexpr auto latency = CFTimeInterval{0.05};

///
/// What FSEvents says when it could not keep up, so that only a full scan
/// can tell what changed.
///
inline constexpr auto lost_flags = FSEventStreamEventFlags{
  kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped | kFSEventStreamEventFlagKernelDropped};

///
/// Receives events from FSEvents, on the stream's dispatch queue.
/// \param stream The stream.
/// \param info The notifier's implementation.
/// \param count How many events there are.
/// \param paths Their paths, as C strings.
/// \param flags Their flags.
/// \param ids Their ids.
///
auto on_events(
  ConstFSEventStreamRef stream,
  void* info,
  std::size_t count,
  void* paths,
  const FSEventStreamEventFlags flags[],
  const FSEventStreamEventId ids[]) -> void;

} // namespace

///
/// The stream, its queue, and what it delivered that wait() has not handed
/// over yet.
///
class notifier::impl_t final
{
public:
  ///
  /// Ctor, which starts the stream.
  /// \param enabled Whether to watch at all.
  /// \param roots What to watch.
  ///
  impl_t(bool enabled, std::span<const scan_root> roots);

  ///
  /// Dtor, which stops the stream and waits for any delivery in progress.
  ///
  ~impl_t() noexcept;

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

  ///
  /// \see notifier::active()
  ///
  [[nodiscard]] auto active() const -> bool;

  ///
  /// \see notifier::wait()
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::steady_clock::time_point> deadline) -> notification;

  ///
  /// \see notifier::wake()
  ///
  auto wake() -> void;

  ///
  /// Records events FSEvents delivered.
  /// \param count How many there are.
  /// \param paths Their paths.
  /// \param flags Their flags.
  ///
  auto receive(std::size_t count, const char* const* paths, const FSEventStreamEventFlags* flags) -> void;

private:
  ///
  /// A path FSEvents reported, as the watch spells it.
  ///
  /// FSEvents reports paths with every symbolic link resolved, so that a
  /// root beneath /var, say, is reported beneath /private/var. Each root's
  /// base is resolved once, and what is reported beneath it is put back
  /// beneath the base as given.
  ///
  /// \param reported The path.
  /// \return It beneath its root's base; nothing if it lies beneath none.
  ///
  [[nodiscard]] auto to_watched(std::string_view reported) const -> std::optional<std::filesystem::path>;

  std::vector<std::pair<std::string, std::filesystem::path>> resolved_;
  FSEventStreamRef stream_ = nullptr;
  dispatch_queue_t queue_ = nullptr;

  std::mutex mutex_;
  std::condition_variable delivered_;
  notification pending_;
  bool awake_ = false;
};

namespace
{

///
///
auto on_events(
  [[maybe_unused]] ConstFSEventStreamRef stream,
  void* info,
  const std::size_t count,
  void* paths,
  const FSEventStreamEventFlags flags[],
  [[maybe_unused]] const FSEventStreamEventId ids[]) -> void
{
  // Without kFSEventStreamCreateFlagUseCFTypes, the paths are C strings.
  static_cast<notifier::impl_t*>(info)->receive(count, static_cast<const char* const*>(paths), flags);
}

} // namespace

///
///
notifier::impl_t::impl_t(const bool enabled, const std::span<const scan_root> roots)
{
  if(!enabled || roots.empty())
  {
    return;
  }

  auto* const paths = ::CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
  for(const auto& root : roots)
  {
    auto error = std::error_code{};
    auto resolved = std::filesystem::canonical(root.base(), error);
    if(error)
    {
      resolved = root.base();
    }
    auto* const path = ::CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, resolved.c_str());
    ::CFArrayAppendValue(paths, path);
    ::CFRelease(path);
    resolved_.emplace_back(resolved.string(), root.base());
  }

  auto context = FSEventStreamContext{
    .version = 0,
    .info = this,
    .retain = nullptr,
    .release = nullptr,
    .copyDescription = nullptr,
  };
  stream_ = ::FSEventStreamCreate(
    kCFAllocatorDefault,
    &on_events,
    &context,
    paths,
    kFSEventStreamEventIdSinceNow,
    latency,
    kFSEventStreamCreateFlagNoDefer | kFSEventStreamCreateFlagWatchRoot);
  ::CFRelease(paths);
  if(stream_ == nullptr)
  {
    ARUDE_LOGW("arude.fs", "No change notifications, so the watch only scans: FSEventStreamCreate() failed.");
    return;
  }

  queue_ = ::dispatch_queue_create("arude.fs.watch", DISPATCH_QUEUE_SERIAL);
  ::FSEventStreamSetDispatchQueue(stream_, queue_);
  if(::FSEventStreamStart(stream_) == 0)
  {
    ARUDE_LOGW("arude.fs", "No change notifications, so the watch only scans: FSEventStreamStart() failed.");
    ::FSEventStreamInvalidate(stream_);
    ::FSEventStreamRelease(stream_);
    stream_ = nullptr;
  }
}

///
///
notifier::impl_t::~impl_t() noexcept
{
  if(stream_ != nullptr)
  {
    ::FSEventStreamStop(stream_);
    ::FSEventStreamInvalidate(stream_);
    ::FSEventStreamRelease(stream_);
  }
  if(queue_ != nullptr)
  {
    // A delivery already under way on the queue finishes before this does,
    // since it still uses this object.
    ::dispatch_sync_f(queue_, nullptr, []([[maybe_unused]] void* unused) -> void {});
    ::dispatch_release(queue_);
  }
}

///
///
auto notifier::impl_t::active() const -> bool
{
  return stream_ != nullptr;
}

///
///
auto notifier::impl_t::wait(const std::optional<std::chrono::steady_clock::time_point> deadline) -> notification
{
  auto lock = std::unique_lock{mutex_};
  const auto ready = [this] -> bool { return awake_ || pending_.overflow || !pending_.directories.empty(); };
  if(deadline)
  {
    std::ignore = delivered_.wait_until(lock, *deadline, ready);
  }
  else
  {
    delivered_.wait(lock, ready);
  }
  if(awake_)
  {
    return {};
  }
  return std::exchange(pending_, {});
}

///
///
auto notifier::impl_t::wake() -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    awake_ = true;
  }
  delivered_.notify_all();
}

///
///
auto notifier::impl_t::receive(
  const std::size_t count, const char* const* const paths, const FSEventStreamEventFlags* const flags) -> void
{
  auto heard = notification{};
  // NOLINTBEGIN(cppcoreguidelines-pro-bounds-pointer-arithmetic): FSEvents hands over C arrays of count elements.
  for(auto index = std::size_t{0}; index < count; ++index)
  {
    if((flags[index] & lost_flags) != 0)
    {
      heard.overflow = true;
    }
    if(auto path = to_watched(paths[index]))
    {
      heard.directories.push_back(std::move(*path));
    }
  }
  // NOLINTEND(cppcoreguidelines-pro-bounds-pointer-arithmetic)

  {
    const auto lock = std::scoped_lock{mutex_};
    pending_.overflow = pending_.overflow || heard.overflow;
    for(auto& path : heard.directories)
    {
      pending_.directories.push_back(std::move(path));
    }
  }
  delivered_.notify_all();
}

///
///
auto notifier::impl_t::to_watched(std::string_view reported) const -> std::optional<std::filesystem::path>
{
  // A directory is reported with a trailing separator.
  while(reported.size() > 1 && reported.back() == '/')
  {
    reported.remove_suffix(1);
  }

  // The innermost root, where one lies in a part another excludes.
  auto best = static_cast<const std::pair<std::string, std::filesystem::path>*>(nullptr);
  auto relative = std::string_view{};
  for(const auto& candidate : resolved_)
  {
    const auto& resolved = candidate.first;
    const auto prefix = resolved == "/" ? std::string_view{} : std::string_view{resolved};
    const auto within =
      reported == resolved ||
      (reported.starts_with(prefix) && reported.size() > prefix.size() && reported[prefix.size()] == '/');
    if(within && (best == nullptr || resolved.size() > best->first.size()))
    {
      best = &candidate;
      relative = reported == resolved ? std::string_view{} : reported.substr(prefix.size() + 1);
    }
  }
  if(best == nullptr)
  {
    return std::nullopt;
  }
  return relative.empty() ? best->second : best->second / std::filesystem::path{relative};
}

///
///
notifier::notifier(const bool enabled, const std::span<const scan_root> roots)
  : pimpl_owner{std::make_unique<impl_t>(enabled, roots)}
{
}

///
///
notifier::~notifier() noexcept = default;

///
///
auto notifier::active() const -> bool
{
  return impl().active();
}

///
///
auto notifier::complete() const -> bool
{
  return impl().active();
}

///
///
auto notifier::add([[maybe_unused]] const std::filesystem::path& directory) -> void
{
}

///
///
auto notifier::forget([[maybe_unused]] const std::filesystem::path& directory) -> void
{
}

///
///
auto notifier::renew() -> void
{
}

///
///
auto notifier::wait(const std::optional<std::chrono::steady_clock::time_point> deadline) -> notification
{
  return impl().wait(deadline);
}

///
///
auto notifier::wake() -> void
{
  impl().wake();
}

} // namespace arude::fs::detail

#endif // #if (defined __APPLE__)
