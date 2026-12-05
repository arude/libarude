///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What the thread policy costs: emitting to a number of slots, and connecting
/// and disconnecting one, under single_thread and multi_thread.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

namespace
{

///
///
template<typename Policy>
auto bench_sigslot_emit(benchmark::State& state) -> void
{
  auto signal = arude::sigslot::sig<void(std::int64_t), arude::sigslot::discard, Policy>{};
  auto sink = std::int64_t{0};
  auto connections = std::vector<arude::sigslot::connection>{};
  for(auto index = std::int64_t{0}; index < state.range(0); ++index)
  {
    connections.push_back(signal.connect([&sink](std::int64_t value) -> void { sink += value; }));
  }

  for([[maybe_unused]] const auto _ : state)
  {
    signal(1);
    benchmark::DoNotOptimize(sink);
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

BENCHMARK(bench_sigslot_emit<arude::sigslot::single_thread>)->Arg(0)->Arg(1)->Arg(8)->Arg(64);
BENCHMARK(bench_sigslot_emit<arude::sigslot::multi_thread>)->Arg(0)->Arg(1)->Arg(8)->Arg(64);

///
///
template<typename Policy>
auto bench_sigslot_emit_collect(benchmark::State& state) -> void
{
  auto signal = arude::sigslot::sig<std::int64_t(std::int64_t), arude::sigslot::to_vector, Policy>{};
  auto connections = std::vector<arude::sigslot::connection>{};
  for(auto index = std::int64_t{0}; index < state.range(0); ++index)
  {
    connections.push_back(signal.connect([](std::int64_t value) -> std::int64_t { return value; }));
  }

  for([[maybe_unused]] const auto _ : state)
  {
    benchmark::DoNotOptimize(signal(1));
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

BENCHMARK(bench_sigslot_emit_collect<arude::sigslot::single_thread>)->Arg(8);
BENCHMARK(bench_sigslot_emit_collect<arude::sigslot::multi_thread>)->Arg(8);

///
///
template<typename Policy>
auto bench_sigslot_connect_disconnect(benchmark::State& state) -> void
{
  const auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, Policy>{};
  auto connections = std::vector<arude::sigslot::connection>{};
  for(auto index = std::int64_t{0}; index < state.range(0); ++index)
  {
    connections.push_back(signal.connect([] -> void {}));
  }

  for([[maybe_unused]] const auto _ : state)
  {
    const auto connection = signal.connect([] -> void {});
    connection.disconnect();
  }
}

BENCHMARK(bench_sigslot_connect_disconnect<arude::sigslot::single_thread>)->Arg(0)->Arg(64);
BENCHMARK(bench_sigslot_connect_disconnect<arude::sigslot::multi_thread>)->Arg(0)->Arg(64);

} // namespace
