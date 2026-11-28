#include "amp_control.h"

#include "sdkconfig.h"

#if CONFIG_AIRPLAY_AMP_CONTROL

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "airplay_log.h"
#include "amp_backend.h"

static const char *TAG = "amp_control";

#define AMP_TASK_STACK_BYTES 3072
#define AMP_TASK_PRIORITY    2
#define AMP_TASK_CORE        0

/* Why amp_task was woken (task notification bits). */
#define AMP_WAKE_SESSION (1U << 0)
#define AMP_WAKE_CLOCKS  (1U << 1)
#define AMP_WAKE_START   (1U << 2)
#define AMP_WAKE_REQUEST (1U << 3)

static TaskHandle_t s_amp_task;
static atomic_uint s_active_sessions;
static const amp_backend_t *s_backend;
/* The backend chosen at boot has a start step: the task waits for
 * amp_control_start() before anything else. */
static bool s_needs_start;

/* The I2S clock state from audio_playout: bit 0 = running, the rest counts
 * the changes, so the task also sees a stop and a start that both happened
 * between two of its looks. One atomic, written by the playout task only. */
static atomic_uint s_clocks;

static bool backend_wants_clocks(const amp_backend_t *b) {
  return b && (b->play || b->idle);
}

static void amp_wake(uint32_t why) {
  TaskHandle_t task = s_amp_task;
  if (task) (void)xTaskNotify(task, why, eSetBits);
}

/* Waits up to `ticks` for a wake. Returns the wake bits, 0 on a timeout. */
static uint32_t amp_wait(TickType_t ticks) {
  uint32_t bits = 0;
  if (xTaskNotifyWait(0U, UINT32_MAX, &bits, ticks) != pdTRUE) return 0U;
  return bits;
}

/* How long to wait while the amplifier is on: until a wake, or the backend's
 * next poll. */
static TickType_t amp_on_wait_ticks(void) {
  if (s_backend->poll && s_backend->poll_ms > 0U) {
    const TickType_t t = pdMS_TO_TICKS(s_backend->poll_ms);
    return t > 0 ? t : 1;
  }
  return portMAX_DELAY;
}

static void amp_handle_clocks(unsigned *seen) {
  const unsigned now = atomic_load_explicit(&s_clocks, memory_order_acquire);
  if (now == *seen) return;
  const bool was_running = (*seen & 1U) != 0U;
  const bool running = (now & 1U) != 0U;
  *seen = now;
  if (running) {
    /* Running before and now, but changed: it stopped and started again. */
    if (was_running && s_backend->idle) s_backend->idle();
    if (s_backend->play) s_backend->play();
  } else if (s_backend->idle) {
    s_backend->idle();
  }
}

static void amp_after_wake(uint32_t bits, unsigned *clocks_seen) {
  if (bits & AMP_WAKE_CLOCKS) amp_handle_clocks(clocks_seen);
  if ((bits & AMP_WAKE_REQUEST) && s_backend->request) s_backend->request();
  if (bits == 0U && s_backend->poll) s_backend->poll();
}

static void amp_task(void *arg) {
  (void)arg;
  bool amplifier_on = false;
  unsigned clocks_seen = 0U;

  if (s_needs_start) {
    /* Session and clock wakes stay pending; they are handled below. */
    uint32_t bits = 0;
    while ((bits & AMP_WAKE_START) == 0U) {
      (void)xTaskNotifyWait(0U, AMP_WAKE_START, &bits, portMAX_DELAY);
    }
    if (s_backend->start) s_backend->start();
  }

  for (;;) {
    amp_handle_clocks(&clocks_seen);

    const unsigned sessions =
        atomic_load_explicit(&s_active_sessions, memory_order_acquire);

    if (sessions > 0U) {
      if (!amplifier_on) {
        s_backend->power_on(sessions);
        amplifier_on = true;
      }
      amp_after_wake(amp_wait(amp_on_wait_ticks()), &clocks_seen);
      continue;
    }

    if (!amplifier_on) {
      amp_after_wake(amp_wait(portMAX_DELAY), &clocks_seen);
      continue;
    }

#if CONFIG_AIRPLAY_AMP_OFF_DELAY_SEC > 0
    AP_LOGI(TAG, "No AirPlay sessions; amplifier OFF in %d s",
             CONFIG_AIRPLAY_AMP_OFF_DELAY_SEC);
    /* Clock events and polls during the delay do not restart it; only a
     * session change does. */
    const TickType_t delay =
        pdMS_TO_TICKS((uint32_t)CONFIG_AIRPLAY_AMP_OFF_DELAY_SEC * 1000U);
    const TickType_t start = xTaskGetTickCount();
    bool session_changed = false;
    for (;;) {
      const TickType_t elapsed = xTaskGetTickCount() - start;
      if (elapsed >= delay) break;
      TickType_t wait = delay - elapsed;
      const TickType_t poll = amp_on_wait_ticks();
      if (poll < wait) wait = poll;
      const uint32_t bits = amp_wait(wait);
      amp_after_wake(bits & ~AMP_WAKE_SESSION, &clocks_seen);
      if (bits & AMP_WAKE_SESSION) {
        session_changed = true;
        break;
      }
    }
    if (session_changed) {
      /* Connection state changed while waiting. Re-read the atomic state; a
       * reconnect never performs amplifier work in the RTSP task itself. */
      continue;
    }
#endif

    /* The timeout can race with a connection notification at the exact tick.
     * The atomic count is authoritative: never switch off when a session is
     * already visible. A notification arriving just after this check is
     * processed immediately on the next loop and restores ON. */
    if (atomic_load_explicit(&s_active_sessions, memory_order_acquire) == 0U) {
      s_backend->power_off();
      amplifier_on = false;
    }
  }
}

esp_err_t amp_control_init(void) {
  atomic_init(&s_active_sessions, 0U);

#if CONFIG_SPK_AMP_TAS5805M
  /* The TAS5805M is the default of this build; amp_control_start() falls
   * back to the GPIO backend when the settings say so. */
  const amp_backend_t *backend = &amp_tas5805m_backend;
#else
  const amp_backend_t *backend = &amp_gpio_backend;
#endif
  esp_err_t err = backend->probe();
  if (err != ESP_OK) return err;
  s_backend = backend;
  s_needs_start = backend->start != NULL;

  /* Stack in PSRAM: internal RAM is scarce during a session, and this task
   * never exits and never writes flash. */
  if (xTaskCreatePinnedToCoreWithCaps(amp_task, "amp_ctrl", AMP_TASK_STACK_BYTES,
                                      NULL, AMP_TASK_PRIORITY, &s_amp_task,
                                      AMP_TASK_CORE,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS ||
      s_amp_task == NULL) {
    s_amp_task = NULL;
    return ESP_ERR_NO_MEM;
  }

  char desc[48];
  backend->describe(desc, sizeof(desc));
  ESP_LOGI(TAG, "Ready %s offDelay=%ds task=core%d/prio%d", desc,
           CONFIG_AIRPLAY_AMP_OFF_DELAY_SEC, AMP_TASK_CORE, AMP_TASK_PRIORITY);
  return ESP_OK;
}

void amp_control_start(void) {
  if (!s_needs_start) return;
#if CONFIG_SPK_AMP_TAS5805M
  /* NVS is read here, in the caller's task: the amp task's stack is in
   * PSRAM, where a flash read is not allowed. */
  amp_tas5805m_load_settings();
  if (!amp_tas5805m_selected()) {
    /* "I2S DAC + amplifier" saved: the GPIO backend, as in other builds.
     * Its probe drives the pin to its inactive level. */
    if (amp_gpio_backend.probe() == ESP_OK) {
      s_backend = &amp_gpio_backend;
      char desc[48];
      s_backend->describe(desc, sizeof(desc));
      ESP_LOGI(TAG, "I2S DAC + amplifier (saved): %s", desc);
    } else {
      ESP_LOGE(TAG, "amplifier GPIO not available");
    }
  }
#endif
  amp_wake(AMP_WAKE_START);
}

void amp_control_session_connected(void) {
  atomic_fetch_add_explicit(&s_active_sessions, 1U, memory_order_release);
  amp_wake(AMP_WAKE_SESSION);
}

void amp_control_session_disconnected(void) {
  unsigned current =
      atomic_load_explicit(&s_active_sessions, memory_order_acquire);
  while (current > 0U &&
         !atomic_compare_exchange_weak_explicit(
             &s_active_sessions, &current, current - 1U,
             memory_order_acq_rel, memory_order_acquire)) {
  }

  amp_wake(AMP_WAKE_SESSION);
}

static void amp_clocks_changed(bool running) {
  unsigned current = atomic_load_explicit(&s_clocks, memory_order_relaxed);
  unsigned next;
  do {
    next = ((current >> 1) + 1U) << 1 | (running ? 1U : 0U);
  } while (!atomic_compare_exchange_weak_explicit(
      &s_clocks, &current, next, memory_order_release, memory_order_relaxed));

  /* A backend that ignores the clocks (the GPIO one) is never woken by
   * them: its task runs exactly as before the clock events existed. */
  if (backend_wants_clocks(s_backend)) amp_wake(AMP_WAKE_CLOCKS);
}

void amp_control_clocks_started(void) { amp_clocks_changed(true); }

void amp_control_request(void) { amp_wake(AMP_WAKE_REQUEST); }

void amp_control_request_from_isr(void) {
  TaskHandle_t task = s_amp_task;
  if (!task) return;
  BaseType_t woken = pdFALSE;
  (void)xTaskNotifyFromISR(task, AMP_WAKE_REQUEST, eSetBits, &woken);
  portYIELD_FROM_ISR(woken);
}

uint8_t amp_control_alerts(void) {
  const amp_backend_t *b = s_backend;
  return (b && b->alerts) ? b->alerts() : 0U;
}

void amp_control_clocks_stopped(void) { amp_clocks_changed(false); }

#else

esp_err_t amp_control_init(void) { return ESP_OK; }
void amp_control_start(void) {}
void amp_control_session_connected(void) {}
void amp_control_session_disconnected(void) {}
void amp_control_clocks_started(void) {}
void amp_control_clocks_stopped(void) {}
void amp_control_request(void) {}
void amp_control_request_from_isr(void) {}
uint8_t amp_control_alerts(void) { return 0U; }

#endif
