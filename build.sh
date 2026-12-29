#!/usr/bin/env bash
# 一键构建：安装依赖(可选) -> 编译 brpc(如缺失) -> 编译 demo
# 用法: ./build.sh [--with-deps] [--brpc-root /path/to/brpc]
set -euo pipefail
cd "$(dirname "$0")"

WITH_DEPS=0
BRPC_ROOT="${BRPC_ROOT:-$PWD/third_party/brpc}"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --with-deps) WITH_DEPS=1; shift ;;
    --brpc-root) BRPC_ROOT="$2"; shift 2 ;;
    *) echo "unknown arg: $1"; exit 1 ;;
  esac
done

if [[ $WITH_DEPS == 1 ]]; then
  sudo apt-get update
  sudo apt-get install -y g++ cmake make git libprotobuf-dev protobuf-compiler \
       libgflags-dev libleveldb-dev libssl-dev zlib1g-dev pkg-config
fi

# Ubuntu/Debian 已知问题：libprotobuf-dev 只带 libprotoc.so.X 而缺 libprotoc.so
# 开发符号链接，会导致 brpc cmake 报 "Fail to find protoc lib"，此处自动补齐。
if ! ls /usr/lib/*/libprotoc.so /usr/lib/libprotoc.so >/dev/null 2>&1; then
  so=$(ls /usr/lib/*/libprotoc.so.* /usr/lib/libprotoc.so.* 2>/dev/null | grep -v '\.so\..*\.' | head -1)
  [[ -n "$so" ]] && sudo ln -sf "$so" "${so%.*}.so" && echo ">>> fixed missing libprotoc.so symlink"
fi

if [[ ! -f "$BRPC_ROOT/build/libbrpc.a" && ! -f "$BRPC_ROOT/build/output/lib/libbrpc.a" ]]; then
  echo ">>> building brpc at $BRPC_ROOT (this takes several minutes)"
  mkdir -p "$(dirname "$BRPC_ROOT")"
  [[ -d "$BRPC_ROOT" ]] || git clone --depth 1 --branch 1.11.0 https://github.com/apache/brpc.git "$BRPC_ROOT"
  mkdir -p "$BRPC_ROOT/build"
  (cd "$BRPC_ROOT/build" && cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWITH_GLOG=OFF .. && make -j"$(nproc)" brpc-static)
fi

mkdir -p build
(cd build && cmake -DBRPC_ROOT="$BRPC_ROOT" .. && make -j"$(nproc)")
echo ">>> done: build/svc build/client"