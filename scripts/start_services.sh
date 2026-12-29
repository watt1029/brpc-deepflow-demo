#!/usr/bin/env bash
# 启动 A->B->C 三个服务进程（非容器）
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=${BIN:-$PWD/build/svc}
mkdir -p logs run

start() { # role port downstream
  local role=$1 port=$2 down=${3:-}
  if [[ -f run/svc-$role.pid ]] && kill -0 "$(cat run/svc-$role.pid)" 2>/dev/null; then
    echo "svc-$role already running (pid $(cat run/svc-$role.pid))"; return
  fi
  local args=(--role="$role" --port="$port")
  [[ -n $down ]] && args+=(--downstream="$down")
  nohup "$BIN" "${args[@]}" > "logs/svc-$role.out" 2>&1 &
  echo $! > "run/svc-$role.pid"
  echo "svc-$role started, pid $(cat run/svc-$role.pid), port $port"
}

start c 8012
start b 8011 127.0.0.1:8012
start a 8010 127.0.0.1:8011
sleep 1
echo "all services up: A(:8010) -> B(:8011) -> C(:8012)"