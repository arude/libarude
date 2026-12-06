///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::notifier where there are no notifications to use:
/// always inactive, so it only waits. notifier_inotify.cpp, notifier_fsevents.cpp
/// and notifier_windows.cpp have Linux, macOS and Windows.
///

#if !(defined __linux__) && !(defined __APPLE__) && !(defined _WIN32)

  #include "arude/fs/detail/notifier.hpp"
  #include "arude/fs/scan_root.hpp"
  #include "arude/pimpl_owner.hpp"

  #include <chrono>
  #include <condition_variable>
  #include <filesystem>
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <span>
  #include <tuple>

namespace arude::fs::detail
{

///
/// What wait() waits on.
///
class notifier::impl_t final
{
public:
  ///
  /// \see notifier::wait()
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::steady_clock::time_point> deadline) -> notification;

  ///
  /// \see notifier::wake()
  ///
  auto wake() -> void;

private:
  std::mutex mutex_;
  std::condition_variable woken_;
  bool awake_ = false;
};

///
///
auto notifier::impl_t::wait(const std::optional<std::chrono::steady_clock::time_point> deadline) -> notification
{
  auto lock = std::unique_lock{mutex_};
  const auto is_awake = [this] -> bool { return awake_; };
  if(deadline)
  {
    std::ignore = woken_.wait_until(lock, *deadline, is_awake);
  }
  else
  {
    woken_.wait(lock, is_awake);
  }
  return {};
}

///
///
auto notifier::impl_t::wake() -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    awake_ = true;
  }
  woken_.notify_all();
}

///
///
notifier::notifier([[maybe_unused]] const bool enabled, [[maybe_unused]] const std::span<const scan_root> roots)
  : pimpl_owner{std::make_unique<impl_t>()}
{
}

///
///
notifier::~notifier() noexcept = default;

///
///
auto notifier::active() const -> bool
{
  return false;
}

///
///
auto notifier::complete() const -> bool
{
  return false;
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

#endif // #if !(defined __linux__) && !(defined __APPLE__) && !(defined _WIN32) && !(defined __APPLE__) && !(defined
       // _WIN32)
