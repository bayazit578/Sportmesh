#pragma once

#include <cstdint>
#include <string>

#include "punch_event.hpp"
#include "errcode.hpp"
#include "sm_namespace.hpp"
#include "WiFi.h"
#include "WiFiUdp.h"

BEGIN_SPORTMESH_NAMESPACE

namespace wifi {

class WifiTransport {
public:
  WifiTransport()
    : udp_{}, client_ip_{}
  {  
  }

  // All methods must be called by the controller task (or before it starts).
  ErrCode start_access_point();
  ErrCode stop_access_point();
  // No datagram is normal and returns kOk.
  ErrCode poll_registration();
  ErrCode send_to_client(const PunchEvent &packet);
  bool client_registered() const { return client_registered_; }

private:
  WiFiUDP       udp_;
  IPAddress     client_ip_;
  bool          client_registered_{false};
  bool          started_{false};
};

}

END_SPORTMESH_NAMESPACE
