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

// Code override of the entity-manager "ASD" dbus config object. The example
// below is documentation only; the local config tables are inactive by default.
//
// ASD platform config is resolved in layers, each overriding the previous:
//   1. Defaults       TargetHandler() in target_handler.c
//   2. dbus           entity-manager ASD object (skipped if DBUS_SUPPORT=OFF)
//   3. Code override  this file
//   4. Command line   --pin, -i/-c/-d, --ftdi-buses,
//                     --chain-select-delay
//
// Pins override field by field (empty fields keep the lower layer value).
// A non-empty bus list replaces the lower layer bus list. FTDI entries
// override per scan chain.
//
// With DBUS_SUPPORT=OFF, pins still typed PIN_DBUS after all layers
// (BMC_CPU_PWRGD, POWER_BTN, RESET_BTN by default) become PIN_GPIOD.

#ifndef _PLATFORM_LOCAL_CONFIG_H_
#define _PLATFORM_LOCAL_CONFIG_H_

#include "config.h"

// Example Entity Manager ASD object (dbus):
/*
{
    "BMC_DEBUG_EN_N": {"PinType": "PIN_NONE"},
    "BMC_PWRGD2": {"PinName": "S0_PWROK"},
    "BMC_PWRGD3": {"PinName": "PWRGD_CPU0_AUXPWRGD"},
    "BMC_PWR_DEBUG_N": {"PinType": "PIN_NONE"},
    "BMC_RSMRST_B": {"PinType": "PIN_NONE"},
    "BMC_SYSPWROK": {"PinName": "FM_BMC_CPU_FBRK_OUT_R_N"},
    "BMC_XDP_PRST_IN": {"PinName": "DBP_PRESENT_IN_R2_N"},
    "BusConfig": [
        {"BusNum": 0, "BusType": "BUS_CONFIG_I3C"},
        {"BusNum": 1, "BusType": "BUS_CONFIG_I3C"},
        {"BusNum": 2, "BusType": "BUS_CONFIG_I3C"},
        {"BusNum": 3, "BusType": "BUS_CONFIG_I3C"},
        {"BusNum": 0, "BusType": "BUS_CONFIG_SPP"}
    ],
    "Name": "ASD",
    "Type": "ASD"
}
*/

// ASD object "<PIN>" entries (PinName, PinType, PinDirection, PinEdge,
// PinActiveLow). Pin ids match TARGET_CONTROL_GPIO_STRINGS in
// target_handler.h. Terminate with {{0}}.
// <MODIFY>
static const asd_pin_config PLATFORM_LOCAL_PINS[] = {
    // Example entries corresponding to the Entity Manager object above:
    // {.pin = "BMC_DEBUG_EN_N", .type = "PIN_NONE"},
    // Without dbus, remaining PIN_DBUS pins become PIN_GPIOD and ASD
    // requests a GPIO line by name. For unavailable or unrequestable lines,
    // PIN_NONE skips GPIO setup so startup does not depend on those pins;
    // their reads return 0 and writes do nothing.
    // {.pin = "BMC_CPU_PWRGD", .type = "PIN_NONE"},
    // {.pin = "POWER_BTN", .type = "PIN_NONE"},
    // {.pin = "RESET_BTN", .type = "PIN_NONE"},
    // {.pin = "BMC_PWRGD2", .name = "S0_PWROK"},
    // {.pin = "BMC_PWRGD3", .name = "PWRGD_CPU0_AUXPWRGD"},
    // {.pin = "BMC_PWR_DEBUG_N", .type = "PIN_NONE"},
    // {.pin = "BMC_RSMRST_B", .type = "PIN_NONE"},
    // {.pin = "BMC_SYSPWROK", .name = "FM_BMC_CPU_FBRK_OUT_R_N"},
    // {.pin = "BMC_XDP_PRST_IN", .name = "DBP_PRESENT_IN_R2_N"},
    {{0}}};
// </MODIFY>

typedef struct platform_local_bus
{
    bus_config_type type; // BUS_CONFIG_I2C, BUS_CONFIG_I3C or BUS_CONFIG_SPP
    uint8_t bus;
} platform_local_bus;

// ASD object "BusConfig{N}" entries (BusType, BusNum). The first bus listed
// becomes the default bus. Terminate with {BUS_CONFIG_NOT_ALLOWED, 0}.
// <MODIFY>
static const platform_local_bus PLATFORM_LOCAL_BUSES[] = {
    // Example entries corresponding to the Entity Manager object above:
    // {BUS_CONFIG_I3C, 0},
    // {BUS_CONFIG_I3C, 1},
    // {BUS_CONFIG_I3C, 2},
    // {BUS_CONFIG_I3C, 3},
    // {BUS_CONFIG_SPP, 0},
    {BUS_CONFIG_NOT_ALLOWED, 0}};
// </MODIFY>

typedef struct platform_local_ftdi
{
    unsigned int chain;
    uint16_t vid;
    uint16_t pid;
    uint8_t channel;
    uint32_t clock_divisor;
    const char* description;
} platform_local_ftdi;

// ASD object "FTDIConfig{N}" entries (Chain, VID, PID, Channel, Divisor,
// Description). Listing a chain also marks it as an FTDI chain.
// Terminate with {0}.
// <MODIFY>
static const platform_local_ftdi PLATFORM_LOCAL_FTDI[] = {
    // Examples:
    // {0, 0x0403, 0x6010, 0, 4, "FS0"},
    // {1, 0x0403, 0x6010, 1, 4, "FS1"},
    {0}};
// </MODIFY>

// ASD object "ChainSelectDelayUs" property. Leave undefined to keep the
// lower layer value.
// <MODIFY>
// #define PLATFORM_LOCAL_CHAIN_SELECT_DELAY_US 100
// </MODIFY>

// Uncomment to drop a bus family provided by dbus. The tables above and the
// command line (-i, -c, -d, --ftdi-buses) can still enable it.
// <MODIFY>
// #define PLATFORM_LOCAL_DISABLE_I2C
// #define PLATFORM_LOCAL_DISABLE_I3C
// #define PLATFORM_LOCAL_DISABLE_SPP
// #define PLATFORM_LOCAL_DISABLE_FTDI
// </MODIFY>

#endif // _PLATFORM_LOCAL_CONFIG_H_
