///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A multi_thread signal under concurrent use. The assertions here are the
/// weak ones that hold whatever the interleaving; the real check is running
/// these under ThreadSanitizer and AddressSanitizer, which is what they are
/// written for.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/scoped_block.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <thread>
#include <vector>

namespace
{

using signal_t = arude::sigslot::sig<void(), arude::sigslot::discard, arude::sigslot::multi_thread>;

constexpr auto thread_count = 4;
constexpr auto iterations = 2000;

///
/// Runs body on thread_count threads at once and waits for all of them.
///
auto run_threads(const auto& body) -> void
{
  auto start = std::atomic<bool>{false};
  auto threads = std::vector<std::jthread>{};
  for(auto index = 0; index < thread_count; ++index)
  {
    threads.emplace_back(
      [&start, &body, index]() -> void
      {
        start.wait(false);
        body(index);
      });
  }
  start = true;
  start.notify_all();
}

} // namespace

TEST_CASE("sigslot threads emit while others connect, block and disconnect", "[sigslot][threads]")
{
  auto signal = signal_t{};
  auto calls = std::atomic<std::size_t>{0};

  run_threads(
    [&signal, &calls](int index) -> void
    {
      for(auto iteration = 0; iteration < iterations; ++iteration)
      {
        if(index % 2 == 0)
        {
          signal();
          continue;
        }
        auto connection = signal.connect([&calls] -> void { calls.fetch_add(1, std::memory_order_relaxed); });
        {
          const auto block = arude::sigslot::scoped_block{connection};
          signal();
        }
        connection.disconnect();
      }
    });

  CHECK(signal.empty());
}

TEST_CASE("sigslot threads see no call once disconnect and the emissions are done", "[sigslot][threads]")
{
  auto signal = signal_t{};
  auto calls = std::atomic<std::size_t>{0};
  auto connection = signal.connect([&calls] -> void { calls.fetch_add(1, std::memory_order_relaxed); });

  run_threads(
    [&signal, &connection](int index) -> void
    {
      for(auto iteration = 0; iteration < iterations; ++iteration)
      {
        if(index == 0 && iteration == iterations / 2)
        {
          connection.disconnect();
        }
        signal();
      }
    });

  const auto after = calls.load();
  signal();
  CHECK(calls.load() == after);
  CHECK_FALSE(connection.connected());
}

TEST_CASE("sigslot threads copy connections while the signal goes", "[sigslot][threads]")
{
  for(auto round = 0; round < 50; ++round)
  {
    auto signal = std::make_unique<signal_t>();
    auto connections = std::vector<arude::sigslot::connection>{};
    for(auto index = 0; index < thread_count; ++index)
    {
      connections.push_back(signal->connect([] -> void {}));
    }

    run_threads(
      [&signal, &connections](int index) -> void
      {
        if(index == 0)
        {
          signal.reset();
          return;
        }
        for(auto iteration = 0; iteration < iterations / 10; ++iteration)
        {
          auto copy = connections[static_cast<std::size_t>(index)];
          std::ignore = copy.connected();
          copy.block();
          copy.unblock();
        }
      });

    for(auto& connection : connections)
    {
      CHECK_FALSE(connection.disconnect());
    }
  }
}

TEST_CASE("sigslot threads emit while a tracked object goes", "[sigslot][threads]")
{
  for(auto round = 0; round < 50; ++round)
  {
    auto signal = signal_t{};
    auto tracked = std::make_shared<std::atomic<int>>(0);
    const auto connection = signal.connect([raw = tracked.get()] -> void { raw->fetch_add(1); }, tracked);

    run_threads(
      [&signal, &tracked](int index) -> void
      {
        if(index == 0)
        {
          tracked.reset();
          return;
        }
        for(auto iteration = 0; iteration < iterations / 10; ++iteration)
        {
          signal();
        }
      });

    signal();
    CHECK_FALSE(connection.connected());
  }
}

TEST_CASE("sigslot threads disconnect_all while others emit and connect", "[sigslot][threads]")
{
  auto signal = signal_t{};

  run_threads(
    [&signal](int index) -> void
    {
      for(auto iteration = 0; iteration < iterations; ++iteration)
      {
        switch(index)
        {
        case 0: signal.disconnect_all(); break;
        case 1: std::ignore = signal.connect([] -> void {}); break;
        default: signal(); break;
        }
      }
    });

  signal.disconnect_all();
  CHECK(signal.empty());
}
