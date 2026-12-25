#pragma once
#include "Net.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace osyn {

struct DiscoveredServer {
  std::string name;
  std::string ip;
  std::vector<std::string> allIps;  // All known reachable/advertised IPv4s for this server
  int tcpPort = 24800;
  bool encrypted = true;
  bool requirePairing = false;
  std::string fingerprint;
  int screenW = 1920;
  int screenH = 1080;
  int64_t lastSeenMs = 0;
};

// Zero-dependency multi-NIC UDP LAN beacon for server advertisement and client discovery.
class LanDiscovery {
 public:
  LanDiscovery() = default;
  ~LanDiscovery();
  LanDiscovery(const LanDiscovery&) = delete;
  LanDiscovery& operator=(const LanDiscovery&) = delete;

  // Start advertising a server on UDP `discoveryPort`.
  // `bindInterfaceOrIp`: empty/"auto"/"0.0.0.0"/"::" = all LAN NICs; otherwise restrict strictly to that NIC/IP.
  bool startServerBeacon(int discoveryPort, const std::string& serverName, int tcpPort,
                         bool encrypted, bool requirePairing, const std::string& fingerprint,
                         int screenW, int screenH,
                         const std::string& bindInterfaceOrIp = "");

  // Start listening for server beacons (and periodically sending probes on each active NIC).
  bool startClientBrowser(int discoveryPort, const std::string& bindInterfaceOrIp = "");

  // Send an immediate discovery probe (client browser mode).
  void sendProbeNow();

  void stop();

  // Return servers heard within the last 12 seconds, ranked by local subnet/NIC reachability.
  std::vector<DiscoveredServer> servers() const;

  // Encode/decode helpers (exposed for unit tests). Backwards-compatible with v0.0.5 beacons.
  static std::vector<uint8_t> encodeBeacon(const std::string& name, int tcpPort, bool encrypted,
                                           bool requirePairing, const std::string& fingerprint,
                                           int screenW, int screenH,
                                           const std::vector<std::string>& extraIps = {});
  static bool decodeBeacon(const uint8_t* data, size_t len, const std::string& srcIp, DiscoveredServer& out);

 private:
  struct BoundUdpSender {
    NetworkInterface iface;
    intptr_t sock = -1;
  };

  void beaconLoop();
  void browserLoop();
  void refreshSendersLocked(std::vector<std::string>* advertisedIpsOut);
  void closeSendersLocked();
  void sendBroadcastLocked(const uint8_t* data, size_t len);

  std::atomic<bool> running_{false};
  int discoveryPort_ = 24801;
  bool isServer_ = false;
  std::string bindInterfaceOrIp_;
  mutable std::mutex sockMu_;
  intptr_t sock_ = -1;
  std::vector<BoundUdpSender> senders_;
  std::string sendersSignature_;

  // Server beacon info
  std::string serverName_;
  int tcpPort_ = 24800;
  bool encrypted_ = true;
  bool requirePairing_ = false;
  std::string fingerprint_;
  int screenW_ = 1920;
  int screenH_ = 1080;

  std::thread thread_;
  mutable std::mutex mu_;
  std::vector<DiscoveredServer> discovered_;
};

}  // namespace osyn
