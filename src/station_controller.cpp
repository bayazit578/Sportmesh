#include "station_controller.hpp"

#include "freertos/projdefs.h"
#include "sm_namespace.hpp"
#include "station.hpp"
#include "wifi_transport.hpp"

BEGIN_SPORTMESH_NAMESPACE

#define START_CHECK_ERR_OR_RETURN(obj, ...)                      \
  if (ErrCode ret = obj.Start(__VA_ARGS__); ret != ErrCode::kOk) \
  {                                                              \
    m_display.Printf("%d", static_cast<int>(ret));               \
    return ret;                                                  \
  }

#define CHECK_ERR_OR_RETURN(expr) \
  if (ErrCode ret = (expr); ret != ErrCode::kOk) \
    return ret;

static constexpr std::size_t kBtnEventQueueSize = 10;
static constexpr std::size_t kPunchQueueSize = 20;
static constexpr const char* kTag = "Controller";

void taskMainLoop(void* param);

StationController::StationController(
  const loramesher::PinConfig& lora_pin_cfg,
  const loramesher::RadioConfig& lora_radio_cfg,
  const ReaderConfig& reader_cfg,
  const DisplayConfig& display_cfg,
  const ButtonConfig& left_buttong_cfg,
  const ButtonConfig& right_button_cfg)

  : m_station               { lora_pin_cfg,
                              lora_radio_cfg,
                              kCheckpoint     },
    m_reader                { reader_cfg       },
    m_udp                   {                  },
    m_display               { display_cfg      },
    m_lbutton               { left_buttong_cfg },
    m_rbutton               { right_button_cfg },
    m_btn_event_queue       { nullptr          },
    m_main_loop_task_handle { nullptr          }
{
}

ErrCode StationController::StartModeServices()
{
  if (m_station.getType() == kBaseStation) return m_udp.start_access_point();
  if (m_station.getType() == kCheckpoint)
    return m_reader.Start(m_station.getReadHandler(), m_station.getReadQueue());
  return ErrCode::kOk;
}

ErrCode StationController::ChangeType(StationType new_type)
{
  const StationType old_type = m_station.getType();
  if (old_type == new_type) return StartModeServices();
  m_reader.Stop();
  if (old_type == kBaseStation) {
    const ErrCode stop_result = m_udp.stop_access_point();
    if (stop_result != ErrCode::kOk) {
      const ErrCode restore = StartModeServices();
      if (restore != ErrCode::kOk)
        ESP_LOGE(kTag, "Failed to restore mode services: %u", static_cast<unsigned>(restore));
      return stop_result;
    }
  }

  xQueueReset(m_punch_queue);
  m_udp_retry_pending = false;
  ErrCode result = m_station.ChangeType(new_type);
  if (result == ErrCode::kOk) result = StartModeServices();
  if (result != ErrCode::kOk) {
    m_reader.Stop();
    const ErrCode rollback = m_station.ChangeType(old_type);
    const ErrCode restore = StartModeServices();
    if (rollback != ErrCode::kOk || restore != ErrCode::kOk)
      ESP_LOGE(kTag, "Mode rollback failed: %u / %u",
               static_cast<unsigned>(rollback), static_cast<unsigned>(restore));
  }
  return result;
}

void StationController::ProcessNetwork()
{
  if (m_station.getType() != kBaseStation) return;
  const ErrCode registration = m_udp.poll_registration();
  if (registration != ErrCode::kOk)
    ESP_LOGW(kTag, "UDP registration error: %u", static_cast<unsigned>(registration));
  if (!m_udp.client_registered()) return;
  if (m_udp_retry_pending &&
      xTaskGetTickCount() - m_udp_retry_at < pdMS_TO_TICKS(1000)) return;
  m_udp_retry_pending = false;

  // Bound work per iteration so button events are serviced even under traffic.
  PunchEvent event{};
  for (unsigned i = 0; i < 4 && xQueuePeek(m_punch_queue, &event, 0) == pdPASS; ++i) {
    const ErrCode result = m_udp.send_to_client(event);
    if (result != ErrCode::kOk) {
      ESP_LOGW(kTag, "UDP send error: %u", static_cast<unsigned>(result));
      m_udp_retry_at = xTaskGetTickCount();
      m_udp_retry_pending = true;
      return;
    }
    xQueueReceive(m_punch_queue, &event, 0);
  }

  if (config::kUdpTestEnabled &&
      xTaskGetTickCount() - m_last_test_packet_at >=
        pdMS_TO_TICKS(config::kUdpTestIntervalMs)) {
    m_last_test_packet_at = xTaskGetTickCount();
    // "TEST" followed by dummy bytes. The time field is a test counter.
    const PunchEvent test_event{
      {0x54, 0x45, 0x53, 0x54, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05},
      m_test_packet_counter
    };
    const ErrCode result = m_udp.send_to_client(test_event);
    if (result == ErrCode::kOk) {
      ESP_LOGI(kTag, "UDP test packet sent: %u",
               static_cast<unsigned>(m_test_packet_counter));
      ++m_test_packet_counter;
    } else {
      ESP_LOGW(kTag, "UDP test send error: %u", static_cast<unsigned>(result));
    }
  }
}

ErrCode StationController::Start()
{
  if (m_main_loop_task_handle) return ErrCode::kOk;
  if (!m_punch_queue) {
    m_punch_queue = xQueueCreate(kPunchQueueSize, sizeof(PunchEvent));
    if (!m_punch_queue) return ErrCode::kRTOS;
    m_station.SetForwardQueue(m_punch_queue);
  }
  START_CHECK_ERR_OR_RETURN(m_station);
  if (const ErrCode result = StartModeServices(); result != ErrCode::kOk) {
    m_display.Printf("%u", static_cast<unsigned>(result));
    return result;
  }

  if (!m_btn_event_queue)
    m_btn_event_queue = xQueueCreate(kBtnEventQueueSize, sizeof(ButtonEvent));

  if (!m_btn_event_queue) {
    ESP_LOGE(
      kTag, 
      "Failed to create button event queue");
    return ErrCode::kRTOS;
  }

  START_CHECK_ERR_OR_RETURN(m_lbutton, m_btn_event_queue);
  START_CHECK_ERR_OR_RETURN(m_rbutton, m_btn_event_queue);

  CHECK_ERR_OR_RETURN(CreateMainLoopTask());

  m_display.Printf(CurrentTypeToString());

  return ErrCode::kOk;
}

void StationController::MenuSelectNext()
{
  StationType current = m_station.getType(); 
  StationType next;

  if (current == kBaseStation)  next = kCheckpoint;
  if (current == kCheckpoint)   next = kRetranslator;
  if (current == kRetranslator) next = kBaseStation;

  const ErrCode result = ChangeType(next);
  if (result != ErrCode::kOk) {
    ESP_LOGE(kTag, "Mode change failed: %u", static_cast<unsigned>(result));
    m_display.Printf("%u", static_cast<unsigned>(result));
  } else {
    m_display.Printf(CurrentTypeToString());
  }
}

void StationController::MenuSelectPrevious()
{
  StationType current = m_station.getType(); 
  StationType next;

  if (current == kBaseStation)  next = kRetranslator;
  if (current == kCheckpoint)   next = kBaseStation;
  if (current == kRetranslator) next = kCheckpoint;

  const ErrCode result = ChangeType(next);
  if (result != ErrCode::kOk) {
    ESP_LOGE(kTag, "Mode change failed: %u", static_cast<unsigned>(result));
    m_display.Printf("%u", static_cast<unsigned>(result));
  } else {
    m_display.Printf(CurrentTypeToString());
  }
}

const char* StationController::CurrentTypeToString()
{
  switch (m_station.getType())
  {
    case kBaseStation:  return "base";
    case kCheckpoint:   return "chpt";
    case kRetranslator: return "rtlr";
    default:            return "none";
  }
}

ErrCode StationController::CreateMainLoopTask()
{
  auto res = xTaskCreate(
    taskMainLoop, "controller",
    4096, this,
    1, &m_main_loop_task_handle);

  if (res != pdPASS) {
    ESP_LOGE(kTag, "Failed to create main loop task");
    return ErrCode::kRTOS;
  }

  return ErrCode::kOk;
}

void taskMainLoop(void* param)
{
  StationController* st_controller = 
    static_cast<StationController*>(param);

  ButtonEvent event{};

  int left_btn_id = 
    st_controller->m_lbutton.getConfig().btnId;

  int right_btn_id = 
    st_controller->m_rbutton.getConfig().btnId;

  for (;;) {
    st_controller->ProcessNetwork();

    if (xQueueReceive(st_controller->m_btn_event_queue,
                      &event, pdMS_TO_TICKS(10)) != pdPASS) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }

    if (event.btnId == left_btn_id)
        switch (event.type) {
          case ButtonEvent::kShort:
            st_controller->MenuSelectPrevious();
            break;

          case ButtonEvent::kLong:
            // st_controller->MenuGoBack();
            break;

          default:
            break;
        }

    else if (event.btnId == right_btn_id)
        switch (event.type) {
          case ButtonEvent::kShort:
            st_controller->MenuSelectNext();
            break;

          case ButtonEvent::kLong:
            // st_controller->MenuConfirm();
            break;

          default:
            break;
        }
  }
}

END_SPORTMESH_NAMESPACE
