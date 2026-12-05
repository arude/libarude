///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::notifier on Windows, with ReadDirectoryChangesW, as
/// git's fsmonitor uses it: one directory handle per root, watching all of
/// the tree beneath it, read with overlapped I/O, and an event to wake the
/// thread waiting on them.
///

#if (defined _WIN32)

  #include "arude/fs/detail/notifier.hpp"
  #include "arude/fs/scan_root.hpp"
  #include "arude/log.hpp"
  #include "arude/pimpl_owner.hpp"

  // Keeps <windows.h> from defining min and max as macros, and from bringing
  // in the parts of the API that are not used here.
  #define NOMINMAX
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>

  #include <algorithm>
  #include <atomic>
  #include <chrono>
  #include <cstddef>
  #include <filesystem>
  #include <memory>
  #include <optional>
  #include <span>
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
/// What each tree is watched for: anything that changes its entries or what
/// a scan records about them.
///
inline constexpr auto change_filter = DWORD{
  FILE_NOTIFY_CHANGE_FILE_NAME |
  FILE_NOTIFY_CHANGE_DIR_NAME |
  FILE_NOTIFY_CHANGE_SIZE |
  FILE_NOTIFY_CHANGE_LAST_WRITE |
  FILE_NOTIFY_CHANGE_CREATION};

///
/// The size of each tree's buffer: 64 KiB, the most ReadDirectoryChangesW
/// takes for a directory on a network share.
///
inline constexpr auto buffer_bytes = std::size_t{64} * 1024;

///
/// The error the last failed call left.
/// \return It, as an error code.
///
auto last_error() -> std::error_code
{
  return {static_cast<int>(::GetLastError()), std::system_category()};
}

///
/// One root's tree, watched with an overlapped ReadDirectoryChangesW that is
/// issued again each time it completes.
///
class tree_watch final
{
public:
  ///
  /// Ctor, which opens the base and issues the first read. Check valid()
  /// afterwards.
  /// \param base The root's base.
  ///
  explicit tree_watch(std::filesystem::path base);

  ///
  /// Dtor, which cancels the read in flight and waits for it, so that the
  /// system no longer writes to the buffer, before closing the handles.
  ///
  ~tree_watch() noexcept;

  tree_watch(const tree_watch&) = delete;
  tree_watch(tree_watch&&) = delete;
  auto operator=(const tree_watch&) -> tree_watch& = delete;
  auto operator=(tree_watch&&) -> tree_watch& = delete;

  ///
  /// Whether a read is in flight, which is to say whether the tree is
  /// watched.
  /// \return True if it is.
  ///
  [[nodiscard]] auto valid() const -> bool;

  ///
  /// The event the read in flight signals when it completes.
  /// \return It.
  ///
  [[nodiscard]] auto event() const -> HANDLE;

  ///
  /// Whether the read in flight has completed.
  /// \return True if it has.
  ///
  [[nodiscard]] auto completed() const -> bool;

  ///
  /// Records what a completed read says, and issues the next.
  /// \param result Where to record it.
  /// \return Whether the next read could be issued.
  ///
  auto collect(notification& result) -> bool;

  ///
  /// The root's base.
  /// \return It.
  ///
  [[nodiscard]] auto base() const -> const std::filesystem::path&;

private:
  ///
  /// Issues a read.
  /// \return Whether it could be.
  ///
  auto issue() -> bool;

  std::filesystem::path base_;
  HANDLE directory_ = INVALID_HANDLE_VALUE;
  HANDLE event_ = nullptr;
  OVERLAPPED overlapped_ = {};
  std::vector<DWORD> buffer_; // DWORD-aligned, as ReadDirectoryChangesW requires.
  bool pending_ = false;
};

///
///
tree_watch::tree_watch(std::filesystem::path base)
  : base_{std::move(base)}
  , buffer_(buffer_bytes / sizeof(DWORD))
{
  // Every sharing mode, so that watching never stands in the way of whatever
  // is changing the tree, the base's own removal included.
  directory_ = ::CreateFileW(
    base_.c_str(),
    FILE_LIST_DIRECTORY,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr,
    OPEN_EXISTING,
    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
    nullptr);
  if(directory_ == INVALID_HANDLE_VALUE)
  {
    return;
  }
  event_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if(event_ == nullptr)
  {
    return;
  }
  overlapped_.hEvent = event_;
  std::ignore = issue();
}

///
///
tree_watch::~tree_watch() noexcept
{
  if(pending_)
  {
    ::CancelIoEx(directory_, &overlapped_);
    auto bytes = DWORD{0};
    ::GetOverlappedResult(directory_, &overlapped_, &bytes, TRUE);
  }
  if(event_ != nullptr)
  {
    ::CloseHandle(event_);
  }
  if(directory_ != INVALID_HANDLE_VALUE)
  {
    ::CloseHandle(directory_);
  }
}

///
///
auto tree_watch::valid() const -> bool
{
  return pending_;
}

///
///
auto tree_watch::event() const -> HANDLE
{
  return event_;
}

///
///
auto tree_watch::completed() const -> bool
{
  return pending_ && ::WaitForSingleObject(event_, 0) == WAIT_OBJECT_0;
}

///
///
auto tree_watch::collect(notification& result) -> bool
{
  auto bytes = DWORD{0};
  const auto succeeded = ::GetOverlappedResult(directory_, &overlapped_, &bytes, FALSE) != 0;
  pending_ = false;

  if(!succeeded)
  {
    // ERROR_NOTIFY_ENUM_DIR says changes were lost. Anything else, most often
    // the base itself being removed, is for a scan of the base to find out.
    if(::GetLastError() == ERROR_NOTIFY_ENUM_DIR)
    {
      result.overflow = true;
    }
    else
    {
      result.directories.push_back(base_);
    }
  }
  else if(bytes == 0)
  {
    // More changed than the buffer could hold.
    result.overflow = true;
  }
  else
  {
    // The system wrote FILE_NOTIFY_INFORMATION records into the buffer, each
    // at the offset the one before gives, so reading them through a pointer
    // of that type reads objects of that type.
    const auto* record = reinterpret_cast<const std::byte*>(buffer_.data());
    while(true)
    {
      const auto& info = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(record);
      const auto name =
        std::wstring_view{static_cast<const wchar_t*>(info.FileName), info.FileNameLength / sizeof(wchar_t)};
      auto directory = (base_ / std::filesystem::path{name}).parent_path();
      if(result.directories.empty() || result.directories.back() != directory)
      {
        result.directories.push_back(std::move(directory));
      }

      if(info.NextEntryOffset == 0)
      {
        break;
      }
      record += info.NextEntryOffset;
    }
  }

  return succeeded && issue();
}

///
///
auto tree_watch::base() const -> const std::filesystem::path&
{
  return base_;
}

///
///
auto tree_watch::issue() -> bool
{
  ::ResetEvent(event_);
  pending_ = ::ReadDirectoryChangesW(
               directory_,
               buffer_.data(),
               static_cast<DWORD>(buffer_.size() * sizeof(DWORD)),
               TRUE,
               change_filter,
               nullptr,
               &overlapped_,
               nullptr) != 0;
  return pending_;
}

} // namespace

///
/// The trees watched, and the event that wakes the thread waiting on them.
///
class notifier::impl_t final
{
public:
  ///
  /// Ctor.
  /// \param enabled Whether to watch at all.
  /// \param roots What to watch.
  /// \throws std::system_error If the wake event cannot be created.
  ///
  impl_t(bool enabled, std::span<const scan_root> roots);

  ///
  /// Dtor, which stops watching and closes the wake event.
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
  /// \see notifier::wait()
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::steady_clock::time_point> deadline) -> notification;

  ///
  /// \see notifier::wake()
  ///
  auto wake() const -> void;

private:
  HANDLE wake_ = nullptr;
  std::vector<std::unique_ptr<tree_watch>> trees_;
  std::atomic<bool> failed_ = false;
};

///
///
notifier::impl_t::impl_t(const bool enabled, const std::span<const scan_root> roots)
  : wake_{::CreateEventW(nullptr, TRUE, FALSE, nullptr)}
{
  if(wake_ == nullptr)
  {
    throw std::system_error{last_error(), "arude: fs::watch: CreateEventW() failed"};
  }
  if(!enabled)
  {
    return;
  }

  for(const auto& root : roots)
  {
    // WaitForMultipleObjects() takes so many handles, one of them the wake.
    if(trees_.size() + 1 >= MAXIMUM_WAIT_OBJECTS)
    {
      failed_.store(true);
      ARUDE_LOGW("arude.fs", "Too many roots to watch them all, so the watch scans at intervals.");
      break;
    }
    auto tree = std::make_unique<tree_watch>(root.base());
    if(!tree->valid())
    {
      failed_.store(true);
      ARUDE_LOGW(
        "arude.fs",
        "'{}' cannot be watched, so the watch scans at intervals: {}",
        root.base().string(),
        last_error().message());
      continue;
    }
    trees_.push_back(std::move(tree));
  }
}

///
///
notifier::impl_t::~impl_t() noexcept
{
  trees_.clear();
  ::CloseHandle(wake_);
}

///
///
auto notifier::impl_t::active() const -> bool
{
  return !trees_.empty();
}

///
///
auto notifier::impl_t::complete() const -> bool
{
  return active() && !failed_.load();
}

///
///
auto notifier::impl_t::wait(const std::optional<std::chrono::steady_clock::time_point> deadline) -> notification
{
  auto handles = std::vector<HANDLE>{wake_};
  for(const auto& tree : trees_)
  {
    if(tree->valid())
    {
      handles.push_back(tree->event());
    }
  }

  auto timeout = INFINITE;
  if(deadline)
  {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*deadline - std::chrono::steady_clock::now());
    timeout = static_cast<DWORD>(std::clamp<std::chrono::milliseconds::rep>(left.count(), 0, INFINITE - 1));
  }

  const auto signalled = ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, timeout);
  auto result = notification{};
  if(signalled == WAIT_TIMEOUT || signalled == WAIT_FAILED || signalled == WAIT_OBJECT_0)
  {
    // The deadline, a failure there is nothing to do about, or a wake, which
    // is never reset so that it keeps waking.
    return result;
  }

  // Every tree that has something, not only the first that was signalled, so
  // that a busy one cannot starve the rest.
  for(const auto& tree : trees_)
  {
    if(tree->completed() && !tree->collect(result) && !failed_.exchange(true))
    {
      ARUDE_LOGW(
        "arude.fs",
        "'{}' is no longer watched, so the watch scans at intervals: {}",
        tree->base().string(),
        last_error().message());
    }
  }
  return result;
}

///
///
auto notifier::impl_t::wake() const -> void
{
  ::SetEvent(wake_);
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
  return impl().complete();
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

#endif // #if (defined _WIN32)
