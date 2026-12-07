#pragma once

#include <Arduino.h>
#include <memory>
#include <atomic>
#include "freertos/semphr.h"

#include "loramesher.hpp"

#include "errcode.hpp"
#include "punch_event.hpp"
#include "sm_namespace.hpp"

namespace lm = loramesher;

BEGIN_SPORTMESH_NAMESPACE

enum StationType : std::uint8_t 
{
  kBaseStation  = 0x02,
  kCheckpoint   = 0x04,
  kRetranslator = 0x08,
};

class Station
{
public:
  Station(const lm::PinConfig& pin_config, 
          const lm::RadioConfig& radio_config,
          StationType station_type = kCheckpoint);

  Station(Station&) = delete;
  Station& operator=(Station&) = delete;

  Station(Station&&) noexcept = delete;
  Station& operator=(Station&&) noexcept = delete;

  ErrCode Start();

  /**
  * @brief changes station type
  *         reader handles and queues remain valid for the firmware lifetime
  * @param new_type new station type;
  *        if equals current, nothing happens
  */
  ErrCode ChangeType(StationType new_type);

  TaskHandle_t getReadHandler() const { return m_register_task_handle; }
  QueueHandle_t getReadQueue() const  { return m_read_queue; }

  StationType getType() const { return m_type.load(); }

  // Set once, before Start(); the controller owns the queue.
  void SetForwardQueue(QueueHandle_t queue) { m_forward_queue = queue; }

private:

  void DataCallback(lm::AddressType source, 
                    const std::vector<uint8_t>& data);

  ErrCode RegisterPunch(PunchEvent msg);

  ErrCode DiscoverBaseStation();

  std::unique_ptr<lm::LoraMesher> m_mesher;

  std::atomic<lm::AddressType> m_base_station_addr;

  TaskHandle_t  m_register_task_handle;
  QueueHandle_t m_read_queue;

  std::atomic<StationType> m_type;
  QueueHandle_t m_forward_queue = nullptr;
  TaskHandle_t m_discover_task_handle = nullptr;
  SemaphoreHandle_t m_state_mutex = nullptr;

  bool m_is_lora_running;

  // Worker tasks and queues live for the firmware lifetime.
  ErrCode CreateBaseStationDiscoverTask();

  ErrCode CreateRegisterPunchTask();

  friend void taskDiscoverBaseStation(void* param);
  friend void taskRegisterPunch(void* param);

};

END_SPORTMESH_NAMESPACE
