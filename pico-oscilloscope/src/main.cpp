#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/util/queue.h"

#include "hardware/adc.h"
#include "hardware/dma.h"
#include "hardware/irq.h"

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

// GPIO26 is ADC0 on Raspberry Pi Pico / RP2040.
#define ADC_GPIO 26

// Number of ADC samples captured by one DMA transfer.
#define BUFFER_SIZE 128

// Number of DMA buffers shared between the capture and processing cores.
#define DMA_BUFFER_COUNT 16

// Three consecutive buffers are kept for a centered 3-point moving average.
#define HISTORY_BUFFER_COUNT 3

// Initial sample rate. Keep this modest while sending text over USB CDC.
#define SAMPLE_RATE_HZ 1000u
#define ADC_CLOCK_HZ 48000000u

#define INVALID_BUFFER_ID 0xFFu

#if BUFFER_SIZE < 2
#error "BUFFER_SIZE must be at least 2"
#endif

#if DMA_BUFFER_COUNT < 2 || DMA_BUFFER_COUNT > 255
#error "DMA_BUFFER_COUNT must be in the range 2..255"
#endif

#if HISTORY_BUFFER_COUNT != 3
#error "This centered moving-average implementation requires exactly 3 history buffers"
#endif

#if SAMPLE_RATE_HZ == 0 || SAMPLE_RATE_HZ > 500000u
#error "SAMPLE_RATE_HZ must be in the range 1..500000"
#endif

// -----------------------------------------------------------------------------
// Shared data
// -----------------------------------------------------------------------------

struct BufferMessage {
    uint8_t id;
    uint32_t sequence;
};

// Buffers filled by DMA on core 0 and consumed by core 1.
static uint16_t g_dma_buffers[DMA_BUFFER_COUNT][BUFFER_SIZE];

// Used when the processing core temporarily cannot return a free buffer.
// Samples written here are intentionally discarded.
static uint16_t g_discard_buffer[BUFFER_SIZE];

// Queue of free DMA buffer IDs: core 1 -> core 0 / DMA IRQ.
static queue_t g_free_buffers;

// Queue of completed DMA buffers: core 0 / DMA IRQ -> core 1.
static queue_t g_ready_buffers;

static uint g_dma_channel = 0;
static dma_channel_config g_dma_config;

// These fields are owned by the DMA IRQ handler, which runs on core 0.
static volatile uint8_t g_active_buffer_id = INVALID_BUFFER_ID;
static volatile bool g_active_buffer_valid = false;
static volatile uint32_t g_next_sequence = 0;

// -----------------------------------------------------------------------------
// Core 0: DMA completion interrupt
// -----------------------------------------------------------------------------

static void __isr dma_irq_handler() {
    if (!dma_channel_get_irq0_status(g_dma_channel)) {
        return;
    }

    // Acknowledge this channel's interrupt.
    dma_channel_acknowledge_irq0(g_dma_channel);

    // The sequence advances even if this block was directed to the discard
    // buffer. Core 1 can therefore detect gaps and reset filter history.
    const uint32_t completed_sequence = g_next_sequence++;

    if (g_active_buffer_valid) {
        const BufferMessage completed {
            g_active_buffer_id,
            completed_sequence
        };

        if (!queue_try_add(&g_ready_buffers, &completed)) {
            // This should be rare: the ready queue has room for every DMA
            // buffer. Do not block inside an IRQ handler.
            const uint8_t released_id = g_active_buffer_id;
            (void)queue_try_add(&g_free_buffers, &released_id);
        }
    }

    // Select a free buffer for the next DMA block. If none is available,
    // continue sampling into the discard buffer instead of stalling the ADC.
    uint8_t next_buffer_id = INVALID_BUFFER_ID;
    const bool has_free_buffer =
        queue_try_remove(&g_free_buffers, &next_buffer_id);

    g_active_buffer_valid = has_free_buffer;
    g_active_buffer_id = has_free_buffer
        ? next_buffer_id
        : INVALID_BUFFER_ID;

    uint16_t* next_destination = has_free_buffer
        ? g_dma_buffers[next_buffer_id]
        : g_discard_buffer;

    // Re-arm the same DMA channel for the next block.
    dma_channel_set_write_addr(g_dma_channel, next_destination, false);
    dma_channel_set_trans_count(g_dma_channel, BUFFER_SIZE, true);
}

// -----------------------------------------------------------------------------
// ADC + DMA initialization and capture loop (core 0)
// -----------------------------------------------------------------------------

static void init_adc() {
    adc_init();
    adc_gpio_init(ADC_GPIO);

    // GPIO26 maps to ADC input 0.
    adc_select_input(0);

    // Enable FIFO and its DMA request. Keep samples as 16-bit values; the
    // meaningful ADC result is in the lower 12 bits.
    adc_fifo_setup(
        true,   // Enable FIFO
        true,   // Enable DMA requests
        1,      // DMA request when at least one sample is available
        false,  // Do not insert error flag into FIFO data
        false   // Do not shift samples to 8 bits
    );

    // RP2040 ADC clock is 48 MHz. One conversion takes at least 96 cycles.
    const float divider =
        (static_cast<float>(ADC_CLOCK_HZ) /
         static_cast<float>(SAMPLE_RATE_HZ)) - 1.0f;
    adc_set_clkdiv(divider);

    adc_fifo_drain();
}

static void init_dma() {
    g_dma_channel = dma_claim_unused_channel(true);
    g_dma_config = dma_channel_get_default_config(g_dma_channel);

    channel_config_set_transfer_data_size(
        &g_dma_config,
        DMA_SIZE_16
    );

    channel_config_set_read_increment(&g_dma_config, false);
    channel_config_set_write_increment(&g_dma_config, true);
    channel_config_set_dreq(&g_dma_config, DREQ_ADC);
}

[[noreturn]] static void acquisition_core() {
    uint8_t first_buffer_id = INVALID_BUFFER_ID;

    if (!queue_try_remove(&g_free_buffers, &first_buffer_id)) {
        panic("No initial DMA buffer available");
    }

    g_active_buffer_id = first_buffer_id;
    g_active_buffer_valid = true;

    dma_channel_set_irq0_enabled(g_dma_channel, true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq_handler);
    irq_set_enabled(DMA_IRQ_0, true);

    // Start DMA first. It waits for ADC FIFO DREQ requests.
    dma_channel_configure(
        g_dma_channel,
        &g_dma_config,
        g_dma_buffers[first_buffer_id],
        &adc_hw->fifo,
        BUFFER_SIZE,
        true
    );

    // Start continuous ADC conversions only after DMA is armed.
    adc_run(true);

    // All acquisition work is performed by ADC + DMA + the DMA IRQ.
    while (true) {
        tight_loop_contents();
    }
}

// -----------------------------------------------------------------------------
// Core 1: three-point moving average and USB CDC output
// -----------------------------------------------------------------------------

[[noreturn]] static void processing_core() {
    uint16_t history[HISTORY_BUFFER_COUNT][BUFFER_SIZE] = {};

    // write_pos is the location where the next completed block is copied.
    // After incrementing it, it points to the oldest block in the ring.
    uint8_t write_pos = 0;
    uint8_t history_count = 0;

    uint32_t last_sequence = 0;
    bool have_last_sequence = false;

    while (true) {
        BufferMessage message{};
        queue_remove_blocking(&g_ready_buffers, &message);

        // If one or more DMA blocks were dropped, the blocks in the history
        // ring are no longer adjacent in time. Start the filter history again.
        if (have_last_sequence &&
            message.sequence != static_cast<uint32_t>(last_sequence + 1u)) {
            history_count = 0;
            write_pos = 0;
        }

        last_sequence = message.sequence;
        have_last_sequence = true;

        // Copy the completed DMA block before returning its buffer to core 0.
        memcpy(
            history[write_pos],
            g_dma_buffers[message.id],
            sizeof(history[write_pos])
        );

        const uint8_t released_id = message.id;
        queue_add_blocking(&g_free_buffers, &released_id);

        write_pos = static_cast<uint8_t>(
            (write_pos + 1u) % HISTORY_BUFFER_COUNT
        );

        if (history_count < HISTORY_BUFFER_COUNT) {
            ++history_count;
        }

        // A centered 3-point filter needs a previous, current, and next block.
        if (history_count < HISTORY_BUFFER_COUNT) {
            continue;
        }

        const uint8_t previous_index = write_pos;
        const uint8_t current_index = static_cast<uint8_t>(
            (write_pos + 1u) % HISTORY_BUFFER_COUNT
        );
        const uint8_t next_index = static_cast<uint8_t>(
            (write_pos + 2u) % HISTORY_BUFFER_COUNT
        );

        const uint16_t* previous = history[previous_index];
        const uint16_t* current = history[current_index];
        const uint16_t* next = history[next_index];

        // The middle block is one block behind the most recently received one.
        const uint32_t filtered_block_sequence = message.sequence - 1u;

        for (uint32_t i = 0; i < BUFFER_SIZE; ++i) {
            const uint16_t left = (i == 0)
                ? previous[BUFFER_SIZE - 1]
                : current[i - 1];

            const uint16_t right = (i == BUFFER_SIZE - 1)
                ? next[0]
                : current[i + 1];

            const uint32_t sum =
                static_cast<uint32_t>(left) +
                static_cast<uint32_t>(current[i]) +
                static_cast<uint32_t>(right);

            const uint16_t average = static_cast<uint16_t>(sum / 3u);

            const uint32_t sample_index =
                filtered_block_sequence * BUFFER_SIZE + i;

            // CSV line format expected by web/oscilloscope.html:
            // sample_index,adc_value\n
            printf(
                "%lu,%u\n",
                static_cast<unsigned long>(sample_index),
                static_cast<unsigned>(average)
            );
        }

        // Flush once per block rather than once per individual sample.
        fflush(stdout);
    }
}

// -----------------------------------------------------------------------------
// Entry point
// -----------------------------------------------------------------------------

int main() {
    stdio_init_all();

    if (!queue_init(
            &g_free_buffers,
            sizeof(uint8_t),
            DMA_BUFFER_COUNT)) {
        panic("Failed to initialize free buffer queue");
    }

    if (!queue_init(
            &g_ready_buffers,
            sizeof(BufferMessage),
            DMA_BUFFER_COUNT)) {
        panic("Failed to initialize ready buffer queue");
    }

    // Initially, every DMA buffer is free.
    for (uint8_t id = 0; id < DMA_BUFFER_COUNT; ++id) {
        queue_add_blocking(&g_free_buffers, &id);
    }

    init_adc();
    init_dma();

    // Core 1 handles filtering and USB text output.
    multicore_launch_core1(processing_core);

    // Core 0 owns ADC, DMA, and the DMA completion interrupt.
    acquisition_core();
}
