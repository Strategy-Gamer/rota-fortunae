#pragma once

#include <algorithm>
#include <thread>
#include <vector>

namespace rota::physical {

// Runs fn(begin, end) over [0, count) split into contiguous ranges across hardware threads. Each
// range writes only its own outputs, so the result is independent of scheduling.
template <typename Fn>
void parallel_ranges(int count, Fn&& fn, int min_per_thread = 64) {
    const int hw = static_cast<int>(std::max(1U, std::thread::hardware_concurrency()));
    const int threads = std::max(1, std::min(hw, count / std::max(1, min_per_thread)));
    if (threads <= 1) {
        fn(0, count);
        return;
    }
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    for (int t = 0; t < threads; ++t) {
        const int b = static_cast<int>(static_cast<long long>(count) * t / threads);
        const int e = static_cast<int>(static_cast<long long>(count) * (t + 1) / threads);
        pool.emplace_back([&fn, b, e] { fn(b, e); });
    }
    for (auto& th : pool) th.join();
}

// Row-parallel loop: fn(y) for every row.
template <typename Fn>
void parallel_rows(int rows, Fn&& fn) {
    parallel_ranges(rows, [&fn](int b, int e) {
        for (int y = b; y < e; ++y) fn(y);
    }, 8);
}

}
