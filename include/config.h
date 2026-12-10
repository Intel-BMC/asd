/*
Copyright (c) 2023, Intel Corporation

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

#ifndef __CONFIG_H_
#define __CONFIG_H_

#include "asd_common.h"

typedef enum
{
    JTAG_DRIVER_MODE_SOFTWARE = 0,
    JTAG_DRIVER_MODE_HARDWARE = 1
} JTAG_DRIVER_MODE;

typedef enum
{
    ASD_CHAIN_TYPE_JTAG = 0,
    ASD_CHAIN_TYPE_FTDI
} ASD_CHAIN_TYPE;

typedef struct jtag_config
{
    // use HW or SW jtag driver.
    JTAG_DRIVER_MODE mode;
    JTAG_CHAIN_SELECT_MODE chain_mode;
    ASD_CHAIN_TYPE chains_type[MAX_SCAN_CHAINS];
    bool xdp_fail_enable;
} jtag_config;

typedef struct spp_config
{
    bool bulk_send_enable;
    bool bulk_response_enable;
} spp_config;

// FTDI VID/PID/Channel/Divisor/Description configuration source, highest
// priority first. A source may only overwrite a chain's values if that
// chain currently holds an equal or lower priority source.
typedef enum
{
    FTDI_CONFIG_SOURCE_NONE = 0,
    FTDI_CONFIG_SOURCE_XML,
    FTDI_CONFIG_SOURCE_DBUS,
    FTDI_CONFIG_SOURCE_HANDLER,
    FTDI_CONFIG_SOURCE_APP_PARAM
} ftdi_config_source;

typedef struct ftdi_chain_config
{
    bool configured;
    uint16_t vid;
    uint16_t pid;
    uint8_t channel;
    uint32_t devices;
    uint32_t clock_divisor;
    unsigned char description[20];
    unsigned char serial[20];
    ftdi_config_source source;
} ftdi_chain_config;

#define DEFAULT_VID 0x0403
#define DEFAULT_PID 0x6010
#define DEFAULT_INTERFACE 1
#define DEFAULT_CLOCK_DIVISOR 4
#define DEFAULT_DEVICES 1
#define DEFAULT_DESCRIPTION ""

typedef struct bus_config
{
    bool enable_i2c;
    bool enable_i3c;
    bool enable_spp;
    uint8_t default_bus;
    bus_config_type bus_config_type[MAX_IxC_BUSES + MAX_SPP_BUSES];
    uint8_t bus_config_map[MAX_IxC_BUSES + MAX_SPP_BUSES];
    ftdi_chain_config ftdi_chains[MAX_SCAN_CHAINS];
} bus_config;

#define ASD_PIN_CFG_STR_SIZE 40

typedef enum
{
    ASD_PIN_ACTIVE_LOW_UNSET = 0,
    ASD_PIN_ACTIVE_LOW_FALSE,
    ASD_PIN_ACTIVE_LOW_TRUE
} asd_pin_active_low;

// Pin settings equivalent to the entity-manager ASD PinName/PinType/
// PinDirection/PinEdge/PinActiveLow properties. String values use the same
// names as the dbus config (e.g. "PIN_GPIOD", "GPIO_DIRECTION_IN").
// Empty strings / ASD_PIN_ACTIVE_LOW_UNSET leave the field unchanged.
typedef struct asd_pin_config
{
    char pin[ASD_PIN_CFG_STR_SIZE]; // e.g. "BMC_CPU_PWRGD", empty = unused
    char name[ASD_PIN_CFG_STR_SIZE];
    char type[ASD_PIN_CFG_STR_SIZE];
    char direction[ASD_PIN_CFG_STR_SIZE];
    char edge[ASD_PIN_CFG_STR_SIZE];
    asd_pin_active_low active_low;
} asd_pin_config;

typedef struct chain_select_delay_config
{
    bool set;
    uint32_t us;
} chain_select_delay_config;

typedef struct config
{
    jtag_config jtag;
    spp_config spp;
    remote_logging_config remote_logging;
    IPC_LogType ipc_asd_log_map[6];
    bus_config buscfg;
    timeout_config timecfg;
    asd_pin_config pins[NUM_GPIOS];
    chain_select_delay_config chain_select_delay;
} config;

STATUS set_config_defaults(config* config, const bus_options* opt, const timeout_config* tmo_cfg);

#endif // __CONFIG_H_
