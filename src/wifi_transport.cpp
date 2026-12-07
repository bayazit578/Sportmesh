#include "wifi_transport.hpp"

BEGIN_SPORTMESH_NAMESPACE

namespace wifi {

ErrCode WifiTransport::start_access_point() {
  if (started_) return ErrCode::kOk;
  client_registered_ = false;
  client_ip_ = IPAddress();
  if (!WiFi.mode(WIFI_AP)) return ErrCode::kWifiMode;
  if (!WiFi.softAP(config::kAPSsid, config::kAPPassword)) {
    stop_access_point();
    return ErrCode::kWifiAccessPoint;
  }
  if (!udp_.begin(config::kUDPAPPort)) {
    stop_access_point();
    return ErrCode::kUdpBind;
  }
  started_ = true;
  return ErrCode::kOk;
}

ErrCode WifiTransport::stop_access_point() {
  udp_.stop();
  started_ = false;
  client_registered_ = false;
  client_ip_ = IPAddress();
  const bool ap_stopped = WiFi.softAPdisconnect(true);
  const bool wifi_stopped = WiFi.mode(WIFI_OFF);
  return ap_stopped && wifi_stopped ? ErrCode::kOk : ErrCode::kWifiStop;
}

ErrCode WifiTransport::poll_registration() {
  if (!started_) return ErrCode::kNetworkNotStarted;
  if (WiFi.softAPgetStationNum() == 0) client_registered_ = false;
  const int size = udp_.parsePacket();
  if (size == 0) return ErrCode::kOk;
  if (size < 0) return ErrCode::kUdpReceive;

  const IPAddress ip = udp_.remoteIP();
  const int message = udp_.read();
  // Discard the entire datagram, including malformed multi-byte requests.
  udp_.clear();
  if (message < 0) return ErrCode::kUdpReceive;
  if (size != 1 || message != config::kRegistMsg)
    return ErrCode::kPacketInvalid;

  client_ip_ = ip;
  client_registered_ = true;
  return ErrCode::kOk;
}

ErrCode WifiTransport::send_to_client(const PunchEvent& packet) {
  if (!started_) return ErrCode::kNetworkNotStarted;
  if (WiFi.softAPgetStationNum() == 0) client_registered_ = false;
  if (!client_registered_) return ErrCode::kClientNotRegistered;

  std::vector<std::uint8_t> packed;
  packet.serialize(packed);
  if (!udp_.beginPacket(client_ip_, config::kUDPClientPort))
    return ErrCode::kUdpBeginPacket;
  if (udp_.write(packed.data(), packed.size()) != packed.size())
    return ErrCode::kUdpWrite;
  if (!udp_.endPacket()) return ErrCode::kUdpSend;
  return ErrCode::kOk;
}

} // namespace wifi

END_SPORTMESH_NAMESPACE
