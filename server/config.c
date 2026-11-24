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

#include "config.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "logging.h"

STATUS set_config_defaults(config* config, const bus_options* opt, const timeout_config* tmo_cfg)
{
    if (config == NULL || opt == NULL || tmo_cfg== NULL)
    {
        return ST_ERR;
    }
    config->jtag.mode = JTAG_DRIVER_MODE_SOFTWARE;
    config->jtag.chain_mode = JTAG_CHAIN_SELECT_MODE_SINGLE;
    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        // CLI-provided VID/PID/Channel/Divisor outrank defaults/dbus;
        // don't reset a chain that command line params already configured.
        if (config->buscfg.ftdi_chains[i].source == FTDI_CONFIG_SOURCE_APP_PARAM)
        {
            continue;
        }
        config->jtag.chains_type[i] = ASD_CHAIN_TYPE_JTAG;
        config->buscfg.ftdi_chains[i].configured = false;
        config->buscfg.ftdi_chains[i].vid = DEFAULT_VID;
        config->buscfg.ftdi_chains[i].pid = DEFAULT_PID;
        config->buscfg.ftdi_chains[i].channel = DEFAULT_INTERFACE;
        config->buscfg.ftdi_chains[i].devices = DEFAULT_DEVICES;
        config->buscfg.ftdi_chains[i].clock_divisor = DEFAULT_CLOCK_DIVISOR;
        memset(config->buscfg.ftdi_chains[i].description, 0,
               sizeof(config->buscfg.ftdi_chains[i].description));
        snprintf((char*)config->buscfg.ftdi_chains[i].description,
                 sizeof(config->buscfg.ftdi_chains[i].description), "%s",
                 DEFAULT_DESCRIPTION);
        config->buscfg.ftdi_chains[i].source = FTDI_CONFIG_SOURCE_NONE;
    }
    config->remote_logging.logging_level = IPC_LogType_Off;
    config->remote_logging.logging_stream = 0;
    config->buscfg.enable_i2c = opt->enable_i2c;
    config->buscfg.enable_i3c = opt->enable_i3c;
    config->buscfg.enable_spp = opt->enable_spp;
    config->buscfg.default_bus = opt->bus;
    config->timecfg.is_timeout_enabled=tmo_cfg->is_timeout_enabled;
    config->timecfg.idle_timeout=tmo_cfg->idle_timeout;
    for (int i = 0; i < MAX_IxC_BUSES + MAX_SPP_BUSES; i++)
    {
        if (opt->enable_i2c || opt->enable_i3c || opt->enable_spp)
        {
            config->buscfg.bus_config_type[i] = opt->bus_config_type[i];
            config->buscfg.bus_config_map[i] = opt->bus_config_map[i];
        }
        else
        {
            config->buscfg.bus_config_type[i] = BUS_CONFIG_NOT_ALLOWED;
            config->buscfg.bus_config_map[i] = 0;
        }
    }
    config->spp.bulk_send_enable = false;
    config->spp.bulk_response_enable = false;

    return ST_OK;
}