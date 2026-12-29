# brpc-deepflow-demo

三个基于 **Apache bRPC**（baidu_std 协议）的微服务进程 **A → B → C**（非容器、直接进程运行），
配套可变请求长度 / 可变业务时延的压测用例，用于配合 **DeepFlow** 演练：

- 每个微服务的耗时分析（AutoMetrics / AutoTracing）
- P99 与最长慢请求定位（调用日志 + SQL API）
- 每个微服务内最耗时的函数（eBPF On-CPU Profiling）

## 架构

```
client ──baidu_std──▶ svc-a(:8010) ──▶ svc-b(:8011) ──▶ svc-c(:8012)
                        │                │                │
                        │  cpu_us_a      │  cpu_us_b      │  cpu_us_c   ← CPU 忙工作（On-CPU 可见）
                        │  sleep_us_a    │  sleep_us_b    │  sleep_us_c ← 阻塞等待（Off-CPU/追踪可见）
                        └────────── log_id 全链路透传（DeepFlow x_request_id）──────────┘
                                                          C: 计算 payload 校验和并回显
```

- 单个服务二进制 `svc`，`--role=a|b|c` 区分角色；请求可携带任意长度 payload，
  并分别指定三个服务的 **sleep 时延**（模拟 IO/锁等待，不耗 CPU）与 **CPU 忙工作时长**
  （真实 FNV 哈希计算，函数 `demo::BusyCpuWork` 会在 On-CPU 火焰图中出现）。
- 响应携带各级 `cost_us_*`（含等待下游的总耗时），自身耗时 = 本级 − 下一级，
  可与 DeepFlow 观测结果交叉验证。
- 编译自带 `-fno-omit-frame-pointer -g`，满足 DeepFlow eBPF 栈回溯前提。

## 快速开始（Ubuntu 22.04 验证）

```bash
./build.sh --with-deps        # 安装依赖 + 编译 brpc 1.11.0（首次约 5~15 分钟）+ 编译 demo
./scripts/start_services.sh   # 启动 C(:8012) → B(:8011) → A(:8010)
./scripts/run_cases.sh        # 运行 8 组用例，结果在 results/
./scripts/stop_services.sh
```

已有 brpc 时可 `./build.sh --brpc-root /path/to/brpc` 跳过 brpc 编译。

## 测试用例

| 用例 | payload | 业务时延 | 目的 |
|---|---|---|---|
| base_1kb | 1KB | 无 | 基线时延 |
| mid_64kb | 64KB | 无 | 中等包长影响 |
| large_1mb | 1MB | 无 | 大包序列化/传输开销 |
| slow_c_20ms | 1KB | C sleep 20ms | 等待型慢服务（On-CPU 无热点） |
| slow_b_10ms | 1KB | B sleep 10ms | 中间服务等待 |
| cpu_c_10ms | 4KB | C busy 10ms | CPU 热点在 C（火焰图 BusyCpuWork） |
| cpu_b5_c5 | 4KB | B/C 各 busy 5ms | 多级 CPU 热点 |
| mixed_tail | 1KB~256KB 随机 | C sleep 0~30ms + busy 0~10ms 随机 | 长尾 / P99 慢请求分析 |

结果输出：`results/<case>.csv`（逐请求时延与各级 cost）、`results/summary.jsonl`
（客户端 avg/p50/p90/p99/max）、`results/summary.md`（汇总表 + 各服务自身耗时）。
一次真实运行的结果见 [docs/sample-results/summary.md](docs/sample-results/summary.md)
（Ubuntu 22.04 / 4C8G，8 用例 1800 请求 0 错误）。

## DeepFlow 部署与分析

见 **[docs/deepflow-deployment.md](docs/deepflow-deployment.md)**：
前提条件 → Server 部署（K8s / All-in-One）→ legacy-host Agent → 开启 bRPC 解析 →
On-CPU Profiling 进程匹配 → 耗时 / P99 / 火焰图分析步骤与 SQL。

> 注意：DeepFlow ≥ v6.5 才支持 bRPC；v6.6 起需在 `l7-protocol-enabled` 中显式加入 `bRPC`。
> 文档基于官方资料整理，生成环境为受限沙箱（eBPF 被禁用），DeepFlow 部分未实测，
> demo 代码与用例已实际编译运行验证。

## 目录结构

```
proto/work.proto              # 请求/响应定义（payload + 各级 sleep/cpu 时延 + log_id）
src/server.cpp                # A/B/C 统一服务实现
src/client.cpp                # 压测客户端（P50/P90/P99 统计、CSV 输出、mixed 模式）
src/common.h                  # BusyCpuWork / Checksum
scripts/start_services.sh     # 启动三进程
scripts/stop_services.sh      # 停止
scripts/run_cases.sh          # 8 组用例驱动
scripts/summarize.py          # 结果汇总为 Markdown
docs/deepflow-deployment.md   # DeepFlow 部署与分析步骤文档
docs/test-cases.md            # 用例设计与预期观测结果
```