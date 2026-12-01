#include "app_button.h"
#include "app_comms.h"
#include "app_heartbeat.h"
#include "app_led.h"
#include "app_log.h"
#include "ruuvi_boards.h"
#include "ruuvi_driver_error.h"
#include "ruuvi_interface_flash.h"
#include "ruuvi_interface_power.h"
#include "ruuvi_interface_gpio.h"
#include "ruuvi_interface_gpio_interrupt.h"
#include "ruuvi_interface_log.h"
#include "ruuvi_interface_scheduler.h"
#include "ruuvi_interface_timer.h"
#include "ruuvi_interface_rtc.h"
#include "ruuvi_task_button.h"
#include "ruuvi_task_flash.h"
#include "ruuvi_interface_yield.h"
#include <string.h>

/**
 * @addtogroup app_button
 */
/** @{ */
/**
 * @file app_button.c
 * @author Otso Jousimaa <otso@ojousima.net>
 * @date 2020-02-12
 * @copyright Ruuvi Innovations Ltd, license BSD-3-Clause.
 */

/* Separate FDS file: never use raw flash addresses. Each record is updated
 * atomically by FDS. Verify the record after the asynchronous write.
 */
#define EVENTTAG_FILE 0xE7U
static uint32_t m_eventtag_count;
static bool m_storage_ready;
static uint32_t m_utc_base;
static uint64_t m_utc_uptime_ms;
#if defined(CEEDLING)
static eventtag_event_t m_test_history[EVENTTAG_HISTORY_CAPACITY];
#endif

uint32_t eventtag_event_count (void)
{
    return m_eventtag_count;
}

bool eventtag_time_valid (void)
{
    return m_utc_base != 0U;
}

bool eventtag_time_set (uint32_t utc_s)
{
    if (utc_s < 1577836800UL || utc_s > 4102444799UL)
    {
        return false;
    }

    m_utc_uptime_ms = ri_rtc_millis();
    m_utc_base = utc_s;
    return true;
}

static uint16_t eventtag_slot (uint32_t sequence)
{
    return (uint16_t) ( ( (sequence - 1U) % EVENTTAG_HISTORY_CAPACITY) + 1U);
}

rd_status_t eventtag_storage_init (void)
{
    m_utc_base = 0U;
    m_eventtag_count = 0U;
#if defined(CEEDLING)
    memset (m_test_history, 0, sizeof (m_test_history));
#elif RT_FLASH_ENABLED

    for (uint16_t slot = 1U; slot <= EVENTTAG_HISTORY_CAPACITY; ++slot)
    {
        eventtag_event_t event = {0};
        const rd_status_t status = rt_flash_load (EVENTTAG_FILE, slot, &event, sizeof (event));

        if (RD_SUCCESS == status)
        {
            if (event.sequence != 0U && eventtag_slot (event.sequence) == slot
                    && event.sequence > m_eventtag_count)
            {
                m_eventtag_count = event.sequence;
            }
        }
        else if (RD_ERROR_NOT_FOUND != status)
        {
            m_storage_ready = false;
            return status;
        }
    }

#else
    return RD_ERROR_NOT_ENABLED;
#endif
    m_storage_ready = true;
    return RD_SUCCESS;
}

bool eventtag_event_get (uint32_t sequence, eventtag_event_t * event)
{
    if (NULL == event || 0U == sequence || sequence > m_eventtag_count
            || m_eventtag_count - sequence >= EVENTTAG_HISTORY_CAPACITY)
    {
        return false;
    }

#if defined(CEEDLING)
    *event = m_test_history[eventtag_slot (sequence) - 1U];
#elif RT_FLASH_ENABLED

    if (RD_SUCCESS != rt_flash_load (EVENTTAG_FILE, eventtag_slot (sequence),
                                     event, sizeof (*event)))
    {
        return false;
    }

#else
    return false;
#endif
    return event->sequence == sequence;
}

#if RB_BUTTONS_NUMBER

static bool eventtag_store (uint64_t uptime_ms)
{
    if (!m_storage_ready || m_eventtag_count == UINT32_MAX)
    {
        return false;
    }

    eventtag_event_t event = {0};
    event.uptime_ms = uptime_ms;
    event.sequence = m_eventtag_count + 1U;

    if (eventtag_time_valid() && uptime_ms >= m_utc_uptime_ms)
    {
        const uint64_t utc = (uint64_t) m_utc_base + (uptime_ms - m_utc_uptime_ms) / 1000U;

        if (utc <= UINT32_MAX) { event.utc_s = (uint32_t) utc; }
    }

#if defined(CEEDLING)
    m_test_history[eventtag_slot (event.sequence) - 1U] = event;
#elif RT_FLASH_ENABLED

    while (rt_flash_busy()) { ri_yield(); }

    const rd_status_t status = rt_flash_store (EVENTTAG_FILE, eventtag_slot (event.sequence),
                               &event, sizeof (event));

    if (RD_SUCCESS != status) { return false; }

    while (rt_flash_busy()) { ri_yield(); }

    eventtag_event_t verify = {0};

    if (RD_SUCCESS != rt_flash_load (EVENTTAG_FILE, eventtag_slot (event.sequence),
                                     &verify, sizeof (verify))
            || verify.sequence != event.sequence || verify.utc_s != event.utc_s
            || verify.uptime_ms != event.uptime_ms)
    {
        m_storage_ready = false;
        return false;
    }

#else
    return false;
#endif
    m_eventtag_count = event.sequence;
    return true;
}

static bool m_eventtag_pressed;
static uint64_t m_eventtag_press_ms;

static void eventtag_button_edge (bool activated)
{
    const uint64_t now = ri_rtc_millis();

    if (activated)
    {
        if (!m_eventtag_pressed)
        {
            m_eventtag_pressed = true;
            m_eventtag_press_ms = now;
        }
    }
    else if (m_eventtag_pressed)
    {
        m_eventtag_pressed = false;
        const uint64_t duration = now - m_eventtag_press_ms;

        if (duration >= 30U && duration < APP_BUTTON_LONG_PRESS_TIME_MS
                && m_eventtag_count < UINT32_MAX)
        {
            if (eventtag_store (m_eventtag_press_ms))
            {
                ri_log (RI_LOG_LEVEL_INFO, "EventTag: button event recorded\r\n");
            }
            else
            {
                ri_log (RI_LOG_LEVEL_INFO, "EventTag: storage failed\r\n");
                app_led_error_signal (true);
            }
        }
    }
}


#ifndef CEEDLING
static
#endif
ri_timer_id_t m_button_timer;

#ifndef CEEDLING
typedef struct
{
    unsigned int factory_reset : 1; //!< Button should do a factory reset.
} button_action_t;
#endif
#ifndef CEEDLING
static
#endif
button_action_t m_button_action;

static inline void LOG (const char * const msg)
{
    ri_log (RI_LOG_LEVEL_INFO, msg);
}

#ifndef CEEDLING
static
#endif
void factory_reset (void * p_event_data, uint16_t event_size)
{
    app_heartbeat_stop();
    /* Preserve EventTag records when entering DFU. */
    // Execution stops here normally
    ri_power_enter_bootloader();
    // Reset on fail to enter BL
    ri_power_reset();
}

#ifndef CEEDLING
static
#endif
void button_timer_handler_isr (void * p_context)
{
    button_action_t * p_action = (button_action_t *) p_context;
    rd_status_t err_code = RD_SUCCESS;

    if (p_action->factory_reset)
    {
        err_code |= ri_scheduler_event_put (NULL, 0, &factory_reset);
    }

    RD_ERROR_CHECK (err_code, RD_SUCCESS);
}

// Find which button was pressed
#ifndef CEEDLING
static
#endif
ri_gpio_slope_t get_activation (const ri_gpio_evt_t * const evt)
{
    size_t ii;
    const ri_gpio_id_t buttons[] = RB_BUTTONS_LIST;
    const ri_gpio_state_t states[] = RB_BUTTONS_ACTIVE_STATE;
    ri_gpio_slope_t activation;

    for (ii = 0; (ii < RB_BUTTONS_NUMBER) && (buttons[ii] != evt->pin); ii++) {};

    if (ii < RB_BUTTONS_NUMBER)
    {
        activation = (states[ii] == RI_GPIO_HIGH) ? RI_GPIO_SLOPE_LOTOHI : //-V547
                     RI_GPIO_SLOPE_HITOLO;
    }
    else
    {
        activation = RI_GPIO_SLOPE_UNKNOWN;
    }

    return activation;
}

static void handle_enable_config_button (const bool activated)
{
    if (activated)
    {
        LOG ("Config button pressed\r\n");
        m_button_action.factory_reset = 1;
        // Disable activity led to not turn off the button indication led.
        app_led_interaction_signal (true);
        ri_timer_stop (m_button_timer);
        ri_timer_start (m_button_timer, APP_BUTTON_LONG_PRESS_TIME_MS, &m_button_action);
    }
    else
    {
        LOG ("Config button released\r\n");
        m_button_action.factory_reset = 0;
        app_led_interaction_signal (false);
        (void) ri_timer_stop (m_button_timer);
        (void) app_comms_configure_next_enable();
    }
}

#ifndef CEEDLING
static
#endif
void button_handler (void * p_event_data, uint16_t event_size)
{
    if ( (NULL != p_event_data) && (sizeof (ri_gpio_evt_t) == event_size))
    {
        const ri_gpio_evt_t * const p_evt = (ri_gpio_evt_t *) p_event_data;
        const ri_gpio_slope_t activation = get_activation (p_evt);

        if (RB_BUTTON_ENABLE_CONFIG == p_evt->pin)
        {
            if (RI_GPIO_SLOPE_UNKNOWN != activation)
            {
                eventtag_button_edge (p_evt->slope == activation);
                handle_enable_config_button (p_evt->slope == activation);
            }
        }
    }
}

#if RB_BUTTONS_NUMBER > 0
#ifndef CEEDLING
static
#endif
void on_button_1_press_isr (const ri_gpio_evt_t evt)
{
    rd_status_t err_code = ri_scheduler_event_put (&evt, sizeof (ri_gpio_evt_t),
                           &button_handler);
    RD_ERROR_CHECK (err_code, ~RD_ERROR_FATAL);
}
#endif

#if RB_BUTTONS_NUMBER > 1
#ifndef CEEDLING
static
#endif
void on_button_2_press_isr (const ri_gpio_evt_t evt)
{
    rd_status_t err_code = ri_scheduler_event_put (&evt, sizeof (ri_gpio_evt_t),
                           &button_handler);
    RD_ERROR_CHECK (err_code, ~RD_ERROR_FATAL);
}
#endif

#if RB_BUTTONS_NUMBER > 2
#ifndef CEEDLING
static
#endif
void on_button_3_press_isr (const ri_gpio_evt_t evt)
{
    rd_status_t err_code = ri_scheduler_event_put (&evt, sizeof (ri_gpio_evt_t),
                           &button_handler);
    RD_ERROR_CHECK (err_code, ~RD_ERROR_FATAL);
}
#endif

#if RB_BUTTONS_NUMBER > 3
#ifndef CEEDLING
static
#endif
void on_button_4_press_isr (const ri_gpio_evt_t evt)
{
    rd_status_t err_code = ri_scheduler_event_put (&evt, sizeof (ri_gpio_evt_t),
                           &button_handler);
    RD_ERROR_CHECK (err_code, ~RD_ERROR_FATAL);
}
#endif

/** @brief List of buttons to initialize. */
static const ri_gpio_id_t button_pins[] = RB_BUTTONS_LIST;
/** @brief GPIO states when button is considered active */
static const ri_gpio_state_t button_active[] = RB_BUTTONS_ACTIVE_STATE;
/** @brief Function callbacks on button presses. - TODO: Generalise for multiple buttons */
static const rt_button_fp_t app_button_handlers[RB_BUTTONS_NUMBER] =
{
#if RB_BUTTONS_NUMBER > 0
    & on_button_1_press_isr,
#endif
#if RB_BUTTONS_NUMBER > 1
    & on_button_2_press_isr,
#endif
#if RB_BUTTONS_NUMBER > 2
    & on_button_3_press_isr,
#endif
#if RB_BUTTONS_NUMBER > 3
    & on_button_4_press_isr,
#endif
};

#ifndef CEEDLING
static
#endif
rt_button_init_t m_init_data =
{
    .p_button_pins = button_pins,
    .p_button_active = button_active,
    .p_button_handlers = app_button_handlers,
    .num_buttons = RB_BUTTONS_NUMBER
};

/**
 * @brief Initialize buttons.
 *
 * After initialization buttons are powered if needed and
 * the callback defined at app_button.c is called on activation.
 *
 * @retval RD_SUCCESS if buttons were initialized
 * @retval RD_ERROR_INVALID_STATE if RI_GPIO or RI_GPIO_INTERRUPT are not initialized.
 */
rd_status_t app_button_init (void)
{
    rd_status_t err_code = RD_SUCCESS;
#   if RB_BUTTON_PWR_PIN_NUMBER
    ri_gpio_id_t button_pwr_pins[RB_BUTTON_PWR_PIN_NUMBER] = RB_BUTTON_PWR_PINS;

    for (size_t ii = 0; ii < RB_BUTTON_PWR_PIN_NUMBER; ii++)
    {
        err_code |= ri_gpio_configure (button_pwr_pins[ii],
                                       RI_GPIO_MODE_OUTPUT_HIGHDRIVE);
        err_code |= ri_gpio_write (button_pwr_pins[ii], RI_GPIO_HIGH);
    }

#   endif
    err_code |= ri_timer_create (&m_button_timer, RI_TIMER_MODE_SINGLE_SHOT,
                                 &button_timer_handler_isr);
    err_code |= rt_button_init (&m_init_data);
    return err_code;
}

#else
rd_status_t app_button_init (void)
{
    return RD_SUCCESS;
}
#endif

/** @} */
