#pragma once

#include <cstdint>

#include <MFRC522.h>

#include "errcode.hpp"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "sm_namespace.hpp"

BEGIN_SPORTMESH_NAMESPACE

struct ReaderConfig
{
  std::uint8_t pin_irq;
  std::uint8_t pin_rst;
  std::uint8_t pin_sck;
  std::uint8_t pin_miso;
  std::uint8_t pin_mosi;
  std::uint8_t pin_cs;
};

class Reader
{
public:

  /** @param cfg pin configuration */
  Reader(const ReaderConfig& cfg);

  /** 
  * @param read_register_task station worker handle (kept valid while reader runs)
  * @param read_queue queue where PunchEvent will be put
  */
  ErrCode Start(TaskHandle_t read_register_task,
                QueueHandle_t read_queue);

  void Stop();

  Reader(Reader&) = delete;
  Reader& operator=(const Reader&) = delete;

  Reader(Reader&&) noexcept = delete;
  Reader& operator=(Reader&&) noexcept = delete;

private:
  ReaderConfig m_pin_cfg;

  MFRC522 m_mfrc522;

  TaskHandle_t  m_read_register_task;
  QueueHandle_t m_read_queue;
  SemaphoreHandle_t m_mutex = nullptr;
  TaskHandle_t m_trigger_task = nullptr;
  TaskHandle_t m_interrupt_task = nullptr;
  bool m_active = false;

  friend void taskOnReadInterrupt(void *param);
  friend void taskTriggerReader(void* param);
};

END_SPORTMESH_NAMESPACE
