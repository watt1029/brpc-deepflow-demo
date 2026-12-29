// 压测客户端：发送可变长度 payload、指定各服务 sleep/CPU 时延的请求，
// 统计客户端视角时延的 avg/p50/p90/p99/max，输出逐请求 CSV 与 JSON 摘要。
// 用法示例:
//   ./client --server=127.0.0.1:8010 --payload-bytes=1024 --count=300 --qps=100 \
//            --sleep-us-c=20000 --case-name=slow_c --out=results/slow_c.csv
#include <gflags/gflags.h>
#include <butil/logging.h>
#include <brpc/channel.h>
#include <bthread/bthread.h>
#include <algorithm>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
#include "common.h"
#include "work.pb.h"

DEFINE_string(server, "127.0.0.1:8010", "入口服务 A 的地址");
DEFINE_string(case_name, "default", "用例名");
DEFINE_int32(payload_bytes, 1024, "请求 payload 字节数");
DEFINE_int32(count, 100, "请求总数");
DEFINE_int32(qps, 0, "目标 QPS，0 表示不限速（串行发送）");
DEFINE_int32(timeout_ms, 10000, "单请求超时");
DEFINE_int32(sleep_us_a, 0, "A 服务阻塞等待 us");
DEFINE_int32(sleep_us_b, 0, "B 服务阻塞等待 us");
DEFINE_int32(sleep_us_c, 0, "C 服务阻塞等待 us");
DEFINE_int32(cpu_us_a, 0, "A 服务 CPU 忙工作 us");
DEFINE_int32(cpu_us_b, 0, "B 服务 CPU 忙工作 us");
DEFINE_int32(cpu_us_c, 0, "C 服务 CPU 忙工作 us");
DEFINE_bool(mixed, false, "混合模式：每请求随机 payload(1KB~256KB)、sleep_c(0~30ms)、cpu_c(0~10ms)");
DEFINE_string(out, "", "逐请求 CSV 输出路径，空则不输出");

static double Percentile(const std::vector<int64_t>& sorted, double p) {
  if (sorted.empty()) return 0;
  size_t idx = static_cast<size_t>(p * (sorted.size() - 1) + 0.5);
  return static_cast<double>(sorted[idx]);
}

int main(int argc, char* argv[]) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);
  logging::LoggingSettings ls;
  ls.logging_dest = logging::LOG_TO_SYSTEM_DEBUG_LOG;
  logging::InitLogging(ls);

  brpc::ChannelOptions options;
  options.protocol = "baidu_std";
  options.connection_type = "single";
  options.timeout_ms = FLAGS_timeout_ms;
  brpc::Channel channel;
  if (channel.Init(FLAGS_server.c_str(), &options) != 0) {
    fprintf(stderr, "fail to init channel to %s\n", FLAGS_server.c_str());
    return -1;
  }
  demo::WorkService_Stub stub(&channel);

  FILE* csv = nullptr;
  if (!FLAGS_out.empty()) {
    csv = fopen(FLAGS_out.c_str(), "w");
    if (csv) fprintf(csv, "case,seq,log_id,payload_bytes,sleep_us_c,cpu_us_c,latency_us,cost_us_a,cost_us_b,cost_us_c,status\n");
  }

  std::mt19937_64 rng(20261229);
  std::vector<int64_t> latencies;
  latencies.reserve(FLAGS_count);
  int errors = 0;
  const int64_t interval_us = FLAGS_qps > 0 ? 1000000 / FLAGS_qps : 0;
  const int64_t t_begin = demo::NowUs();

  for (int i = 0; i < FLAGS_count; ++i) {
    int payload_bytes = FLAGS_payload_bytes;
    int sleep_c = FLAGS_sleep_us_c, cpu_c = FLAGS_cpu_us_c;
    if (FLAGS_mixed) {
      payload_bytes = 1024 + rng() % (256 * 1024);
      sleep_c = rng() % 30000;
      cpu_c = rng() % 10000;
    }
    demo::WorkRequest req;
    req.mutable_payload()->assign(payload_bytes, 'x');
    // 打散内容，避免协议层压缩/去重影响流量特征
    for (int j = 0; j < payload_bytes; j += 64) (*req.mutable_payload())[j] = static_cast<char>(rng() & 0xff);
    const uint64_t log_id = (static_cast<uint64_t>(t_begin) << 20) | static_cast<uint64_t>(i);
    req.set_log_id(log_id);
    req.set_sleep_us_a(FLAGS_sleep_us_a);
    req.set_sleep_us_b(FLAGS_sleep_us_b);
    req.set_sleep_us_c(sleep_c);
    req.set_cpu_us_a(FLAGS_cpu_us_a);
    req.set_cpu_us_b(FLAGS_cpu_us_b);
    req.set_cpu_us_c(cpu_c);

    brpc::Controller cntl;
    cntl.set_log_id(log_id);
    cntl.set_timeout_ms(FLAGS_timeout_ms);
    demo::WorkResponse resp;
    const int64_t start = demo::NowUs();
    stub.Process(&cntl, &req, &resp, nullptr);
    const int64_t lat = demo::NowUs() - start;

    const char* status = cntl.Failed() ? "error" : "ok";
    if (cntl.Failed()) {
      ++errors;
      fprintf(stderr, "[%s] seq=%d failed: %s\n", FLAGS_case_name.c_str(), i, cntl.ErrorText().c_str());
    } else {
      latencies.push_back(lat);
    }
    if (csv) {
      fprintf(csv, "%s,%d,%lu,%d,%d,%d,%ld,%lu,%lu,%lu,%s\n",
              FLAGS_case_name.c_str(), i, log_id, payload_bytes, sleep_c, cpu_c, lat,
              resp.cost_us_a(), resp.cost_us_b(), resp.cost_us_c(), status);
    }
    if (interval_us > 0) {
      const int64_t used = demo::NowUs() - start;
      if (used < interval_us) bthread_usleep(interval_us - used);
    }
  }
  if (csv) fclose(csv);

  std::sort(latencies.begin(), latencies.end());
  double sum = 0;
  for (auto v : latencies) sum += v;
  const double avg = latencies.empty() ? 0 : sum / latencies.size();
  const int64_t wall_s = demo::NowUs() - t_begin;
  printf("{\"case\":\"%s\",\"count\":%d,\"errors\":%d,\"payload_bytes\":%d,"
         "\"sleep_us_a\":%d,\"sleep_us_b\":%d,\"sleep_us_c\":%d,"
         "\"cpu_us_a\":%d,\"cpu_us_b\":%d,\"cpu_us_c\":%d,\"mixed\":%s,"
         "\"avg_us\":%.1f,\"p50_us\":%.0f,\"p90_us\":%.0f,\"p99_us\":%.0f,\"max_us\":%.0f,"
         "\"wall_ms\":%ld}\n",
         FLAGS_case_name.c_str(), FLAGS_count, errors, FLAGS_payload_bytes,
         FLAGS_sleep_us_a, FLAGS_sleep_us_b, FLAGS_sleep_us_c,
         FLAGS_cpu_us_a, FLAGS_cpu_us_b, FLAGS_cpu_us_c, FLAGS_mixed ? "true" : "false",
         avg, Percentile(latencies, 0.50), Percentile(latencies, 0.90),
         Percentile(latencies, 0.99), latencies.empty() ? 0 : static_cast<double>(latencies.back()),
         wall_s / 1000);
  return errors == FLAGS_count ? -1 : 0;
}