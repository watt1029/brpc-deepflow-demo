// 公共工具：CPU 忙工作与时间统计。
// BusyCpuWork 刻意做成 noinline 的真实计算（FNV-1a 哈希循环），
// 保证在 eBPF On-CPU 火焰图中以独立业务函数出现。
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <butil/time.h>

namespace demo {

__attribute__((noinline))
uint64_t BusyCpuWork(uint32_t target_us, const std::string& payload) {
  const int64_t start = butil::gettimeofday_us();
  uint64_t hash = 1469598103934665603ULL;
  uint64_t rounds = 0;
  if (payload.empty()) {
    while (butil::gettimeofday_us() - start < target_us) {
      for (int i = 0; i < 1000; ++i) { hash ^= rounds++; hash *= 1099511628211ULL; }
    }
  } else {
    while (butil::gettimeofday_us() - start < target_us) {
      for (char c : payload) { hash ^= static_cast<uint8_t>(c); hash *= 1099511628211ULL; }
      ++rounds;
    }
  }
  return hash ^ rounds;
}

inline uint64_t Checksum(const std::string& payload) {
  uint64_t hash = 1469598103934665603ULL;
  for (char c : payload) { hash ^= static_cast<uint8_t>(c); hash *= 1099511628211ULL; }
  return hash;
}

inline int64_t NowUs() { return butil::gettimeofday_us(); }

}  // namespace demo