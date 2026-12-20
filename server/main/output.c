#include "output.h"

#include "driver/ledc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define PWM_TIMER LEDC_TIMER_0

#define PWM_MIN_FREQUENCY_HZ 10u
#define PWM_MAX_FREQUENCY_HZ 9000u

#define PWM_DUTY_MAX ((1u << 7) - 1u)

#define PWM_CARRIER_FREQUENCY_HZ 9000u

#define SINE_MIN_FREQUENCY_HZ 0.1f
#define SINE_MAX_FREQUENCY_HZ 50.0f

#define SINE_SAMPLE_RATE_HZ 2000u
#define SINE_SAMPLE_PERIOD_US (1000000u / SINE_SAMPLE_RATE_HZ)

#define SINE_TABLE_SIZE 256u

#define PWM_CHANNEL_COUNT LEDC_CHANNEL_MAX

static const char *TAG = "PWM";

typedef enum {
    OUTPUT_MODE_PWM,
    OUTPUT_MODE_SINE
} output_mode_t;

// Текущий режим работы.
static output_mode_t s_mode = OUTPUT_MODE_PWM;

// Частота обычного ШИМ.
static uint32_t s_pwm_frequency_hz = 100;

// Частота генерируемой синусоиды.
static float s_sine_frequency_hz = 0.5f;

// Общий таймер LEDC.
static bool s_timer_initialized = false;

// Mutex для синхронизации доступа к LEDC.
static SemaphoreHandle_t s_ledc_mutex = NULL;

// Таймер генерации синусоиды.
static esp_timer_handle_t s_sine_timer = NULL;

// Состояние каналов.
static bool s_channel_initialized[PWM_CHANNEL_COUNT] = {false};

// Значения обычного ШИМ.
static uint32_t s_pwm_duty[PWM_CHANNEL_COUNT] = {0};

// Амплитуды синусоидальных сигналов.
static uint32_t s_sine_amplitude[PWM_CHANNEL_COUNT] = {0};

// Таблица синуса в формате Q15.
static int16_t s_sine_table[SINE_TABLE_SIZE];

// Аккумулятор фазы.
static uint32_t s_phase_accumulator = 0;

// Прирост фазы за один отсчёт.
static uint32_t s_phase_increment = 0;

static bool s_sine_error_logged = false;


// ---------------------------------------------------------------
// Преобразование значения интерфейса (0..255) в duty (0..8191).
// ---------------------------------------------------------------

static uint32_t scale_duty_8_to_13(int value) {
    if (value < 0) {
        value = 0;
    } else if (value > 255) {
        value = 255;
    }

    return ((uint32_t)value * PWM_DUTY_MAX + 127u) / 255u;
}


// ---------------------------------------------------------------
// Вычисление шага фазового аккумулятора.
// ---------------------------------------------------------------

static uint32_t calculate_phase_increment(uint32_t frequency_hz) {
    return (uint32_t)(
        ((uint64_t)frequency_hz << 32) / SINE_SAMPLE_RATE_HZ
    );
}


// ---------------------------------------------------------------
// Генерация таблицы синусоиды.
// ---------------------------------------------------------------

static void sine_table_init(void) {
    for (uint32_t i = 0; i < SINE_TABLE_SIZE; ++i) {
        float angle =
            6.28318530718f * (float)i / (float)SINE_TABLE_SIZE;

        s_sine_table[i] = (int16_t)(sinf(angle) * 32767.0f);
    }
}


// ---------------------------------------------------------------
// Установка duty для одного канала.
// Вызывается только при захваченном s_ledc_mutex.
// ---------------------------------------------------------------

static esp_err_t write_channel_duty(
    ledc_channel_t channel,
    uint32_t duty
) {
    esp_err_t err = ledc_set_duty(
        LEDC_LOW_SPEED_MODE,
        channel,
        duty
    );

    if (err == ESP_OK) {
        err = ledc_update_duty(
            LEDC_LOW_SPEED_MODE,
            channel
        );
    }

    return err;
}


// ---------------------------------------------------------------
// Расчёт duty для синусоидального сигнала.
//
// Синусоида расположена относительно середины диапазона PWM:
// duty = 50% + amplitude * sin(phase) / 2.
//
// В результате после фильтрации получается сигнал,
// изменяющийся относительно VCC / 2.
// ---------------------------------------------------------------

static uint32_t calculate_sine_duty(
    int16_t sine_value,
    uint32_t amplitude
) {
    const int32_t center = (PWM_DUTY_MAX + 1u) / 2u;

    int64_t deviation =
        ((int64_t)amplitude * sine_value) / (2 * 32767);

    int64_t duty = center + deviation;

    if (duty < 0) {
        duty = 0;
    } else if (duty > PWM_DUTY_MAX) {
        duty = PWM_DUTY_MAX;
    }

    return (uint32_t)duty;
}


// ---------------------------------------------------------------
// Callback генерации синусоиды.
//
// Вызывается каждые SINE_SAMPLE_PERIOD_US микросекунд.
// ---------------------------------------------------------------

static void sine_timer_callback(void *arg) {
    (void)arg;

    if (xSemaphoreTake(s_ledc_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    if (s_mode == OUTPUT_MODE_SINE) {

        // Получаем индекс следующего значения синуса.
        uint8_t index = (uint8_t)(s_phase_accumulator >> 24);

        int16_t sine_value = s_sine_table[index];

        // Переходим к следующей фазе.
        s_phase_accumulator += s_phase_increment;

        // Обновляем все инициализированные каналы.
        for (unsigned int i = 0; i < PWM_CHANNEL_COUNT; ++i) {

            if (!s_channel_initialized[i]) {
                continue;
            }

            uint32_t duty = calculate_sine_duty(
                sine_value,
                s_sine_amplitude[i]
            );

            esp_err_t err = write_channel_duty(
                (ledc_channel_t)i,
                duty
            );

            if (err != ESP_OK && !s_sine_error_logged) {
                ESP_LOGE(
                    TAG,
                    "Ошибка обновления синусоидального PWM: %s",
                    esp_err_to_name(err)
                );

                s_sine_error_logged = true;
            }
        }
    }

    xSemaphoreGive(s_ledc_mutex);
}


// ---------------------------------------------------------------
// Восстановление обычного ШИМ.
//
// Вызывается при переключении из SINE в PWM.
// ---------------------------------------------------------------

static esp_err_t restore_pwm_locked(void) {

    esp_err_t err = ledc_set_freq(
        LEDC_LOW_SPEED_MODE,
        PWM_TIMER,
        s_pwm_frequency_hz
    );

    if (err != ESP_OK) {
        return err;
    }

    for (unsigned int i = 0; i < PWM_CHANNEL_COUNT; ++i) {

        if (!s_channel_initialized[i]) {
            continue;
        }

        err = write_channel_duty(
            (ledc_channel_t)i,
            s_pwm_duty[i]
        );

        if (err != ESP_OK) {
            return err;
        }
    }

    return ESP_OK;
}


// ---------------------------------------------------------------
// Инициализация общего таймера и PWM-канала.
// Оба канала используют один таймер.
// ---------------------------------------------------------------

void pwm_init(int pin, ledc_channel_t channel) {

    unsigned int index = (unsigned int)channel;

    if (index >= PWM_CHANNEL_COUNT) {
        ESP_LOGE(TAG, "Некорректный LEDC-канал");
        return;
    }

    if (!s_timer_initialized) {

        s_ledc_mutex = xSemaphoreCreateMutex();

        if (s_ledc_mutex == NULL) {
            ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
        }

        sine_table_init();

        s_phase_increment =
            calculate_phase_increment(s_sine_frequency_hz);

        ledc_timer_config_t timer = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_13_BIT,
            .timer_num = PWM_TIMER,
            .freq_hz = s_pwm_frequency_hz,
            .clk_cfg = LEDC_USE_APB_CLK,
        };

        ESP_ERROR_CHECK(ledc_timer_config(&timer));

        // Создаём программный таймер генерации синусоиды.
        const esp_timer_create_args_t timer_args = {
            .callback = sine_timer_callback,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "sine_pwm",
        };

        ESP_ERROR_CHECK(esp_timer_create(
            &timer_args,
            &s_sine_timer
        ));

        s_timer_initialized = true;
    }

    ledc_channel_config_t ch_config = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = channel,
        .timer_sel = PWM_TIMER,
        .intr_type = LEDC_INTR_DISABLE,
        .gpio_num = pin,
        .duty = 0,
        .hpoint = 0,
    };

    ESP_ERROR_CHECK(ledc_channel_config(&ch_config));

    s_channel_initialized[index] = true;

    s_pwm_duty[index] = 0;
    s_sine_amplitude[index] = 0;
}


// ---------------------------------------------------------------
// Обработчик изменения duty одного канала.
//
// В режиме PWM непосредственно устанавливает duty.
// В режиме SINE изменяет амплитуду синусоиды.
// ---------------------------------------------------------------

static esp_err_t set_channel_duty_from_request(
    httpd_req_t *req,
    ledc_channel_t channel,
    const char *log_tag
) {
    char query[32];
    char param[8];

    if (
        httpd_req_get_url_query_str(
            req,
            query,
            sizeof(query)
        ) != ESP_OK ||
        httpd_query_key_value(
            query,
            "val",
            param,
            sizeof(param)
        ) != ESP_OK
    ) {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Missing val parameter"
        );

        return ESP_OK;
    }

    char *end = NULL;

    long value = strtol(param, &end, 10);

    if (
        end == param ||
        *end != '\0' ||
        value < 0 ||
        value > 255
    ) {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "val must be 0..255"
        );

        return ESP_OK;
    }

    unsigned int index = (unsigned int)channel;

    if (index >= PWM_CHANNEL_COUNT) {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Invalid channel"
        );

        return ESP_OK;
    }

    // Сохраняем инверсию из исходной реализации.
    int inverted_value = 255 - (int)value;

    uint32_t duty = scale_duty_8_to_13(inverted_value);

    if (xSemaphoreTake(s_ledc_mutex, portMAX_DELAY) != pdTRUE) {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Mutex error"
        );

        return ESP_OK;
    }

    esp_err_t err = ESP_OK;

    // Сохраняем значение для последующего возврата в PWM.
    s_pwm_duty[index] = duty;

    // В синусоидальном режиме duty задаёт амплитуду.
    s_sine_amplitude[index] = duty;

    if (s_mode == OUTPUT_MODE_PWM) {
        err = write_channel_duty(channel, duty);
    }

    xSemaphoreGive(s_ledc_mutex);

    if (err != ESP_OK) {
        ESP_LOGE(
            log_tag,
            "Не удалось установить duty: %s",
            esp_err_to_name(err)
        );

        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Failed to update PWM duty"
        );

        return ESP_OK;
    }

    ESP_LOGI(
        log_tag,
        "Установлено значение: input=%ld, duty=%lu",
        value,
        (unsigned long)duty
    );

    httpd_resp_sendstr(req, "OK");

    return ESP_OK;
}


// ---------------------------------------------------------------
// Первый канал GPIO3.
// ---------------------------------------------------------------

esp_err_t led_get_handler(httpd_req_t *req) {
    return set_channel_duty_from_request(
        req,
        LEDC_CHANNEL_0,
        "PWM0"
    );
}


// ---------------------------------------------------------------
// Второй канал GPIO10.
// ---------------------------------------------------------------

esp_err_t pwm_get_handler(httpd_req_t *req) {
    return set_channel_duty_from_request(
        req,
        LEDC_CHANNEL_1,
        "PWM1"
    );
}


// ---------------------------------------------------------------
// Обработчик изменения частоты.
//
// В режиме PWM меняет частоту несущего ШИМ.
// В режиме SINE меняет частоту синусоиды.
// ---------------------------------------------------------------

esp_err_t frequency_get_handler(httpd_req_t *req) {

    char query[40];
    char param[12];

    if (
        httpd_req_get_url_query_str(
            req,
            query,
            sizeof(query)
        ) != ESP_OK ||
        httpd_query_key_value(
            query,
            "freq",
            param,
            sizeof(param)
        ) != ESP_OK
    ) {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Missing freq parameter"
        );

        return ESP_OK;
    }

    char *end = NULL;

    unsigned long frequency = strtoul(param, &end, 10);

    if (end == param || *end != '\0') {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Invalid frequency"
        );

        return ESP_OK;
    }

    if (xSemaphoreTake(s_ledc_mutex, portMAX_DELAY) != pdTRUE) {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Mutex error"
        );

        return ESP_OK;
    }

    esp_err_t err = ESP_OK;

    if (s_mode == OUTPUT_MODE_SINE) {

        // Частота самой синусоиды.
        if (
            frequency < SINE_MIN_FREQUENCY_HZ ||
            frequency > SINE_MAX_FREQUENCY_HZ
        ) {
            xSemaphoreGive(s_ledc_mutex);

            httpd_resp_send_err(
                req,
                HTTPD_400_BAD_REQUEST,
                "Sine frequency must be 1..50 Hz"
            );

            return ESP_OK;
        }

        s_sine_frequency_hz = (uint32_t)frequency;

        s_phase_increment =
            calculate_phase_increment(s_sine_frequency_hz);

        ESP_LOGI(
            TAG,
            "Частота синусоиды: %lu Hz",
            frequency
        );

    } else {

        // Частота обычного ШИМ.
        if (
            frequency < PWM_MIN_FREQUENCY_HZ ||
            frequency > PWM_MAX_FREQUENCY_HZ
        ) {
            xSemaphoreGive(s_ledc_mutex);

            httpd_resp_send_err(
                req,
                HTTPD_400_BAD_REQUEST,
                "PWM frequency must be 10..9000 Hz"
            );

            return ESP_OK;
        }

        err = ledc_set_freq(
            LEDC_LOW_SPEED_MODE,
            PWM_TIMER,
            (uint32_t)frequency
        );

        if (err == ESP_OK) {
            s_pwm_frequency_hz = (uint32_t)frequency;

            uint32_t actual_frequency = ledc_get_freq(
                LEDC_LOW_SPEED_MODE,
                PWM_TIMER
            );

            ESP_LOGI(
                TAG,
                "Частота PWM: requested=%lu Hz, actual=%lu Hz",
                frequency,
                (unsigned long)actual_frequency
            );
        }
    }

    xSemaphoreGive(s_ledc_mutex);

    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "Не удалось установить частоту: %s",
            esp_err_to_name(err)
        );

        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Failed to set frequency"
        );

        return ESP_OK;
    }

    httpd_resp_sendstr(req, "OK");

    return ESP_OK;
}


// ---------------------------------------------------------------
// Обработчик изменения режима работы.
//
// mode=pwm
// mode=sine
// mode=sine&freq=10
// ---------------------------------------------------------------

esp_err_t mode_get_handler(httpd_req_t *req) {

    char query[64];
    char mode_param[8];
    char freq_param[12];

    if (
        httpd_req_get_url_query_str(
            req,
            query,
            sizeof(query)
        ) != ESP_OK ||
        httpd_query_key_value(
            query,
            "mode",
            mode_param,
            sizeof(mode_param)
        ) != ESP_OK
    ) {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Missing mode parameter"
        );

        return ESP_OK;
    }

    // -----------------------------------------------------------
    // Переключение в режим синусоиды.
    // -----------------------------------------------------------

    if (strcmp(mode_param, "sine") == 0) {

        uint32_t requested_frequency = s_sine_frequency_hz;

        esp_err_t freq_result = httpd_query_key_value(
            query,
            "freq",
            freq_param,
            sizeof(freq_param)
        );

        // Частота может передаваться непосредственно
        // вместе с командой переключения режима.
        if (freq_result == ESP_OK) {

            char *end = NULL;

            unsigned long frequency = strtoul(
                freq_param,
                &end,
                10
            );

            if (
                end == freq_param ||
                *end != '\0' ||
                frequency < SINE_MIN_FREQUENCY_HZ ||
                frequency > SINE_MAX_FREQUENCY_HZ
            ) {
                httpd_resp_send_err(
                    req,
                    HTTPD_400_BAD_REQUEST,
                    "Sine frequency must be 1..50 Hz"
                );

                return ESP_OK;
            }

            requested_frequency = (uint32_t)frequency;

        } else if (freq_result != ESP_ERR_NOT_FOUND) {

            httpd_resp_send_err(
                req,
                HTTPD_400_BAD_REQUEST,
                "Invalid frequency parameter"
            );

            return ESP_OK;
        }

        if (xSemaphoreTake(s_ledc_mutex, portMAX_DELAY) != pdTRUE) {
            httpd_resp_send_err(
                req,
                HTTPD_500_INTERNAL_SERVER_ERROR,
                "Mutex error"
            );

            return ESP_OK;
        }

        bool was_sine = (s_mode == OUTPUT_MODE_SINE);

        // Несущая частота PWM должна оставаться высокой.
        esp_err_t err = ledc_set_freq(
            LEDC_LOW_SPEED_MODE,
            PWM_TIMER,
            PWM_CARRIER_FREQUENCY_HZ
        );

        if (err == ESP_OK) {

            s_sine_frequency_hz = requested_frequency;

            s_phase_increment = calculate_phase_increment(
                s_sine_frequency_hz
            );

            s_phase_accumulator = 0;

            s_mode = OUTPUT_MODE_SINE;

            s_sine_error_logged = false;
        }

        xSemaphoreGive(s_ledc_mutex);

        if (err != ESP_OK) {

            ESP_LOGE(
                TAG,
                "Не удалось настроить несущую частоту: %s",
                esp_err_to_name(err)
            );

            httpd_resp_send_err(
                req,
                HTTPD_500_INTERNAL_SERVER_ERROR,
                "Failed to configure sine mode"
            );

            return ESP_OK;
        }

        // Запускаем генератор только при первом переходе
        // из PWM в SINE.
        if (!was_sine) {

            err = esp_timer_start_periodic(
                s_sine_timer,
                SINE_SAMPLE_PERIOD_US
            );

            if (err != ESP_OK) {

                // Если таймер не удалось запустить,
                // возвращаем устройство в режим PWM.
                xSemaphoreTake(
                    s_ledc_mutex,
                    portMAX_DELAY
                );

                s_mode = OUTPUT_MODE_PWM;

                (void)restore_pwm_locked();

                xSemaphoreGive(s_ledc_mutex);

                ESP_LOGE(
                    TAG,
                    "Не удалось запустить sine timer: %s",
                    esp_err_to_name(err)
                );

                httpd_resp_send_err(
                    req,
                    HTTPD_500_INTERNAL_SERVER_ERROR,
                    "Failed to start sine generator"
                );

                return ESP_OK;
            }
        }

        ESP_LOGI(
            TAG,
            "Режим SINE, frequency=%lu Hz",
            (unsigned long)requested_frequency
        );

        httpd_resp_sendstr(req, "OK");

        return ESP_OK;
    }


    // -----------------------------------------------------------
    // Переключение в обычный режим PWM.
    // -----------------------------------------------------------

    if (strcmp(mode_param, "pwm") == 0) {

        xSemaphoreTake(
            s_ledc_mutex,
            portMAX_DELAY
        );

        bool was_sine = (s_mode == OUTPUT_MODE_SINE);

        xSemaphoreGive(s_ledc_mutex);

        // Останавливаем генерацию синусоиды.
        // Вызываем вне mutex, поскольку callback тоже
        // использует этот mutex.
        if (was_sine) {

            esp_err_t stop_err = esp_timer_stop(s_sine_timer);

            if (
                stop_err != ESP_OK &&
                stop_err != ESP_ERR_INVALID_STATE
            ) {
                ESP_LOGE(
                    TAG,
                    "Ошибка остановки sine timer: %s",
                    esp_err_to_name(stop_err)
                );
            }
        }

        xSemaphoreTake(
            s_ledc_mutex,
            portMAX_DELAY
        );

        s_mode = OUTPUT_MODE_PWM;

        esp_err_t err = restore_pwm_locked();

        xSemaphoreGive(s_ledc_mutex);

        if (err != ESP_OK) {

            ESP_LOGE(
                TAG,
                "Не удалось восстановить PWM: %s",
                esp_err_to_name(err)
            );

            httpd_resp_send_err(
                req,
                HTTPD_500_INTERNAL_SERVER_ERROR,
                "Failed to restore PWM"
            );

            return ESP_OK;
        }

        ESP_LOGI(TAG, "Режим PWM");

        httpd_resp_sendstr(req, "OK");

        return ESP_OK;
    }


    // -----------------------------------------------------------
    // Неизвестный режим.
    // -----------------------------------------------------------

    httpd_resp_send_err(
        req,
        HTTPD_400_BAD_REQUEST,
        "mode must be pwm or sine"
    );

    return ESP_OK;
}
