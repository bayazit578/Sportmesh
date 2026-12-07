#include "reader.hpp"

#include "Arduino.h"
#include "FreeRTOSConfig.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/projdefs.h"

#include "config.hpp"
#include "punch_event.hpp"
#include "sm_namespace.hpp"

BEGIN_SPORTMESH_NAMESPACE

static constexpr const char* kTag = "reader";

static constexpr std::uint32_t kMFRCTriggerInterval_ms = 300;


static void IRAM_ATTR intRead(void* param);

void taskTriggerReader(void* param);

void taskOnReadInterrupt(void *param);


Reader::Reader(const ReaderConfig& cfg)
  : m_pin_cfg{ cfg },
    m_mfrc522{ m_pin_cfg.pin_cs, m_pin_cfg.pin_rst },
    m_read_register_task{ nullptr },
    m_read_queue{ nullptr }
{
  pinMode(m_pin_cfg.pin_irq, INPUT_PULLUP);
}

ErrCode Reader::Start(TaskHandle_t read_register_task,
                      QueueHandle_t read_queue)
{
  if (!read_register_task || !read_queue) return ErrCode::kRTOS;
  if (!m_mutex) m_mutex = xSemaphoreCreateMutex();
  if (!m_mutex) return ErrCode::kRTOS;
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  if (m_active) {
    const bool same_queue = m_read_queue == read_queue;
    xSemaphoreGive(m_mutex);
    return same_queue ? ErrCode::kOk : ErrCode::kFail;
  }

  m_read_register_task = read_register_task;
  m_read_queue = read_queue;
  SPI.begin(m_pin_cfg.pin_sck, m_pin_cfg.pin_miso,
            m_pin_cfg.pin_mosi, m_pin_cfg.pin_cs);
  m_mfrc522.PCD_Init();
  const byte version = m_mfrc522.PCD_ReadRegister(MFRC522::VersionReg);
  if (version != 0x91 && version != 0x92) {
    xSemaphoreGive(m_mutex);
    ESP_LOGE(kTag, "RC522 not detected (version 0x%02X)", version);
    return ErrCode::kPeripheralNotDetected;
  }
  if (!m_trigger_task &&
      xTaskCreate(taskTriggerReader, "trigger reader", 4096, this,
                  1, &m_trigger_task) != pdPASS) {
    xSemaphoreGive(m_mutex);
    return ErrCode::kRTOS;
  }
  if (!m_interrupt_task &&
      xTaskCreate(taskOnReadInterrupt, "on read interrupt", 4096, this,
                  2, &m_interrupt_task) != pdPASS) {
    // The trigger task is blocked on m_mutex, so it owns no resources.
    vTaskDelete(m_trigger_task);
    m_trigger_task = nullptr;
    xSemaphoreGive(m_mutex);
    return ErrCode::kRTOS;
  }
  m_active = true;
  m_mfrc522.PCD_WriteRegister(MFRC522::ComIrqReg, 0x7F);
  attachInterruptArg(digitalPinToInterrupt(m_pin_cfg.pin_irq),
                     intRead, m_interrupt_task, FALLING);
  m_mfrc522.PCD_WriteRegister(MFRC522::ComIEnReg, 0xA0);
  xSemaphoreGive(m_mutex);
  return ErrCode::kOk;
}

void Reader::Stop()
{
  if (!m_mutex) return;
  xSemaphoreTake(m_mutex, portMAX_DELAY);
  if (m_active) {
    m_active = false;
    detachInterrupt(digitalPinToInterrupt(m_pin_cfg.pin_irq));
    m_mfrc522.PCD_WriteRegister(MFRC522::ComIEnReg, 0x00);
    m_mfrc522.PCD_WriteRegister(MFRC522::CommandReg, MFRC522::PCD_Idle);
  }
  xSemaphoreGive(m_mutex);
}

static void intRead(void* param)
{
  TaskHandle_t on_read_handle = static_cast<TaskHandle_t>(param);
  BaseType_t higher_priority_task_woken = pdFALSE;
  vTaskNotifyGiveFromISR(on_read_handle, &higher_priority_task_woken);
  portYIELD_FROM_ISR(higher_priority_task_woken);
}

void taskOnReadInterrupt(void* param)
{
  Reader* reader = static_cast<Reader*>(param);
  PunchEvent event{};
  BaseType_t res{ pdFAIL };

  for (;;) {
    if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY)) {
      xSemaphoreTake(reader->m_mutex, portMAX_DELAY);
      if (!reader->m_active) {
        xSemaphoreGive(reader->m_mutex);
        continue;
      }
      // Disable interrupt for time of processing
      reader->m_mfrc522.PCD_WriteRegister(MFRC522::ComIEnReg, 0x80);

      bool selected = reader->m_mfrc522.PICC_ReadCardSerial();
      const auto size = reader->m_mfrc522.uid.size;
      if (selected && size > 0 && size <= sizeof(event.uid)) {
        event = {};
        std::memcpy(event.uid, reader->m_mfrc522.uid.uidByte, size);

        res = xQueueSend(reader->m_read_queue, 
                   static_cast<void*>(&event),
                   static_cast<TickType_t>(0)); 
        if (res != pdPASS)
          ESP_LOGE(kTag, "Punch queue full; new RFID punch dropped");
        else
          ESP_LOGI(kTag, "RFID punch queued");

        reader->m_mfrc522.PICC_HaltA();
      }

      // Clearing interrupt
      reader->m_mfrc522.PCD_WriteRegister(reader->m_mfrc522.ComIrqReg, 0x7F); 

      // Rearming interrupts
      reader->m_mfrc522.PCD_WriteRegister(reader->m_mfrc522.ComIEnReg, 0xA0);
      xSemaphoreGive(reader->m_mutex);
    }
  }
}

void taskTriggerReader(void* param)
{
  Reader* reader = static_cast<Reader*>(param);

  const TickType_t interval = pdMS_TO_TICKS(kMFRCTriggerInterval_ms);
  TickType_t last_wake = xTaskGetTickCount();

  for (;;) {
    xSemaphoreTake(reader->m_mutex, portMAX_DELAY);
    if (reader->m_active) {
      reader->m_mfrc522.PCD_WriteRegister(MFRC522::FIFODataReg, MFRC522::PICC_CMD_REQA);
      reader->m_mfrc522.PCD_WriteRegister(MFRC522::CommandReg, MFRC522::PCD_Transceive);
      reader->m_mfrc522.PCD_WriteRegister(MFRC522::BitFramingReg, 0x87);
    }
    xSemaphoreGive(reader->m_mutex);

    vTaskDelayUntil(&last_wake, interval);
  }
}

END_SPORTMESH_NAMESPACE
