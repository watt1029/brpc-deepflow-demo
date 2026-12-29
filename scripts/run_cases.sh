#!/usr/bin/env bash
# 测试驱动：8 组用例，覆盖不同请求长度与不同业务时延形态。
# 结果输出到 results/<case>.csv 与 results/summary.jsonl
set -euo pipefail
cd "$(dirname "$0")/.."
CLIENT=${CLIENT:-$PWD/build/client}
mkdir -p results
: > results/summary.jsonl

run() { # case_name extra_args...
  local name=$1; shift
  echo ">>> case: $name"
  "$CLIENT" --case_name="$name" --out="results/$name.csv" "$@" | tee -a results/summary.jsonl
}

# 1-3: 请求长度梯度（无额外业务时延，观察 payload 对时延/吞吐的影响）
run base_1kb    --payload_bytes=1024    --count=300 --qps=100
run mid_64kb    --payload_bytes=65536   --count=200 --qps=50
run large_1mb   --payload_bytes=1048576 --count=100 --qps=20

# 4-5: 阻塞等待型时延（sleep 不耗 CPU；On-CPU 火焰图应看不到热点，需 Off-CPU/追踪定位）
run slow_c_20ms --payload_bytes=1024 --count=200 --qps=50 --sleep_us_c=20000
run slow_b_10ms --payload_bytes=1024 --count=200 --qps=50 --sleep_us_b=10000

# 6-7: CPU 计算型时延（On-CPU 火焰图应出现 demo::BusyCpuWork 热点）
run cpu_c_10ms  --payload_bytes=4096 --count=200 --qps=30 --cpu_us_c=10000
run cpu_b5_c5   --payload_bytes=4096 --count=200 --qps=30 --cpu_us_b=5000 --cpu_us_c=5000

# 8: 混合随机（长尾场景，用于 P99 慢请求分析）
run mixed_tail  --count=400 --qps=50 --mixed=true

echo ">>> all cases done. summarize: python3 scripts/summarize.py"
python3 scripts/summarize.py