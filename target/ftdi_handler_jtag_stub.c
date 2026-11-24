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

// Provides the FTDI interface through the platform JTAG driver. This lets a
// regular platform exercise the FTDI dispatch path without FTDI hardware.
#include "ftdi_handler.h"
#include "platform_local_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ASD_LogStream stream = ASD_LogStream_JTAG;
static const ASD_LogOption option = ASD_LogOption_None;
static JTAG_Handler* jtag_handler = NULL;

static bool has_jtag_handler(FTDI_Handler* state)
{
    return state != NULL && jtag_handler != NULL;
}

FTDI_Handler* FTDIHandler()
{
    if (jtag_handler != NULL)
        return NULL;

    FTDI_Handler* state = calloc(1, sizeof(*state));
    if (state == NULL)
        return NULL;

    jtag_handler = JTAGHandler();
    if (jtag_handler == NULL)
    {
        free(state);
        return NULL;
    }

    state->active_chain = &state->chains[SCAN_CHAIN_0];
    return state;
}

STATUS FTDI_deinitialize(FTDI_Handler* state)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    STATUS status = JTAG_deinitialize(jtag_handler);
    free(jtag_handler);
    jtag_handler = NULL;
    return status;
}

STATUS FTDI_initialize(FTDI_Handler* state, const ftdi_chain_config* chains,
                       const ASD_CHAIN_TYPE* chain_types)
{
    if (!has_jtag_handler(state) || chains == NULL || chain_types == NULL)
        return ST_ERR;

    state->found_devices = 0;
    int first_chain = -1;
    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        if (chain_types[i] != ASD_CHAIN_TYPE_FTDI || !chains[i].configured)
            continue;

        state->found_devices |= 1u << i;
        if (first_chain < 0)
            first_chain = i;
    }

    if (first_chain < 0)
        return ST_ERR;

    ASD_log(ASD_LogLevel_Info, stream, option,
            "FTDI JTAG stub using the platform JTAG driver");
    if (JTAG_initialize(jtag_handler, true) != ST_OK ||
        JTAG_set_active_chain(jtag_handler, (scanChain)first_chain) != ST_OK)
    {
        state->found_devices = 0;
        return ST_ERR;
    }

    state->active_chain = &state->chains[first_chain];
    return ST_OK;
}

STATUS FTDI_set_padding(FTDI_Handler* state, const JTAGPaddingTypes padding,
                        const unsigned int value)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    return JTAG_set_padding(jtag_handler, padding, value);
}

STATUS FTDI_tap_reset(FTDI_Handler* state)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    return JTAG_tap_reset(jtag_handler);
}

STATUS FTDI_set_tap_state(FTDI_Handler* state, enum tapState_t tap_state)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    return JTAG_set_tap_state(jtag_handler, (enum jtag_states)tap_state);
}

STATUS FTDI_get_tap_state(FTDI_Handler* state, enum jtag_states* tap_state)
{
    if (!has_jtag_handler(state) || tap_state == NULL)
        return ST_ERR;

    return JTAG_get_tap_state(jtag_handler, tap_state);
}

STATUS FTDI_shift(FTDI_Handler* state, unsigned int number_of_bits,
                  unsigned int input_bytes, unsigned char* input,
                  unsigned int output_bytes, unsigned char* output,
                  enum tapState_t end_tap_state)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    return JTAG_shift(jtag_handler, number_of_bits, input_bytes, input,
                      output_bytes, output,
                      (enum jtag_states)end_tap_state);
}

STATUS perform_shift_ftdi(FTDI_Handler* state, unsigned int number_of_bits,
                          unsigned int input_bytes, unsigned char* input,
                          unsigned int output_bytes, unsigned char* output,
                          enum tapState_t current_tap_state,
                          enum tapState_t end_tap_state)
{
    (void)current_tap_state;
    return FTDI_shift(state, number_of_bits, input_bytes, input, output_bytes,
                      output, end_tap_state);
}

STATUS FTDI_wait_cycles(FTDI_Handler* state, unsigned int number_of_cycles)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    return JTAG_wait_cycles(jtag_handler, number_of_cycles);
}

STATUS FTDI_set_jtag_tck(FTDI_Handler* state, unsigned int tck)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    ASD_log(ASD_LogLevel_Debug, stream, option,
            "FTDI JTAG stub ignoring TCK setting: %u", tck);
    return ST_OK;
}

STATUS FTDI_set_active_chain(FTDI_Handler* state, scanChain chain)
{
    if (!has_jtag_handler(state))
        return ST_ERR;

    if (JTAG_set_active_chain(jtag_handler, chain) != ST_OK)
        return ST_ERR;

    state->active_chain = &state->chains[chain];
    return ST_OK;
}

void state_status(struct FTDI_Handler* state)
{
    enum jtag_states tap_state;
    if (FTDI_get_tap_state(state, &tap_state) == ST_OK)
    {
        ASD_log(ASD_LogLevel_Debug, stream, option,
                "FTDI JTAG stub state: %d", tap_state);
    }
}

// Applies a candidate FTDI VID/PID/Channel/Frequency/Description value only
// if its source has an equal or higher priority than the one currently held
// (see ftdi_config_source in config.h).
static void apply_ftdi_config(ftdi_chain_config* cfg, uint16_t vid,
                              uint16_t pid, uint8_t channel,
                              uint32_t clock_divisor, const char* description,
                              ftdi_config_source source)
{
    if (cfg == NULL || source < cfg->source)
        return;

    cfg->vid = vid;
    cfg->pid = pid;
    cfg->channel = channel;
    cfg->clock_divisor = clock_divisor;
    if (description != NULL)
    {
        snprintf((char*)cfg->description, sizeof(cfg->description), "%s",
                 description);
    }
    cfg->configured = true;
    cfg->source = source;
}

// Config layer 3 for FTDI chains, see PLATFORM_LOCAL_FTDI.
STATUS FTDI_get_config_override(unsigned int chain, ftdi_chain_config* ftdi_cfg)
{
    if (ftdi_cfg == NULL)
        return ST_ERR;

    for (int i = 0; PLATFORM_LOCAL_FTDI[i].vid != 0; i++)
    {
        const platform_local_ftdi* entry = &PLATFORM_LOCAL_FTDI[i];
        if (entry->chain != chain)
            continue;
        ftdi_cfg->vid = entry->vid;
        ftdi_cfg->pid = entry->pid;
        ftdi_cfg->channel = entry->channel;
        ftdi_cfg->clock_divisor = entry->clock_divisor;
        snprintf((char*)ftdi_cfg->description, sizeof(ftdi_cfg->description),
                 "%s", entry->description ? entry->description : "");
        return ST_OK;
    }
    return ST_ERR;
}

// Gives the code override a chance at every scan chain: it can declare a
// chain FTDI on its own (not just refine one already marked FTDI by
// CLI/dbus/XML), but never outranks an explicit CLI override (see
// apply_ftdi_config()).
STATUS FTDI_resolve_config(config* cfg)
{
    if (cfg == NULL)
        return ST_ERR;

    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        ftdi_chain_config handler_cfg = {0};
        if (FTDI_get_config_override((unsigned int)i, &handler_cfg) == ST_OK)
        {
            cfg->jtag.chains_type[i] = ASD_CHAIN_TYPE_FTDI;
            apply_ftdi_config(&cfg->buscfg.ftdi_chains[i], handler_cfg.vid,
                              handler_cfg.pid, handler_cfg.channel,
                              handler_cfg.clock_divisor,
                              (const char*)handler_cfg.description,
                              FTDI_CONFIG_SOURCE_HANDLER);
        }
    }

    return ST_OK;
}