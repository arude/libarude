///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::notifier on Linux, with inotify. One inotify instance
/// per watch, one inotify watch per directory, and an eventfd to wake the
/// thread waiting on both.
///

#if (defined __linux__)

  #include "arude/fs/detail/notifier.hpp"
  #include "arude/fs/scan_root.hpp"
  #include "arude/log.hpp"
  #include "arude/pimpl_owner.hpp"

  #include <sys/eventfd.h>
  #include <sys/inotify.h>
  #include <sys/poll.h>
  #include <unistd.h>

  #include <algorithm>
  #include <array>
  #include <atomic>
  #include <cerrno>
  #include <chrono>
  #include <cstddef>
  #include <cstdint>
  #include <cstring>
  #include <filesystem>
  #include <limits>
  #include <map>
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <span>
  #include <system_error>
  #include <tuple>

namespace arude::fs::detail
{

namespace
{

///
/// What each directory is watched for: anything that changes its entries or
/// what a scan records about them. Never followed through a link, and an
/// entry unlinked while still open is not reported on any further.
///
inline constexpr auto watch_mask = std::uint32_t{
  IN_CREATE |
  IN_DELETE |
  IN_MODIFY |
  IN_ATTRIB |
  IN_MOVED_FROM |
  IN_MOVED_TO |
  IN_DELETE_SELF |
  IN_MOVE_SELF |
  IN_ONLYDIR |
  IN_DONT_FOLLOW |
  IN_EXCL_UNLINK};

///
/// The error the last failed call left.
/// \return It, as an error code.
///
auto last_error() -> std::error_code
{
  return {errno, std::system_category()};
}

///
/// Whether a failure to watch a directory is one a scan reports anyway, or
/// one that does not matter: it is gone, or not readable at all.
/// \param error The failure.
/// \return True if so.
///
auto is_expected(const std::error_code& error) -> bool
{
  return error == std::errc::no_such_file_or_directory ||
         error == std::errc::not_a_directory ||
         error == std::errc::permission_denied;
}

} // namespace

///
/// The inotify instance, the eventfd, and which directory each inotify watch
/// is on.
///
class notifier::impl_t final
{
public:
  ///
  /// Ctor.
  /// \param enabled Whether to set up inotify at all.
  /// \throws std::system_error If the eventfd cannot be created.
  ///
  explicit impl_t(bool enabled);

  ///
  /// Dtor, which closes both descriptors.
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
  /// \see notifier::complete()
  ///
  [[nodiscard]] auto complete() const -> bool;

  ///
  /// \see notifier::add()
  ///
  auto add(const std::filesystem::path& directory) -> void;

  ///
  /// \see notifier::forget()
  ///
  auto forget(const std::filesystem::path& directory) -> void;

  ///
  /// \see notifier::renew()
  ///
  auto renew() -> void;

  ///
  /// \see notifier::wait()
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::steady_clock::time_point> deadline) -> notification;

  ///
  /// \see notifier::wake()
  ///
  auto wake() const -> void;

private:
  ///
  /// Reads every event queued, without blocking.
  /// \param result Where to record what they say.
  ///
  auto drain(notification& result) -> void;

  ///
  /// Records what one event says.
  /// \param event The event.
  /// \param result Where to record it.
  ///
  auto handle(const inotify_event& event, notification& result) -> void;

  int wake_ = -1;
  int inotify_ = -1;
  std::atomic<bool> failed_ = false;

  std::mutex mutex_;
  std::map<int, std::filesystem::path> paths_;
  std::map<std::filesystem::path, int> descriptors_;
};

///
///
notifier::impl_t::impl_t(const bool enabled)
  : wake_{::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)}
{
  if(wake_ < 0)
  {
    throw std::system_error{last_error(), "arude: fs::watch: eventfd() failed"};
  }
  if(enabled)
  {
    inotify_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if(inotify_ < 0)
    {
      ARUDE_LOGW("arude.fs", "No change notifications, so the watch only scans: {}", last_error().message());
    }
  }
}

///
///
notifier::impl_t::~impl_t() noexcept
{
  if(inotify_ >= 0)
  {
    ::close(inotify_);
  }
  ::close(wake_);
}

///
///
auto notifier::impl_t::active() const -> bool
{
  return inotify_ >= 0;
}

///
///
auto notifier::impl_t::complete() const -> bool
{
  return active() && !failed_.load();
}

///
///
auto notifier::impl_t::add(const std::filesystem::path& directory) -> void
{
  if(!active())
  {
    return;
  }

  // Watching an inode already watched returns the descriptor it already has,
  // which is how a directory that was moved comes to be known by its new path.
  const auto descriptor = ::inotify_add_watch(inotify_, directory.c_str(), watch_mask);
  if(descriptor < 0)
  {
    const auto error = last_error();
    if(!is_expected(error) && !failed_.exchange(true))
    {
      ARUDE_LOGW(
        "arude.fs",
        "'{}' cannot be watched, so the watch scans at intervals until a full scan watches everything: {}",
        directory.string(),
        error.message());
    }
    return;
  }

  const auto lock = std::scoped_lock{mutex_};
  const auto [known, inserted] = paths_.try_emplace(descriptor, directory);
  if(!inserted && known->second != directory)
  {
    if(const auto old = descriptors_.find(known->second); old != descriptors_.end() && old->second == descriptor)
    {
      descriptors_.erase(old);
    }
    known->second = directory;
  }
  descriptors_.insert_or_assign(directory, descriptor);
}

///
///
auto notifier::impl_t::forget(const std::filesystem::path& directory) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  const auto known = descriptors_.find(directory);
  if(known == descriptors_.end())
  {
    return;
  }
  // Fails harmlessly for a directory deleted meanwhile, whose watch the
  // kernel has removed already.
  ::inotify_rm_watch(inotify_, known->second);
  paths_.erase(known->second);
  descriptors_.erase(known);
}

///
///
auto notifier::impl_t::renew() -> void
{
  failed_.store(false);
}

///
///
auto notifier::impl_t::wait(const std::optional<std::chrono::steady_clock::time_point> deadline) -> notification
{
  auto result = notification{};
  while(true)
  {
    auto timeout = -1;
    if(deadline)
    {
      const auto left = std::chrono::ceil<std::chrono::milliseconds>(*deadline - std::chrono::steady_clock::now());
      timeout =
        static_cast<int>(std::clamp<std::chrono::milliseconds::rep>(left.count(), 0, std::numeric_limits<int>::max()));
    }

    // A negative descriptor is skipped, so an inactive notifier waits for the
    // wake alone.
    auto descriptors = std::array<pollfd, 2>{
      pollfd{   .fd = wake_, .events = POLLIN, .revents = 0},
      pollfd{.fd = inotify_, .events = POLLIN, .revents = 0},
    };
    const auto ready = ::poll(descriptors.data(), descriptors.size(), timeout);
    if(ready < 0 && errno == EINTR)
    {
      continue;
    }
    if(ready <= 0 || (static_cast<unsigned int>(descriptors[0].revents) & POLLIN) != 0)
    {
      // The deadline, a wake, which is never read so that it stays readable,
      // or a failure there is nothing to do about but return.
      return result;
    }

    drain(result);
    if(result.overflow || !result.directories.empty())
    {
      return result;
    }
  }
}

///
///
auto notifier::impl_t::wake() const -> void
{
  static constexpr auto one = std::uint64_t{1};
  std::ignore = ::write(wake_, &one, sizeof(one));
}

///
///
auto notifier::impl_t::drain(notification& result) -> void
{
  // Room for many events at once, aligned as the kernel writes them.
  static constexpr auto buffer_bytes = std::size_t{64} * 1024;
  alignas(inotify_event) auto buffer = std::array<char, buffer_bytes>{};
  while(true)
  {
    const auto length = ::read(inotify_, buffer.data(), buffer.size());
    if(length <= 0)
    {
      // Nothing more queued, or nothing more readable; either way, done.
      return;
    }

    auto offset = std::size_t{0};
    while(offset + sizeof(inotify_event) <= static_cast<std::size_t>(length))
    {
      // Copied out rather than cast, since the name that follows each event
      // makes the next one's offset arbitrary.
      auto event = inotify_event{};
      std::memcpy(&event, &buffer.at(offset), sizeof(event));
      handle(event, result);
      offset += sizeof(event) + event.len;
    }
  }
}

///
///
auto notifier::impl_t::handle(const inotify_event& event, notification& result) -> void
{
  if((event.mask & IN_Q_OVERFLOW) != 0)
  {
    result.overflow = true;
    return;
  }

  const auto lock = std::scoped_lock{mutex_};
  const auto known = paths_.find(event.wd);
  if(known == paths_.end())
  {
    return;
  }

  if((event.mask & IN_IGNORED) != 0)
  {
    // The watch is gone: its directory was deleted, its filesystem
    // unmounted, or forget() removed it.
    if(const auto path = descriptors_.find(known->second); path != descriptors_.end() && path->second == event.wd)
    {
      descriptors_.erase(path);
    }
    paths_.erase(known);
    return;
  }

  // Whether an entry in it changed or the directory itself was deleted or
  // moved, it is the directory that has to be looked at again.
  if(result.directories.empty() || result.directories.back() != known->second)
  {
    result.directories.push_back(known->second);
  }
}

///
///
notifier::notifier(const bool enabled, [[maybe_unused]] const std::span<const scan_root> roots)
  : pimpl_owner{std::make_unique<impl_t>(enabled)}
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
  return impl().complete();
}

///
///
auto notifier::add(const std::filesystem::path& directory) -> void
{
  impl().add(directory);
}

///
///
auto notifier::forget(const std::filesystem::path& directory) -> void
{
  impl().forget(directory);
}

///
///
auto notifier::renew() -> void
{
  impl().renew();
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

#endif // #if (defined __linux__)
