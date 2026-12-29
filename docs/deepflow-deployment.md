# DeepFlow 部署与分析步骤文档

> 适用场景：本仓库的 brpc A→B→C 三进程 demo（非容器部署），使用 DeepFlow 社区版分析
> **每个微服务的耗时**、**P99 慢请求**、**每个微服务内最耗时的函数**。
>
> 说明：本文档步骤基于 DeepFlow 官方文档整理（关键命令与配置均核对过官方原文），
> 但**未在本仓库的生成环境中实测**——该环境为受限沙箱（宿主安全策略禁用 `bpf()`/`perf_event_open`，
> cgroup 只读导致 K3s 无法运行），详见文末「环境限制」。请按本文在一台满足前提条件的
> Linux 主机/集群上执行。

## 0. 前提条件

| 项目 | 要求 | 说明 |
|---|---|---|
| DeepFlow 版本 | ≥ v6.5（建议最新 7.x） | bRPC（baidu_std）协议解析自 v6.5 起支持 |
| 内核 | x86 建议 4.14+，带 BTF 的 5.x/6.x 最佳 | AutoTracing/AutoProfiling 依赖 eBPF；CentOS 7.9 3.10.0-940+ 支持基础 kprobe |
| 权限 | root 或等效 capabilities；`bpf()`、`perf_event_open` 可用 | 可用 `sudo bpftool prog list` 验证 |
| Server 运行环境 | 一个 K8s 集群（无集群可用 All-in-One 一键起 K3s） | DeepFlow Server 必须运行在 K8s 上 |
| 业务编译参数 | `-fno-omit-frame-pointer` + 保留符号表（`-g`，不 strip） | On-CPU 火焰图展开调用栈的前提；本 demo 的 CMake 已内置 |
| 资源 | Server 侧建议 ≥ 4C8G、20GB 磁盘 | ClickHouse/MySQL/Grafana 均在 Server 侧 |

验证 eBPF 是否可用（在 demo 所在主机执行）：

```bash
uname -r                          # 内核版本
ls /sys/kernel/btf/vmlinux        # BTF（可选，有则性能更好）
sudo apt-get install -y bpftrace  # 或 bpftool
sudo bpftrace -e 'kprobe:do_sys_openat2 { @=count(); } interval:s:2 { exit(); }'
# 能输出计数说明 kprobe/eBPF 可用；报 Operation not permitted 说明被宿主安全策略禁用
```

## 1. 部署 DeepFlow Server

### 方式 A：已有 K8s 集群（single-k8s）

```bash
helm repo add deepflow https://deepflowio.github.io/deepflow
helm repo update deepflow
helm install deepflow -n deepflow deepflow/deepflow --create-namespace
# 国内网络可加 -f values-custom.yaml 使用阿里云镜像：
#   global:
#     image:
#       repository: registry.cn-beijing.aliyuncs.com/deepflow-ce
```

### 方式 B：无 K8s，单虚拟机 All-in-One（自动安装 K3s）

参考官方 All-in-One 文档（内含 K3s 安装脚本），核心命令：

```bash
cat << EOF > values-custom.yaml
global:
  allInOneLocalStorage: true
EOF
helm install deepflow -n deepflow deepflow/deepflow --create-namespace -f values-custom.yaml
```

部署完成后确认组件与入口：

```bash
kubectl -n deepflow get pods
kubectl -n deepflow get svc deepflow-grafana   # Grafana 入口（NodePort）
kubectl -n deepflow get svc deepflow-server    # Server 入口（agent 注册/查询 API 用）
```

`deepflow-ctl` 命令行从 DeepFlow GitHub Release 下载，后续配置都靠它。

## 2. 在 demo 主机部署 Agent（legacy-host 模式）

本 demo 是**普通进程**而非 K8s Pod，因此 Agent 按「监控传统服务器」方式部署。
以下步骤与官方 legacy-host 文档一致：

### 2.1 Server 侧：创建 domain 与采集器组

```bash
# 若 demo 主机 IP 不在默认私网网段（10/8、172.16/12、192.168/16 等），
# 需先按官方文档在 values-custom.yaml 的 local_ip_ranges 中补充网段并 helm upgrade。

deepflow-ctl domain create -f - <<EOF
name: legacy-host
type: agent_sync
EOF

deepflow-ctl agent-group create legacy-host
deepflow-ctl agent-group list legacy-host      # 记下 agent-group ID（形如 g-xxxxxx）
```

创建 `agent-group-config.yaml`（开启主机信息同步）：

```yaml
vtap_group_id: g-xxxxxx        # FIXME: 上一步的 group ID
platform_enabled: 1
```

```bash
deepflow-ctl agent-group-config create -f agent-group-config.yaml
```

### 2.2 demo 主机：安装并启动 deepflow-agent（Ubuntu/Debian 为例）

```bash
curl -O https://deepflow-ce.oss-cn-beijing.aliyuncs.com/deb/agent/stable/linux/$(arch | sed 's|x86_64|amd64|' | sed 's|aarch64|arm64|')/deepflow-agent-deb.zip
unzip deepflow-agent-deb.zip
sudo dpkg -i x86_64/deepflow-agent-1.0*.systemd.deb
```

编辑 `/etc/deepflow-agent.yaml`：

```yaml
controller-ips:
  - <K8s 任一 Node IP>          # FIXME
vtap-group-id-request: 'g-xxxxxx'  # FIXME: 2.1 的 group ID
```

```bash
sudo systemctl enable deepflow-agent && sudo systemctl restart deepflow-agent
deepflow-ctl agent list          # 在 Server 侧确认 agent 状态为 RUNNING
```

## 3. 开启 bRPC 协议解析（关键步骤）

v6.6 起 agent 默认只解析 HTTP、HTTP2/gRPC、MySQL、Redis、Kafka、DNS、TLS，
**bRPC 必须显式加入 `l7-protocol-enabled`**。创建 `brpc-config.yaml`：

```yaml
vtap_group_id: g-xxxxxx        # FIXME
static_config:
  l7-protocol-enabled:
    - HTTP
    - HTTP2
    - bRPC                     # 开启 baidu_std 解析
    - DNS
```

```bash
deepflow-ctl agent-group-config create -f brpc-config.yaml
# 已存在配置则用 update：
deepflow-ctl agent-group-config update g-xxxxxx -f brpc-config.yaml
deepflow-ctl agent-group-config list g-xxxxxx -o yaml   # 确认下发
```

生效后每次 A→B、B→C 调用都会生成调用日志（`l7_flow_log`），自动提取
`service_name / method_name / correlation_id / status_code / error_code / log_id`。

## 4. 为 A/B/C 开启 On-CPU Profiling

eBPF On-CPU 全局默认开启，但默认进程匹配规则不含 C++ 二进制，需要追加规则。
本 demo 三个进程共用二进制名 `svc`，用命令行中的 `--role=` 区分并重命名：

```yaml
vtap_group_id: g-xxxxxx        # FIXME
inputs:
  proc:
    process_matcher:
      # 新增：匹配三个 brpc 服务，按 --role 重命名为 svc-a / svc-b / svc-c
      - match_regex: svc( +\S+)* +--role=(a|b|c)
        match_type: cmdline_with_args
        only_in_container: false
        rewrite_name: svc-$1
        enabled_features: [ebpf.profile.on_cpu, proc.gprocess_info]
      # ……保留官方默认的 java/python 等规则与最后的 .* 兜底规则……
  ebpf:
    profile:
      on_cpu:
        disabled: false
        sampling_frequency: 99   # ~10ms 采样一次；避免 10 的整数倍
```

合并进现有采集器组配置后 `agent-group-config update` 下发。
注意：不要整段覆盖默认 Process Matcher。

## 5. 运行 demo 与测试用例

```bash
./build.sh --with-deps          # 首次：装依赖 + 编译 brpc + 编译 demo
./scripts/start_services.sh     # 启动 C(:8012) B(:8011) A(:8010)
./scripts/run_cases.sh          # 8 组用例：长度梯度 / sleep 型 / CPU 型 / 混合长尾
./scripts/stop_services.sh
```

## 6. 用 DeepFlow 分析

### 6.1 每个微服务的耗时

1. Grafana → **Application - Request Log** 面板，过滤 `l7_protocol = bRPC`，
   按 `endpoint`（service_name/method_name）区分接口，看逐请求响应时延。
2. 利用**观测点（tap_side / observation_point）**拆分耗时：同一次 A→B 调用有
   客户端进程、服务端进程两个视角；服务端视角 ≈ B 处理耗时，
   客户端视角 − 服务端视角 ≈ 网络往返耗时。
3. Application Map/Topology 面板看 A/B/C 的 RED 指标（请求速率/异常比例/时延）与拓扑。
4. **Distributed Tracing** 面板对慢调用发起追踪：火焰图中
   `B 自身耗时 = B 服务端 Span 时长 − B 调用 C 的客户端 Span 时长`。

> bthread 提示：brpc 的 bthread 会在 pthread 间迁移，可能使纯 eBPF 的进程内关联断链。
> 本 demo 已全链路透传 `log_id`（DeepFlow 映射为 `x_request_id`），可保证跨服务关联。

### 6.2 P99 与最长的请求

方式一（零配置）：官方应用 Dashboard 自带 **P90/P99 响应时延曲线**；
下方调用列表点「响应时延」表头降序排序，头部即最长请求，点击行直接发起追踪。

方式二（SQL API，请求级精确统计）：注意 `flow_metrics` 的 `rrt` 是周期均值，
请求级 P99 要查 `l7_flow_log.response_duration`：

```bash
# Step1: 各端点 P99 阈值（db=flow_log；建议加观测点过滤只取服务端视角）
curl -XPOST "http://<server-ip>:<nodePort>/v1/query/" \
  --data-urlencode "db=flow_log" \
  --data-urlencode "sql=SELECT endpoint, PercentileExact(response_duration, 0.99) AS p99_us, Max(response_duration) AS max_us FROM l7_flow_log WHERE time >= now()-3600 GROUP BY endpoint ORDER BY p99_us DESC"

# Step2: 捞出 >=P99 的最长请求（request_id=bRPC correlation_id 高32位, x_request_id=log_id）
curl -XPOST "http://<server-ip>:<nodePort>/v1/query/" \
  --data-urlencode "db=flow_log" \
  --data-urlencode "sql=SELECT time, endpoint, request_id, x_request_id, response_duration, response_status FROM l7_flow_log WHERE time >= now()-3600 AND response_duration >= <P99阈值> ORDER BY response_duration DESC LIMIT 20"
```

数据量大时日常用 `Percentile`（估算）替代 `PercentileExact`（精确）。
两条 SQL 可直接做成 Grafana 面板（DeepFlow SQL API 即 Grafana DataSource）。

### 6.3 每个微服务内最耗时的函数

Grafana → **Continuous Profiling** 面板，按进程（svc-a / svc-b / svc-c）+ 时间段过滤：

- 看 **Self Consumption** 最高的叶子函数即 CPU 热点；本 demo 的 CPU 型用例
  （cpu_c_10ms 等）应能看到 `demo::BusyCpuWork` 占据主要占比；
- 火焰图区分业务函数(A)/动态库(L)/内核(K)；
- **注意**：On-CPU 只反映 CPU 消耗。sleep 型用例（slow_c_20ms 等）时延高但 CPU 平，
  属于等待型耗时——社区版用 6.1 的追踪拆分定位；Off-CPU 剖析为企业版功能。

### 6.4 常见问题

| 现象 | 排查 |
|---|---|
| 无 bRPC 调用日志 | `l7-protocol-enabled` 是否含 `bRPC`；配置是否下发；是否实际走了 h2/gRPC |
| 火焰图 `[unknown]` | 编译缺 `-fno-omit-frame-pointer` 或符号被 strip；不能重编译则开 Agent DWARF 栈回溯 |
| 追踪断链 | 透传 `log_id`（本 demo 已实现） |
| agent 起不来 / 无 eBPF 数据 | 内核版本、`bpf()`/`perf_event_open` 是否被宿主安全策略禁用（见下） |

## 7. 本仓库生成环境的限制（未实测原因）

生成环境为云沙箱容器（Ubuntu 22.04，内核 6.6 带 BTF），实测：

- `bpf(BPF_MAP_CREATE/BPF_PROG_LOAD)` 返回 `EPERM`，`perf_event_open` 返回 `EACCES`
  （root + 全 capabilities 仍被拒，dmesg 可见宿主 ELKEID 安全模块的 hook 记录）；
- cgroup 只读且 sysfs/tracefs/debugfs 挂载被拒 → K3s/容器运行时无法启动 →
  DeepFlow Server 的 Helm 部署不可行。

因此 eBPF 相关能力（系统 Span 追踪、On-CPU 火焰图）与完整 DeepFlow 部署需在
满足第 0 节前提的真实主机上验证。demo 代码与测试脚本本身已在该环境编译运行验证。

## 8. 参考资料

- DeepFlow 仓库与文档：https://github.com/deepflowio/deepflow 、https://deepflow.io/docs/zh/
- bRPC 协议支持（v6.5）：https://www.deepflow.io/blog/zh/065-autotracing-supports-brpc-enhance-grpc-dubbo-http/index.html
- bRPC 字段映射：https://www.deepflow.io/docs/zh/features/l7-protocols/rpc/
- 单 K8s 部署：https://www.deepflow.io/docs/zh/ce-install/single-k8s/
- All-in-One：https://www.deepflow.io/docs/zh/ce-install/all-in-one/
- 传统服务器（legacy-host）：https://www.deepflow.io/docs/zh/ce-install/legacy-host/
- 默认协议列表（v6.6 起）：https://deepflow.io/docs/zh/release-notes/release-6.6-ce/
- 持续剖析配置：https://www.deepflow.io/docs/zh/features/continuous-profiling/configuration/
- 持续剖析能力与限制：https://www.deepflow.io/docs/zh/features/continuous-profiling/auto-profiling/
- SQL API：https://www.deepflow.io/docs/zh/integration/output/query/sql/
- 指标与算子（Percentile/PercentileExact）：https://www.deepflow.io/docs/zh/features/universal-map/metrics-and-operators/
- 应用 Dashboard（P90/P99 曲线）：https://www.deepflow.io/blog/zh/056-out-of-the-Box-ready-to-use-application-observability-dashboard/index.html
- Agent 配置手册：https://www.deepflow.io/docs/zh/configuration/agent/