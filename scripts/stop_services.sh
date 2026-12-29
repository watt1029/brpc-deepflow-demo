#!/usr/bin/env bash
# 停止三个服务进程
cd "$(dirname "$0")/.."
for role in a b c; do
  if [[ -f run/svc-$role.pid ]]; then
    pid=$(cat "run/svc-$role.pid")
    kill "$pid" 2>/dev/null && echo "svc-$role ($pid) stopped" || true
    rm -f "run/svc-$role.pid"
  fi
done