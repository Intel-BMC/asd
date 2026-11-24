/*
Copyright (c) 2026, Intel Corporation

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

    * Redistributions of source code must retain the above copyright notice,
      this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above copyright
      notice, this list of conditions and the following disclaimer in the
      documentation and/or other materials provided with the distribution.
    * Neither the name of Intel Corporation nor the names of its contributors
      may be used to endorse or promote products derived from this software
      without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include "ftdi_gpio.h"

#include <string.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "logging.h"

// FTDI_DISABLED is defined by target/CMakeLists.txt when FTDI_SUPPORT is OFF,
// i.e. the recipe has not added libftdi to DEPENDS yet. In that case none of
// the real libftdi-backed code below is compiled; see the bottom of this
// file for the disabled implementation.
#ifndef FTDI_DISABLED

static const ASD_LogStream stream = ASD_LogStream_MPSSE;
static const ASD_LogOption option = ASD_LogOption_None;

extern const unsigned char SET_LOW_BYTE_DATA_BITS_CMD;
extern const unsigned char GET_LOW_BYTE_DATA_BITS_CMD;
extern const unsigned char SEND_ANSWER_BACK_IMMEDIATELY_CMD;

STATUS ftdi_gpio_init(Target_Control_Handle* state, FTDI_Handler* ftdi_handler)
{
    if (!state || !ftdi_handler)
        return ST_ERR;

    state->ftdi_handler = ftdi_handler;
    ftdi_handler->ftdi_gpio.last_state = 0;
    ftdi_handler->ftdi_gpio.polling = false;
    ftdi_handler->ftdi_gpio.timer_fd = -1;

    for (int i = 0; i < NUM_GPIOS; i++)
        ftdi_handler->ftdi_gpio.pin_map[i] = -1;

    // Create timerfd for periodic GPIO polling
    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    if (tfd < 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed to create FTDI GPIO timerfd");
        return ST_ERR;
    }
    ftdi_handler->ftdi_gpio.timer_fd = tfd;

    return ST_OK;
}

STATUS ftdi_gpio_map_pin(Target_Control_Handle* state,
                         Target_Control_GPIOS gpio_id, int ftdi_bit)
{
    if (!state || gpio_id >= NUM_GPIOS)
        return ST_ERR;

    if (ftdi_bit < FTDI_GPIO_PIN_MIN || ftdi_bit > FTDI_GPIO_PIN_MAX)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI GPIO bit %d out of range [%d-%d]",
                ftdi_bit, FTDI_GPIO_PIN_MIN, FTDI_GPIO_PIN_MAX);
        return ST_ERR;
    }

    FTDI_Handler* ftdi_handler = state->ftdi_handler;
    if (!ftdi_handler || !ftdi_handler->active_chain)
        return ST_ERR;

    ftdi_handler->ftdi_gpio.pin_map[gpio_id] = ftdi_bit;
    state->gpios[gpio_id].type = PIN_FTDI;
    state->gpios[gpio_id].read = (TargetReadFunctionPtr)read_ftdi_pin;
    state->gpios[gpio_id].write = (TargetWriteFunctionPtr)write_ftdi_pin;

    // Set direction bit on the FTDI device
    FTDI_Device* dev = &ftdi_handler->active_chain->ftdi;
    uint8_t mask = (1 << ftdi_bit);

    if (state->gpios[gpio_id].direction == GPIO_DIRECTION_IN)
        dev->dwSavedLowPinsDirection &= ~mask;
    else
        dev->dwSavedLowPinsDirection |= mask;

    // Apply direction to hardware
    AddByteToOutputBuffer(dev, SET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(dev, dev->dwSavedLowPinsValue & 0xFF, false);
    AddByteToOutputBuffer(dev, dev->dwSavedLowPinsDirection & 0xFF, false);
    SendBytesToDevice(dev);

    ftdi_handler->ftdi_gpio.polling = true;

    // Arm the timerfd if not already running
    if (ftdi_handler->ftdi_gpio.timer_fd >= 0)
    {
        struct itimerspec its = {
            .it_interval = { .tv_sec = 0,
                             .tv_nsec = FTDI_GPIO_POLL_INTERVAL_MS * 1000000L },
            .it_value    = { .tv_sec = 0,
                             .tv_nsec = FTDI_GPIO_POLL_INTERVAL_MS * 1000000L }
        };
        timerfd_settime(ftdi_handler->ftdi_gpio.timer_fd, 0, &its, NULL);
    }

    ASD_log(ASD_LogLevel_Info, stream, option,
            "Mapped %s to FTDI ADBUS%d (%s)",
            state->gpios[gpio_id].name, ftdi_bit,
            (state->gpios[gpio_id].direction == GPIO_DIRECTION_IN) ? "input" : "output");

    return ST_OK;
}

STATUS read_ftdi_pin(Target_Control_Handle* state, int pin, int* value)
{
    if (!state || !value || pin < 0 || pin >= NUM_GPIOS)
        return ST_ERR;

    FTDI_Handler* ftdi_handler = state->ftdi_handler;
    if (!ftdi_handler || !ftdi_handler->active_chain)
        return ST_ERR;

    int ftdi_bit = ftdi_handler->ftdi_gpio.pin_map[pin];
    if (ftdi_bit < 0)
        return ST_ERR;

    FTDI_Device* dev = &ftdi_handler->active_chain->ftdi;

    // Send read low-byte command + immediate flush
    AddByteToOutputBuffer(dev, GET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(dev, SEND_ANSWER_BACK_IMMEDIATELY_CMD, false);
    SendBytesToDevice(dev);

    // Read one byte back
    unsigned char rx = 0;
    int rd = ftdi_read_data(dev->ftdi_ctx, &rx, 1);
    if (rd < 1)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI GPIO read failed (bit %d)", ftdi_bit);
        return ST_ERR;
    }

    int raw = (rx >> ftdi_bit) & 1;
    *value = state->gpios[pin].active_low ? !raw : raw;

    return ST_OK;
}

STATUS write_ftdi_pin(Target_Control_Handle* state, int pin, int value)
{
    if (!state || pin < 0 || pin >= NUM_GPIOS)
        return ST_ERR;

    FTDI_Handler* ftdi_handler = state->ftdi_handler;
    if (!ftdi_handler || !ftdi_handler->active_chain)
        return ST_ERR;

    int ftdi_bit = ftdi_handler->ftdi_gpio.pin_map[pin];
    if (ftdi_bit < 0)
        return ST_ERR;

    FTDI_Device* dev = &ftdi_handler->active_chain->ftdi;
    uint8_t mask = (1 << ftdi_bit);

    // Apply active_low inversion
    int raw = state->gpios[pin].active_low ? !value : value;

    if (raw)
        dev->dwSavedLowPinsValue |= mask;
    else
        dev->dwSavedLowPinsValue &= ~mask;

    AddByteToOutputBuffer(dev, SET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(dev, dev->dwSavedLowPinsValue & 0xFF, false);
    AddByteToOutputBuffer(dev, dev->dwSavedLowPinsDirection & 0xFF, false);
    STATUS status = SendBytesToDevice(dev);

    ASD_log(ASD_LogLevel_Debug, stream, option,
            "FTDI GPIO write: ADBUS%d = %d (raw=%d)", ftdi_bit, value, raw);

    return status;
}

STATUS ftdi_gpio_poll(Target_Control_Handle* state, ASD_EVENT* event)
{
    if (!state || !event || !state->ftdi_handler ||
        !state->ftdi_handler->ftdi_gpio.polling)
        return ST_ERR;

    FTDI_Handler* ftdi_handler = state->ftdi_handler;

    // Drain the timerfd
    if (ftdi_handler->ftdi_gpio.timer_fd >= 0)
    {
        uint64_t expirations;
        read(ftdi_handler->ftdi_gpio.timer_fd, &expirations, sizeof(expirations));
    }

    if (!ftdi_handler->active_chain)
        return ST_ERR;

    FTDI_Device* dev = &ftdi_handler->active_chain->ftdi;

    // Read current low-byte state
    AddByteToOutputBuffer(dev, GET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(dev, SEND_ANSWER_BACK_IMMEDIATELY_CMD, false);
    SendBytesToDevice(dev);

    unsigned char rx = 0;
    int rd = ftdi_read_data(dev->ftdi_ctx, &rx, 1);
    if (rd < 1)
        return ST_ERR;

    uint8_t changed = rx ^ ftdi_handler->ftdi_gpio.last_state;
    ftdi_handler->ftdi_gpio.last_state = rx;

    if (changed == 0)
    {
        *event = ASD_EVENT_NONE;
        return ST_OK;
    }

    // Check each mapped input pin for edges
    for (int i = 0; i < NUM_GPIOS; i++)
    {
        int bit = ftdi_handler->ftdi_gpio.pin_map[i];
        if (bit < 0)
            continue;
        if (state->gpios[i].direction != GPIO_DIRECTION_IN)
            continue;
        if (!(changed & (1 << bit)))
            continue;

        // Edge detected on this pin — invoke its handler
        if (state->gpios[i].handler)
        {
            ASD_EVENT pin_event = ASD_EVENT_NONE;
            state->gpios[i].handler(state, &pin_event);
            if (pin_event != ASD_EVENT_NONE)
            {
                *event = pin_event;
                return ST_OK;
            }
        }
    }

    *event = ASD_EVENT_NONE;
    return ST_OK;
}

STATUS ftdi_gpio_deinit(Target_Control_Handle* state)
{
    if (!state)
        return ST_ERR;

    FTDI_Handler* ftdi_handler = state->ftdi_handler;
    if (ftdi_handler != NULL)
    {
        if (ftdi_handler->ftdi_gpio.timer_fd >= 0)
            close(ftdi_handler->ftdi_gpio.timer_fd);

        ftdi_handler->ftdi_gpio.timer_fd = -1;
        ftdi_handler->ftdi_gpio.polling = false;
        ftdi_handler->ftdi_gpio.last_state = 0;
        for (int i = 0; i < NUM_GPIOS; i++)
            ftdi_handler->ftdi_gpio.pin_map[i] = -1;
    }
    state->ftdi_handler = NULL;

    return ST_OK;
}

int ftdi_gpio_get_poll_fd(Target_Control_Handle* state)
{
    if (!state || !state->ftdi_handler ||
        !state->ftdi_handler->ftdi_gpio.polling)
        return -1;
    return state->ftdi_handler->ftdi_gpio.timer_fd;
}

#else // FTDI_DISABLED

// No real libftdi access is available, so every GPIO operation just fails.

STATUS ftdi_gpio_init(Target_Control_Handle* state, FTDI_Handler* ftdi_handler)
{
    (void)state;
    (void)ftdi_handler;
    return ST_ERR;
}

STATUS ftdi_gpio_map_pin(Target_Control_Handle* state,
                         Target_Control_GPIOS gpio_id, int ftdi_bit)
{
    (void)state;
    (void)gpio_id;
    (void)ftdi_bit;
    return ST_ERR;
}

STATUS read_ftdi_pin(Target_Control_Handle* state, int pin, int* value)
{
    (void)state;
    (void)pin;
    (void)value;
    return ST_ERR;
}

STATUS write_ftdi_pin(Target_Control_Handle* state, int pin, int value)
{
    (void)state;
    (void)pin;
    (void)value;
    return ST_ERR;
}

STATUS ftdi_gpio_poll(Target_Control_Handle* state, ASD_EVENT* event)
{
    (void)state;
    (void)event;
    return ST_ERR;
}

STATUS ftdi_gpio_deinit(Target_Control_Handle* state)
{
    (void)state;
    return ST_ERR;
}

int ftdi_gpio_get_poll_fd(Target_Control_Handle* state)
{
    (void)state;
    return -1;
}

#endif // FTDI_DISABLED
