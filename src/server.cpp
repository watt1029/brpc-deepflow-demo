// brpc 微服务 A/B/C 统一实现。
// 用法: ./svc --role=a --port=8010 --downstream=127.0.0.1:8011
//       ./svc --role=b --port=8011 --downstream=127.0.0.1:8012
//       ./svc --role=c --port=8012
// 编译带 -fno-omit-frame-pointer -g，便于 DeepFlow eBPF On-CPU Profiling 展开调用栈。
#include <gflags/gflags.h>
#include <butil/logging.h>
#include <brpc/server.h>
#include <brpc/channel.h>
#include <bthread/bthread.h>
#include "common.h"
#include "work.pb.h"

DEFINE_string(role, "c", "服务角色: a / b / c");
DEFINE_int32(port, 8012, "监听端口");
DEFINE_string(downstream, "", "下游服务地址 host:port，c 角色留空");
DEFINE_int32(timeout_ms, 5000, "调用下游的超时时间");
DEFINE_int32(num_threads, 4, "bthread worker 数量");

namespace demo {

class WorkServiceImpl : public demo::WorkService {
 public:
  explicit WorkServiceImpl(brpc::Channel* downstream) : downstream_(downstream) {}

  void Process(google::protobuf::RpcController* cntl_base,
               const demo::WorkRequest* req,
               demo::WorkResponse* resp,
               google::protobuf::Closure* done) override {
    brpc::ClosureGuard done_guard(done);
    auto* cntl = static_cast<brpc::Controller*>(cntl_base);
    const int64_t start = NowUs();
    const char role = FLAGS_role[0];

    // log_id 透传：DeepFlow 将 bRPC log_id 映射为 x_request_id 用于跨服务关联
    cntl->set_log_id(req->log_id());
    resp->set_log_id(req->log_id());

    // 1) 本服务的 CPU 密集工作（模拟业务计算热点）
    uint32_t cpu_us = role == 'a' ? req->cpu_us_a() : role == 'b' ? req->cpu_us_b() : req->cpu_us_c();
    if (cpu_us > 0) {
      BusyCpuWork(cpu_us, req->payload());
    }

    // 2) 本服务的阻塞等待（模拟 IO / 锁 / 外部依赖等待，不消耗 CPU）
    uint32_t sleep_us = role == 'a' ? req->sleep_us_a() : role == 'b' ? req->sleep_us_b() : req->sleep_us_c();
    if (sleep_us > 0) {
      bthread_usleep(sleep_us);
    }

    // 3) 终点服务 C 做实际"业务处理"：计算校验和并回显 payload
    if (!downstream_) {
      resp->set_checksum(Checksum(req->payload()));
      resp->set_payload(req->payload());
    } else {
      // 4) 调用下游，透传全部参数与 log_id
      brpc::Controller sub_cntl;
      sub_cntl.set_log_id(req->log_id());
      sub_cntl.set_timeout_ms(FLAGS_timeout_ms);
      demo::WorkResponse sub_resp;
      demo::WorkService_Stub stub(downstream_);
      stub.Process(&sub_cntl, req, &sub_resp, nullptr);
      if (sub_cntl.Failed()) {
        cntl->SetFailed(sub_cntl.ErrorCode(), "downstream failed: %s", sub_cntl.ErrorText().c_str());
        return;
      }
      resp->set_payload(sub_resp.payload());
      resp->set_checksum(sub_resp.checksum());
      if (sub_resp.has_cost_us_b()) resp->set_cost_us_b(sub_resp.cost_us_b());
      if (sub_resp.has_cost_us_c()) resp->set_cost_us_c(sub_resp.cost_us_c());
    }

    const uint64_t cost = NowUs() - start;
    if (role == 'a') resp->set_cost_us_a(cost);
    else if (role == 'b') resp->set_cost_us_b(cost);
    else resp->set_cost_us_c(cost);
  }

 private:
  brpc::Channel* downstream_;  // nullptr 表示终点服务
};

}  // namespace demo

int main(int argc, char* argv[]) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);
  if (FLAGS_role != "a" && FLAGS_role != "b" && FLAGS_role != "c") {
    LOG(ERROR) << "--role must be a/b/c";
    return -1;
  }
  if (FLAGS_role != "c" && FLAGS_downstream.empty()) {
    LOG(ERROR) << "role " << FLAGS_role << " requires --downstream";
    return -1;
  }

  brpc::Channel* downstream = nullptr;
  brpc::ChannelOptions options;
  options.protocol = "baidu_std";  // 显式使用 baidu_std，DeepFlow >= v6.5 原生解析
  options.connection_type = "single";
  options.timeout_ms = FLAGS_timeout_ms;
  if (!FLAGS_downstream.empty()) {
    downstream = new brpc::Channel();
    if (downstream->Init(FLAGS_downstream.c_str(), &options) != 0) {
      LOG(ERROR) << "fail to init channel to " << FLAGS_downstream;
      return -1;
    }
  }

  brpc::Server server;
  demo::WorkServiceImpl service(downstream);
  if (server.AddService(&service, brpc::SERVER_DOESNT_OWN_SERVICE) != 0) {
    LOG(ERROR) << "fail to add service";
    return -1;
  }
  brpc::ServerOptions server_options;
  server_options.num_threads = FLAGS_num_threads;
  if (server.Start(FLAGS_port, &server_options) != 0) {
    LOG(ERROR) << "fail to start server on port " << FLAGS_port;
    return -1;
  }
  LOG(INFO) << "svc-" << FLAGS_role << " listening on " << FLAGS_port
            << ", downstream=" << (FLAGS_downstream.empty() ? "(none)" : FLAGS_downstream);
  server.RunUntilAskedToQuit();
  delete downstream;
  return 0;
}