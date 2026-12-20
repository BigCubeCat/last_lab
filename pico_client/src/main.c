#include "pico/stdlib.h"
#include "pico/time.h"

#include "hardware/adc.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define ADC_GPIO 26
#define ADC_CHANNEL 0

// Порог определения HIGH.
// 2048 соответствует приблизительно 1.65 В.
#define ADC_THRESHOLD 2048

// Если фронтов нет дольше 1 секунды,
// считаем, что сигнал прекратился.
#define SIGNAL_TIMEOUT_US 1000000u

// Период вывода информации: 100 мс.
#define REPORT_INTERVAL_US 100000u

#define ADC_REFERENCE_VOLTAGE 3.3f

int main(void) {
  // USB CDC
  stdio_init_all();

  // Ожидаем подключения USB
  sleep_ms(1500);

  // Инициализация АЦП
  adc_init();

  // GPIO26 = ADC0
  adc_gpio_init(ADC_GPIO);
  adc_select_input(ADC_CHANNEL);

  // Максимальная скорость преобразования АЦП
  adc_set_clkdiv(0.0f);

  // Последнее измеренное значение
  uint32_t last_rising_us = 0;
  uint32_t last_falling_us = 0;

  uint32_t period_us = 0;
  uint32_t high_us = 0;

  bool seen_rising = false;
  bool seen_falling = false;
  bool has_measurement = false;

  // Предыдущий логический уровень
  uint16_t initial_adc = adc_read();
  bool previous_level = initial_adc >= ADC_THRESHOLD;

  uint32_t last_report_us = time_us_32();

  printf("adc_raw,voltage_v,period_us,high_us,level\n");

  while (true) {
    uint16_t adc_value = adc_read();
    bool current_level = adc_value >= ADC_THRESHOLD;
    uint32_t now = time_us_32();
    if (!previous_level && current_level) {

      if (seen_rising && seen_falling) {

        // Период PWM
        period_us = now - last_rising_us;

        // Длительность HIGH
        high_us = last_falling_us - last_rising_us;

        has_measurement = true;
      }

      last_rising_us = now;

      seen_rising = true;
      seen_falling = false;
    }

    // Задний фронт HIGH -> LOW
    if (previous_level && !current_level) {

      if (seen_rising) {
        last_falling_us = now;
        seen_falling = true;
      }
    }

    previous_level = current_level;

    // Проверяем отсутствие сигнала
    if (seen_rising && (uint32_t)(now - last_rising_us) > SIGNAL_TIMEOUT_US) {

      seen_rising = false;
      seen_falling = false;
      has_measurement = false;

      period_us = 0;
      high_us = 0;
    }

    // Периодический вывод данных
    if ((uint32_t)(now - last_report_us) >= REPORT_INTERVAL_US) {

      float voltage = adc_value * ADC_REFERENCE_VOLTAGE / 4095.0f;

      printf("%u,%.3f,%lu,%lu,%d\n", (unsigned)adc_value, voltage,
             (unsigned long)(has_measurement ? period_us : 0),
             (unsigned long)(has_measurement ? high_us : 0),
             current_level ? 1 : 0);

      last_report_us = now;
    }
  }

  return 0;
}
