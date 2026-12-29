# 测试用例设计与预期观测结果

## 时延模型

每个请求可独立指定三个服务的两类时延：

- `sleep_us_*`：`bthread_usleep` 阻塞等待，模拟 IO/锁/外部依赖等待。
  **不消耗 CPU**，On-CPU 火焰图看不到；表现为该服务 Span 变宽。
- `cpu_us_*`：`demo::BusyCpuWork` 真实哈希计算直到达到目标时长。
  **消耗 CPU**，On-CPU 火焰图中以业务函数热点出现。

响应中的 `cost_us_a/b/c` 为各级总耗时（含等待下游），因此：

```
A 自身耗时 = cost_a - cost_b
B 自身耗时 = cost_b - cost_c
C 自身耗时 = cost_c
客户端总时延 ≈ cost_a + 客户端↔A 网络往返 + 序列化开销
```

## 用例与预期

| # | 用例 | 参数 | 客户端预期 | DeepFlow 预期观测 |
|---|---|---|---|---|
| 1 | base_1kb | 1KB×300 @100qps | 亚毫秒~几 ms | 三级 Span 均窄；RED 基线 |
| 2 | mid_64kb | 64KB×200 @50qps | 略升 | 网络 Span 传输时间上升 |
| 3 | large_1mb | 1MB×100 @20qps | 明显上升 | 网络吞吐/传输时延显著上升，服务端处理占比相对下降 |
| 4 | slow_c_20ms | C sleep 20ms | ≈20ms+ | C 服务端 Span ≈20ms；A/B 自身耗时不变；C 的 On-CPU 无热点 |
| 5 | slow_b_10ms | B sleep 10ms | ≈10ms+ | B 自身耗时 ≈10ms（B Span 减去 C 部分） |
| 6 | cpu_c_10ms | C busy 10ms | ≈10ms+ | C 的 On-CPU 火焰图 `demo::BusyCpuWork` Self 占比最高 |
| 7 | cpu_b5_c5 | B/C 各 busy 5ms | ≈10ms+ | B、C 火焰图各出现 ≈5ms 当量热点 |
| 8 | mixed_tail | 随机 payload/sleep/busy ×400 | 长尾分布 | P99 远高于均值；SQL 捞 ≥P99 请求逐条追踪可解释每一笔慢因 |

## 验证方法

1. **客户端基准**：`results/summary.md` 给出各用例 avg/P50/P90/P99/max 与各级自身耗时，
   作为"真值"。
2. **DeepFlow 交叉验证**（部署后）：
   - 调用日志 `response_duration`（服务端视角）应与 `cost_us_*` 同量级；
   - 各端点 P99 SQL 结果应与客户端 P99 接近（客户端值额外含网络与序列化）；
   - 用例 4/5 与 6/7 的火焰图差异可直观区分"等待型慢"与"计算型慢"。