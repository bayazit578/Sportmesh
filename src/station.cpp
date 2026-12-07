#include "station.hpp"

#include <Arduino.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include <SPI.h>

#include "sm_namespace.hpp"

BEGIN_SPORTMESH_NAMESPACE

#define CHECK_OR_RETURN_ERROR(expr)   \
  if ((err = (expr)) != ErrCode::kOk) \
    return err;

#define IS_ADDR_VALID(addr) \
  (addr != kInvalidAddress)

// valid adresses in range 0001..7FFF
static constexpr lm::AddressType kInvalidAddress = 0;

static constexpr const char* kTag = "station";

static constexpr uint32_t kBaseStDiscoverInt_ms     = 3000;

static constexpr uint32_t kReadQueueLen = 20;
static constexpr uint32_t kPunchRetry_ms = 500;

static constexpr float kTargetDutyCycle = 0.1f; // 10%

void taskDiscoverBaseStation(void* param);

// Triggered by reader
void taskRegisterPunch(void* param);


Station::Station(const lm::PinConfig& pin_config, 
                 const lm::RadioConfig& radio_config,
                 StationType station_type)

  : m_base_station_addr{ kInvalidAddress },
    m_register_task_handle{ nullptr },
    m_read_queue{ nullptr },
    m_type{ station_type },
    m_is_lora_running{ false }
{

  lm::LoRaMeshProtocolConfig protocol_config;
  protocol_config.setNodeCapabilities(station_type);
  protocol_config.setTargetDutyCycle(kTargetDutyCycle);
  
  if (m_type == kBaseStation)
    protocol_config.setNodeRole(lm::NodeRole::NETWORK_MANAGER);
  else
    protocol_config.setNodeRole(lm::NodeRole::NODE_ONLY);
  
  m_mesher = lm::LoraMesher::Builder()
                 .withRadioConfig(radio_config)
                 .withPinConfig(pin_config)
                 .withLoRaMeshProtocol(protocol_config)
                 .Build();

  m_mesher->SetDataCallback(
    [this](lm::AddressType source, const std::vector<uint8_t>& data) {
      DataCallback(source, data); 
    }
  );
  
}

ErrCode Station::Start()
{
  if (!m_state_mutex) m_state_mutex = xSemaphoreCreateMutex();
  if (!m_state_mutex) return ErrCode::kRTOS;

  if (!m_is_lora_running) {
    lm::Result init_result = m_mesher->Start();
    if (!init_result) {
      ESP_LOGE("station", "%s", init_result.GetErrorMessage().c_str());
      return ErrCode::kLoraMesher;
    }
    m_is_lora_running = true;
  }

  ErrCode err = ErrCode::kOk;

  CHECK_OR_RETURN_ERROR(CreateRegisterPunchTask());
  CHECK_OR_RETURN_ERROR(CreateBaseStationDiscoverTask());

  return ErrCode::kOk;
}

ErrCode Station::ChangeType(StationType new_type)
{
  if (new_type != kBaseStation && new_type != kCheckpoint &&
      new_type != kRetranslator) return ErrCode::kStationTypeMismatch;
  if (!m_state_mutex) return ErrCode::kRTOS;
  xSemaphoreTake(m_state_mutex, portMAX_DELAY);
  if (new_type == m_type) {
    xSemaphoreGive(m_state_mutex);
    return ErrCode::kOk;
  }

  auto res = m_mesher->SetNodeRole(new_type == kBaseStation
    ? lm::NodeRole::NETWORK_MANAGER : lm::NodeRole::NODE_ONLY);
  if (!res) {
    xSemaphoreGive(m_state_mutex);
    return ErrCode::kLoraMesher;
  }
  m_mesher->SetNodeCapabilities(new_type);
  m_base_station_addr = kInvalidAddress;
  m_type = new_type;
  // Reader is stopped by the controller before changing roles. Serialize the
  // reset with the worker's peek/send/pop so it cannot remove a newer event.
  if (m_read_queue) xQueueReset(m_read_queue);
  xSemaphoreGive(m_state_mutex);
  return ErrCode::kOk;
}

ErrCode Station::RegisterPunch(PunchEvent msg)
{
  if (m_type != kCheckpoint) return ErrCode::kStationTypeMismatch;
  if (!m_mesher->IsReadyToSend()) return ErrCode::kLoraNotReady;
  const auto base_address = m_base_station_addr.load();
  if (!IS_ADDR_VALID(base_address)) {
    return ErrCode::kAddrInvalid;
  }

  std::vector<std::uint8_t> data;
  msg.serialize(data);
  lm::Result res = m_mesher->Send(base_address, data);

  if (!res) {
    ESP_LOGE(kTag, "%s", res.GetErrorMessage().c_str());
    return ErrCode::kLoraMesher;
  }

  return ErrCode::kOk;
}

ErrCode Station::DiscoverBaseStation()
{
  auto routes = m_mesher->GetRoutingTable();

  if (m_mesher->GetNodeCapabilities() & StationType::kBaseStation)
    return ErrCode::kStationTypeMismatch;

  if (routes.empty()) {
    m_base_station_addr = kInvalidAddress;
    ESP_LOGW(kTag, "No routes in table");
    return ErrCode::kRouteTableEmpty;
  }

  auto base = 
    m_mesher->GetClosestNodeByCapability(StationType::kBaseStation);

  if (!base.has_value()) {
    m_base_station_addr = kInvalidAddress;
    ESP_LOGW(kTag, "No base station in route table");
    return ErrCode::kAddrInvalid;
  }

  m_base_station_addr = base.value().destination;
  ESP_LOGI(kTag, "Discovered base station %x",
           static_cast<unsigned>(m_base_station_addr.load()));

  return ErrCode::kOk;
}

void Station::DataCallback(lm::AddressType source, 
                           const std::vector<uint8_t>& data) {

  ESP_LOGI(kTag, "Received data from: 0x%X (%zu bytes)",
           static_cast<unsigned int>(source), data.size());

  if (m_type != kBaseStation || !m_forward_queue) return;
  PunchEvent event{};
  if (!PunchEvent::deserialize(data, event)) {
    ESP_LOGW(kTag, "Invalid punch packet (%zu bytes)", data.size());
    return;
  }
  if (xQueueSend(m_forward_queue, &event, 0) != pdPASS)
    ESP_LOGW(kTag, "Forwarding queue full; punch dropped");
}

ErrCode Station::CreateBaseStationDiscoverTask()
{
  if (m_discover_task_handle) return ErrCode::kOk;
  auto res = xTaskCreate(
      taskDiscoverBaseStation, "discover base",
      4096, this,
      1, &m_discover_task_handle);

  if (res != pdPASS) {
    ESP_LOGE(kTag, "Failed to create base discover task [RTOS err code %d]", res);
    return ErrCode::kRTOS;
  }

  return ErrCode::kOk;
}

ErrCode Station::CreateRegisterPunchTask()
{
  if (m_register_task_handle) return ErrCode::kOk;
  m_read_queue = xQueueCreate(kReadQueueLen, sizeof(PunchEvent));
  if (!m_read_queue) return ErrCode::kRTOS;
  if (xTaskCreate(taskRegisterPunch, "register punch", 4096, this,
                  2, &m_register_task_handle) != pdPASS) {
    vQueueDelete(m_read_queue);
    m_read_queue = nullptr;
    return ErrCode::kRTOS;
  }
  return ErrCode::kOk;
}

void taskRegisterPunch(void* param)
{
  auto* station = static_cast<Station*>(param);
  PunchEvent event{};
  ErrCode previous_result = ErrCode::kOk;
  for (;;) {
    // Leave the head in the queue until LoRa accepts it. Failed attempts retain
    // FIFO order and apply backpressure to the reader's bounded queue.
    xQueuePeek(station->m_read_queue, &event, portMAX_DELAY);
    xSemaphoreTake(station->m_state_mutex, portMAX_DELAY);
    ErrCode result = ErrCode::kOk;
    // A role change may have reset the queue while we waited for the mutex.
    if (xQueuePeek(station->m_read_queue, &event, 0) == pdPASS) {
      result = station->RegisterPunch(event);
      if (result == ErrCode::kOk) {
        xQueueReceive(station->m_read_queue, &event, 0);
        ESP_LOGI(kTag, "Punch accepted by LoRa; pending: %u",
                 static_cast<unsigned>(uxQueueMessagesWaiting(station->m_read_queue)));
      }
    }
    xSemaphoreGive(station->m_state_mutex);
    if (result != ErrCode::kOk && result != previous_result)
      ESP_LOGW(kTag, "Punch retained for retry: %u", static_cast<unsigned>(result));
    previous_result = result;
    if (result != ErrCode::kOk) vTaskDelay(pdMS_TO_TICKS(kPunchRetry_ms));
  }
}

void taskDiscoverBaseStation(void* param)
{
  auto station = static_cast<Station*>(param);
  const TickType_t interval = pdMS_TO_TICKS(kBaseStDiscoverInt_ms);
  TickType_t last_wake = xTaskGetTickCount();

  for (;;) {
    xSemaphoreTake(station->m_state_mutex, portMAX_DELAY);
    if (station->getType() != kBaseStation) station->DiscoverBaseStation();
    xSemaphoreGive(station->m_state_mutex);
    xTaskDelayUntil(&last_wake, interval);
  }
}

END_SPORTMESH_NAMESPACE
