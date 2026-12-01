#include "punch_scheduler.h"

#include <cstdlib>
#include <iostream>
#include <utility>

using namespace minirtc;

namespace {
constexpr int64_t kNow = 1000;

void Check(bool ok, const char* description) {
  if (ok) return;
  std::cerr << description << '\n';
  std::exit(EXIT_FAILURE);
}

PunchMappingSnapshot Snapshot(uint16_t port, uint16_t first,
                              uint16_t second, bool same_server = false) {
  return {1, 1, "192.168.1.12", "host", port, 1,
          {{1, 1, "1.1.1.1", "203.0.113.1", 3478, first, kNow, 1},
           {1, 1, same_server ? "1.1.1.1" : "8.8.8.8", "203.0.113.1",
            3479, second, kNow, 2}}};
}

punch::Json Hello(const PunchMappingSnapshot& snapshot) {
  PunchConfig config;
  config.mode = PunchMode::PoolWide;
  auto hello = PunchHello(snapshot, config, 1, kNow, 27000);
  Check(hello.has_value(), "valid observations must fit in HELLO");
  return std::move(*hello);
}
}  // namespace

int main() {
  auto dependent = Snapshot(45191, 53001, 53002);
  auto preserving = Snapshot(45191, 53001, 53002, true);
  preserving.samples.push_back(
      {1, 1, "1.1.1.1", "203.0.113.1", 3480, 45191, kNow, 3});
  const auto dependent_hello = Hello(dependent);
  const auto preserving_hello = Hello(preserving);
  auto plan = MakePunchPlan(preserving_hello, dependent_hello);
  Check(plan && (*plan)["anchor"] == "offer" &&
            (*plan)["anchor_endpoint"]["port"] == 45191,
        "dependent peer may anchor using an observed port-preserving mapping");
  plan = MakePunchPlan(dependent_hello, preserving_hello);
  Check(plan && (*plan)["anchor"] == "answer",
        "preserving endpoint may be the answerer");
  Check(!MakePunchPlan(dependent_hello, dependent_hello),
        "two dependent peers without a preserving observation stay on TURN");
  const auto stable_hello = Hello(Snapshot(46000, 54000, 54000));
  plan = MakePunchPlan(preserving_hello, stable_hello);
  Check(plan && (*plan)["anchor"] == "answer" &&
            (*plan)["anchor_endpoint"]["port"] == 54000,
        "stable mapping remains preferred over a dependent hypothesis");
  Check(!MakePunchPlan(stable_hello, stable_hello),
        "two stable peers use ordinary ICE checks");
  auto same_ip = Snapshot(45191, 45001, 45001, true);
  Check(ClassifyPunchMapping(same_ip, 1, kNow) == PunchMapping::Unknown,
        "stable observations require distinct server IPs");
  same_ip.samples[1].mapped_port = 45002;
  Check(ClassifyPunchMapping(same_ip, 1, kNow) ==
            PunchMapping::DependentObserved,
        "different mappings on two destination ports prove dependence");
  same_ip.samples[1].server_port = same_ip.samples[0].server_port;
  Check(ClassifyPunchMapping(same_ip, 1, kNow) == PunchMapping::Unknown,
        "inconsistent observations of one destination do not prove dependence");
  same_ip.samples[1].server_port = 3479;
  same_ip.samples[1].socket = 2;
  Check(ClassifyPunchMapping(same_ip, 1, kNow) == PunchMapping::Unknown,
        "different sockets cannot be combined into one mapping snapshot");
  const auto fixed_random = [](uint32_t& value) {
    value = 0;
    return true;
  };
  const auto ports = SamplePunchPorts(16, {4400, 4399, 65535}, fixed_random,
                                     {4400, 65535});
  Check(ports.size() == 16 && ports[0] == 4401 && ports[1] == 65534 &&
            ports[2] == 4398 && ports[3] == 4402,
        "nearby ports must go first without reusing or wrapping known ports");
  Check(std::set<uint16_t>(ports.begin(), ports.end()).size() == ports.size() &&
            std::none_of(ports.begin(), ports.end(), [](uint16_t p) {
              return p == 4400 || p == 4399 || p == 65535;
            }),
        "random probes must not duplicate priority or excluded ports");
  std::cout << "UDP punch scheduler regression checks passed\n";
}
