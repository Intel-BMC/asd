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

#include "ftdi_handler.h"
#include "platform_local_config.h"
#include <stdbool.h>
#include <stdio.h>
#include <safe_mem_lib.h>

// FTDI_DISABLED is defined by target/CMakeLists.txt when FTDI_SUPPORT is OFF,
// i.e. the recipe has not added libftdi to DEPENDS yet. In that case none of
// the real libftdi-backed code below is compiled; see the bottom of this
// file for the disabled implementation.
#ifndef FTDI_DISABLED

enum tapState_t  current_state;

static const ASD_LogStream stream = ASD_LogStream_JTAG;
static const ASD_LogOption option = ASD_LogOption_None;
#define ftdi_chain_bit(chain) (1u << (chain))

static const char* mpsse_channel_name(uint8_t channel)
{
    switch (channel)
    {
        case 1:
            return "A";
        case 2:
            return "B";
        default:
            return "?";
    }
}
const char* getStateName(enum tapState_t s)
{
    switch(s)
    {
        case TEST_LOGIC_RESET: return "TLR";
        case RUN_TEST_IDLE: return "RTI";
        case SELECT_DR_SCAN: return "SelDR";
        case CAPTURE_DR: return "CapDR";
        case SHIFT_DR: return "ShfDR";
        case EXIT1_DR: return "Ex1DR";
        case PAUSE_DR: return "PauDR";
        case EXIT2_DR: return "Ex2DR";
        case UPDATE_DR: return "UpdDR";
        case SELECT_IR_SCAN: return "SelIR";
        case CAPTURE_IR: return "CapIR";
        case SHIFT_IR: return "ShfIR";
        case EXIT1_IR: return "Ex1IR";
        case PAUSE_IR: return "PauIR";
        case EXIT2_IR: return "Ex2IR";
        case UPDATE_IR: return "UpdIR";
        default:
            return "Unknown";
    }
}

STATUS initialize_ftdi_chains(FTDI_Handler* state)
{
    STATUS result = ST_OK;
    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        state->chains[i].shift_padding.drPre = 0;
        state->chains[i].shift_padding.drPost = 0;
        state->chains[i].shift_padding.irPre = 0;
        state->chains[i].shift_padding.irPost = 0;
        state->chains[i].tap_state = UNKNOWN;
        state->chains[i].scan_state = JTAGScanState_Done;
        state->chains[i].ftdi.ftdi_ctx = ftdi_new();
        if (state->chains[i].ftdi.ftdi_ctx == NULL)
        {
            ASD_log(ASD_LogLevel_Debug, stream, option,
                    "Error initializing ftdi dev memory at chain %d\n", i);
            for (int j=0; j< MAX_SCAN_CHAINS; j++)
            {
                if (state->chains[j].ftdi.initialized)
                {
                    //Call free ftdi
                    result = ST_ERR;
                }
            }
        }
        state->chains[i].ftdi.VID = 0;
        state->chains[i].ftdi.PID = 0;
        state->chains[i].ftdi.channel = 0;
        state->chains[i].ftdi.tms_tdi_level = 1;
        state->chains[i].ftdi.tapstate = TEST_LOGIC_RESET;
        state->chains[i].ftdi.dwSavedLowPinsValue = 0;
        state->chains[i].ftdi.dwSavedLowPinsDirection = 0;
        state->chains[i].ftdi.dwSavedHighPinsValue = 0;
        state->chains[i].ftdi.dwSavedHighPinsDirection = 0;
        state->chains[i].ftdi.dwNumBytesToSend = 0;
        state->chains[i].ftdi.tms_len = 0;
        state->chains[i].ftdi.bptr = 0;
        explicit_bzero(state->chains[i].ftdi.tms_buf,
                       CHUNK_SIZE);
        explicit_bzero(state->chains[i].ftdi.usbuf,
                       TX_BUF);
        explicit_bzero(state->chains[i].ftdi.OutputByteBuffer,
                       OUTPUT_BUFFER_SIZE);
        memset_s(state->chains[i].padDataOne,
                 sizeof(state->chains[i].padDataOne), ~0,
                 sizeof(state->chains[i].padDataOne));
        explicit_bzero(state->chains[i].padDataZero,
                       sizeof(state->chains[i].padDataZero));
        state->chains[i].ftdi.usb_open = false;
        state->chains[i].ftdi.initialized = true;
    }
    return result;
}

FTDI_Handler* FTDIHandler()
{
    FTDI_Handler* state = (FTDI_Handler*)calloc(1, sizeof(FTDI_Handler));
    if (state == NULL)
    {
        return NULL;
    }
    state->found_devices = 0;
    state->active_chain = &state->chains[SCAN_CHAIN_0];
    if(initialize_ftdi_chains(state) == ST_ERR)
    {
        free(state);
        return NULL;
    }
    return state;
}

STATUS FTDI_deinitialize(FTDI_Handler* state)
{
    if (state == NULL)
        return ST_ERR;

    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        if (state->chains[i].ftdi.initialized)
            deinit(&state->chains[i].ftdi);
    }
    return ST_OK;
}

static void chain_init_failed(FTDI_Device* ftdi_dev)
{
    ftdi_deinit(ftdi_dev->ftdi_ctx);
    ftdi_dev->usb_open = false;
    ftdi_dev->initialized = false;
}

STATUS FTDI_initialize(FTDI_Handler* state, const ftdi_chain_config* chains,
                       const ASD_CHAIN_TYPE* chain_types)
{
    int configured = 0;
    int opened = 0;
    int first_open = -1;

    if (state == NULL || chains == NULL || chain_types == NULL)
        return ST_ERR;

    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        const ftdi_chain_config* cfg = &chains[i];
        bool channel_clash = false;

        state->found_devices &= ~ftdi_chain_bit(i);

        if (chain_types[i] != ASD_CHAIN_TYPE_FTDI || !cfg->configured)
            continue;

        configured++;

        for (int j = 0; j < i; j++)
        {
            if (chain_types[j] == ASD_CHAIN_TYPE_FTDI &&
                chains[j].configured && chains[j].vid == cfg->vid &&
                chains[j].pid == cfg->pid &&
                chains[j].channel == cfg->channel)
            {
                ASD_log(ASD_LogLevel_Error, stream, option,
                        "Scan chain %d is configured on the same adapter and "
                        "MPSSE channel as chain %d (VID 0x%04x PID 0x%04x "
                        "channel %d/%s). Each chain needs its own channel, so "
                        "chain %d will be unavailable.",
                        i, j, cfg->vid, cfg->pid, cfg->channel,
                        mpsse_channel_name(cfg->channel), i);
                channel_clash = true;
                break;
            }
        }
        if (channel_clash)
            continue;

        ASD_log(ASD_LogLevel_Info, stream, option,
                "Opening scan chain %d: VID 0x%04x PID 0x%04x channel %d/%s, "
                "description '%s', divisor %u",
                i, cfg->vid, cfg->pid, cfg->channel,
                mpsse_channel_name(cfg->channel),
                cfg->description[0] != '\0' ? (const char*)cfg->description
                                            : "(any)",
                cfg->clock_divisor);

        if (InitDevice(&state->chains[i].ftdi, cfg->vid, cfg->pid,
                       cfg->channel, (const char*)cfg->description,
                       (const char*)cfg->serial,
                       cfg->clock_divisor) == ST_ERR)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Failed to open scan chain %d (VID 0x%04x PID 0x%04x "
                    "channel %d/%s, description '%s'); that chain will be "
                    "unavailable.",
                    i, cfg->vid, cfg->pid, cfg->channel,
                    mpsse_channel_name(cfg->channel),
                    cfg->description[0] != '\0' ? (const char*)cfg->description
                                                : "(any)");
            chain_init_failed(&state->chains[i].ftdi);
            continue;
        }

        state->found_devices |= ftdi_chain_bit(i);
        if (first_open < 0)
            first_open = i;
        opened++;
    }

    if (configured == 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "No scan chain is configured as an FTDI chain; nothing to "
                "open.");
        return ST_ERR;
    }

    if (opened == 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "None of the %d FTDI scan chains could be opened. Is a device "
                "connected?",
                configured);
        return ST_ERR;
    }

    if (opened < configured)
    {
        ASD_log(ASD_LogLevel_Warning, stream, option,
                "Continuing with %d of %d configured FTDI scan chains open. "
                "The chains named above are unavailable; selecting one will "
                "fail rather than return empty scans.",
                opened, configured);
    }

    state->active_chain = &state->chains[first_open];
    return ST_OK;
}

STATUS FTDI_set_padding(FTDI_Handler* state, const JTAGPaddingTypes padding,
                        const unsigned int value)
{
    if (state == NULL)
        return ST_ERR;

    if ((padding == JTAGPaddingTypes_DRPre ||
         padding == JTAGPaddingTypes_DRPost) &&
        value > DRMAXPADSIZE)
    {
        return ST_ERR;
    }

    if ((padding == JTAGPaddingTypes_IRPre ||
         padding == JTAGPaddingTypes_IRPost) &&
        value > IRMAXPADSIZE)
    {
        return ST_ERR;
    }

    if (padding == JTAGPaddingTypes_DRPre)
    {
        state->active_chain->shift_padding.drPre = value;
    }
    else if (padding == JTAGPaddingTypes_DRPost)
    {
        state->active_chain->shift_padding.drPost = value;
    }
    else if (padding == JTAGPaddingTypes_IRPre)
    {
        state->active_chain->shift_padding.irPre = value;
    }
    else if (padding == JTAGPaddingTypes_IRPost)
    {
        state->active_chain->shift_padding.irPost = value;
    }
    else
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Unknown padding value: %d", value);
        return ST_ERR;
    }
    return ST_OK;
}

STATUS FTDI_tap_reset(FTDI_Handler* state)
{

    int i;
    for(i=0; i<5; i++)
        set_tms(&state->active_chain->ftdi, true);
    current_state=TEST_LOGIC_RESET;
    cleantmsbuffer(&state->active_chain->ftdi, true);
    state->active_chain->tap_state = TEST_LOGIC_RESET;
    return ST_OK;
}

STATUS FTDI_set_tap_state(FTDI_Handler* state, enum tapState_t final_tap_state)
{
    // TODO: Missing tap state transition code implementation
    return ST_OK;
}

//
// Retrieve the current the TAP state
//
STATUS FTDI_get_tap_state(FTDI_Handler* state, enum jtag_states* tap_state)
{
    if (state == NULL || tap_state == NULL)
        return ST_ERR;
    //*tap_state = state->active_chain->tap_state; //TODO
    *tap_state = (enum jtag_states)state->active_chain->tap_state;
    return ST_OK;
}

//
//  Optionally write and read the requested number of
//  bits and go to the requested target state
//
STATUS FTDI_shift(FTDI_Handler* state, unsigned int number_of_bits,
                  unsigned int input_bytes, unsigned char* input,
                  unsigned int output_bytes, unsigned char* output,
                  enum tapState_t end_tap_state)
{
    if (state == NULL)
        return ST_ERR;

    unsigned int preFix = 0;
    unsigned int postFix = 0;
    unsigned char* padData = NULL;
    enum jtag_states current_state;
    FTDI_get_tap_state(state, &current_state);
        
    if (current_state == SHIFT_IR)
    {
        preFix = state->active_chain->shift_padding.irPre;
        postFix = state->active_chain->shift_padding.irPost;
        padData = state->active_chain->padDataOne;
    }
    else if (current_state == SHIFT_DR)
    {
        preFix = state->active_chain->shift_padding.drPre;
        postFix = state->active_chain->shift_padding.drPost;
        padData = state->active_chain->padDataZero;
    }
    else
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Shift called but the tap is not in a ShiftIR/DR tap state");
        return ST_ERR;
    }

    if (state->active_chain->scan_state == JTAGScanState_Done)
    {
        state->active_chain->scan_state = JTAGScanState_Run;
        if (preFix)
        {
            if (perform_shift_ftdi(state, preFix, IRMAXPADSIZE / 8, padData, 0,
                                   NULL, (enum tapState_t)current_state,
                                   (enum tapState_t)current_state) != ST_OK)
                return ST_ERR;
        }
    }

    if ((postFix) && ((enum tapState_t)current_state != end_tap_state))
    {
        state->active_chain->scan_state = JTAGScanState_Done;
        if (perform_shift_ftdi(state, number_of_bits, input_bytes, input,
                               output_bytes, output,
                               (enum tapState_t)current_state,
                               (enum tapState_t)current_state) != ST_OK)
            return ST_ERR;
        if (perform_shift_ftdi(state, postFix, IRMAXPADSIZE / 8, padData, 0,
                               NULL, (enum tapState_t)current_state,
                               end_tap_state) != ST_OK)
            return ST_ERR;
    }
    else
    {
        if (perform_shift_ftdi(state, number_of_bits, input_bytes, input,
                               output_bytes, output,
                               (enum tapState_t)current_state,
                          end_tap_state) != ST_OK)
            return ST_ERR;
        if ((enum tapState_t)current_state != end_tap_state)
        {
            state->active_chain->scan_state = JTAGScanState_Done;
        }
    }
    return ST_OK;
}

STATUS shiftTDITDO(FTDI_Handler* state, const unsigned char *tdi, unsigned char *tdo,
                   int length, bool last)
{
      if(length==0)
            return ST_ERR;
      cleantmsbuffer(&state->active_chain->ftdi, false);
      ReadWriteCmd(&state->active_chain->ftdi, tdi, tdo, length,last);
      return ST_OK;
}

//
//  Optionally write and read the requested number of
//  bits and go to the requested target state
//
STATUS perform_shift_ftdi(FTDI_Handler* state, unsigned int number_of_bits,
                     unsigned int input_bytes, unsigned char* input,
                     unsigned int output_bytes, unsigned char* output,
                     enum tapState_t current_tap_state,
                     enum tapState_t end_tap_state)
{
    if(number_of_bits==0)
        return ST_ERR;

    FTDI_Device* dev = &state->active_chain->ftdi;
    unsigned int bits_to_shift = number_of_bits;
    bool exits_ir_shift = current_tap_state == SHIFT_IR &&
                          end_tap_state != SHIFT_IR;
    cleantmsbuffer(dev, false);
    dev->tms_tdi_level = 1;

    if (exits_ir_shift)
    {
        unsigned int last_bit = number_of_bits - 1;
        if (input != NULL)
            dev->tms_tdi_level = (input[last_bit / 8] >> (last_bit % 8)) & 1;
        bits_to_shift = last_bit;
    }

    if (bits_to_shift != 0)
        ReadWriteCmd(dev, input, output, bits_to_shift, false);

    if (input != NULL)
        ASD_log_shift(ASD_LogLevel_Debug, stream, option, number_of_bits,
                      input_bytes, input,
                      (current_tap_state == jtag_shf_dr) ? "FTDI Shift DR TDI"
                                                         : "FTDI Shift IR TDI");
    if (output != NULL)
        ASD_log_shift(ASD_LogLevel_Debug, stream, option, number_of_bits,
                      output_bytes, output,
                      (current_tap_state == jtag_shf_dr) ? "FTDI Shift DR TDO"
                                                         : "FTDI Shift IR TDO");
    FTDI_set_tap_state(state, end_tap_state);
    return ST_OK;
}

//
// Wait for the requested cycles.
//
// Note: It is the responsibility of the caller to make sure that
// this call is made from RTI, PauDR, PauIR states only. Otherwise
// will have side effects !!!
//
STATUS FTDI_wait_cycles(FTDI_Handler* state, unsigned int number_of_cycles)
{

    ASD_log(ASD_LogLevel_Debug, stream, option,
            "FTDI Wait %d cycles", number_of_cycles);
    return ST_OK;
}

STATUS FTDI_set_jtag_tck(FTDI_Handler* state, unsigned int tck)
{
    STATUS status;

    if (state == NULL || state->active_chain == NULL)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI_set_jtag_tck: no active chain");
        return ST_ERR;
    }

    if (tck > MPSSE_MAX_CLOCK_DIVISOR)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI_set_jtag_tck: divisor %u exceeds the 16-bit MPSSE "
                "field (max %u)",
                tck, MPSSE_MAX_CLOCK_DIVISOR);
        return ST_ERR;
    }

    status = SetDataInOutClockFrequency(&state->active_chain->ftdi, (int)tck);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI_set_jtag_tck: failed to send the clock command for "
                "divisor %u",
                tck);
        return status;
    }

    ASD_log(ASD_LogLevel_Info, stream, option,
            "JTAG TCK set to %u Hz (MPSSE divisor %u)",
            MPSSE_CLOCK_BASE_HZ / (tck + 1), tck);
    return ST_OK;
}

STATUS FTDI_set_active_chain(FTDI_Handler* state, scanChain chain)
{
    if (state == NULL)
        return ST_ERR;

    if (chain < 0 || chain >= MAX_SCAN_CHAINS)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI_set_active_chain: Invalid scan chain.");
        return ST_ERR;
    }

    if (!state->chains[chain].ftdi.usb_open)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "FTDI_set_active_chain: scan chain %d is not open. Configure "
                "it with --ftdi-buses (or over dbus) and check the open "
                "errors logged at startup.",
                chain);
        return ST_ERR;
    }

    state->active_chain = &state->chains[chain];
    ASD_log(ASD_LogLevel_Debug, stream, option, "FTDI_set_active_chain: %d.", chain);
    return ST_OK;
}

#else // FTDI_DISABLED

// No real FTDI/libftdi support compiled in. FTDIHandler() still succeeds so
// overall handler creation at ASD startup does not fail, but any attempt to
// actually use an FTDI/USB-JTAG chain returns ST_ERR.

static const ASD_LogStream stream = ASD_LogStream_JTAG;
static const ASD_LogOption option = ASD_LogOption_None;

static STATUS not_supported(const char* who)
{
    ASD_log(ASD_LogLevel_Error, stream, option,
            "%s: FTDI support not compiled in this build "
            "(recipe DEPENDS is missing libftdi)", who);
    return ST_ERR;
}

FTDI_Handler* FTDIHandler()
{
    FTDI_Handler* state = (FTDI_Handler*)calloc(1, sizeof(FTDI_Handler));
    if (state == NULL)
        return NULL;

    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        state->chains[i].tap_state = TEST_LOGIC_RESET;
        state->chains[i].scan_state = JTAGScanState_Done;
    }
    state->active_chain = &state->chains[SCAN_CHAIN_0];
    state->found_devices = 0;
    return state;
}

STATUS FTDI_deinitialize(FTDI_Handler* state)
{
    return state == NULL ? ST_ERR : ST_OK;
}

STATUS FTDI_initialize(FTDI_Handler* state, const ftdi_chain_config* chains,
                       const ASD_CHAIN_TYPE* chain_types)
{
    (void)state;
    (void)chains;
    (void)chain_types;
    return not_supported("FTDI_initialize");
}

STATUS FTDI_set_padding(FTDI_Handler* state, const JTAGPaddingTypes padding,
                        const unsigned int value)
{
    (void)state;
    (void)padding;
    (void)value;
    return not_supported("FTDI_set_padding");
}

STATUS FTDI_tap_reset(FTDI_Handler* state)
{
    (void)state;
    return not_supported("FTDI_tap_reset");
}

STATUS FTDI_set_tap_state(FTDI_Handler* state, enum tapState_t final_tap_state)
{
    (void)state;
    (void)final_tap_state;
    return not_supported("FTDI_set_tap_state");
}

STATUS FTDI_get_tap_state(FTDI_Handler* state, enum jtag_states* tap_state)
{
    (void)state;
    (void)tap_state;
    return not_supported("FTDI_get_tap_state");
}

STATUS FTDI_shift(FTDI_Handler* state, unsigned int number_of_bits,
                  unsigned int input_bytes, unsigned char* input,
                  unsigned int output_bytes, unsigned char* output,
                  enum tapState_t end_tap_state)
{
    (void)state;
    (void)number_of_bits;
    (void)input_bytes;
    (void)input;
    (void)output_bytes;
    (void)output;
    (void)end_tap_state;
    return not_supported("FTDI_shift");
}

STATUS perform_shift_ftdi(FTDI_Handler* state, unsigned int number_of_bits,
                          unsigned int input_bytes, unsigned char* input,
                          unsigned int output_bytes, unsigned char* output,
                          enum tapState_t current_tap_state,
                          enum tapState_t end_tap_state)
{
    (void)state;
    (void)number_of_bits;
    (void)input_bytes;
    (void)input;
    (void)output_bytes;
    (void)output;
    (void)current_tap_state;
    (void)end_tap_state;
    return not_supported("perform_shift_ftdi");
}

STATUS FTDI_wait_cycles(FTDI_Handler* state, unsigned int number_of_cycles)
{
    (void)state;
    (void)number_of_cycles;
    return not_supported("FTDI_wait_cycles");
}

STATUS FTDI_set_jtag_tck(FTDI_Handler* state, unsigned int tck)
{
    (void)state;
    (void)tck;
    return not_supported("FTDI_set_jtag_tck");
}

STATUS FTDI_set_active_chain(FTDI_Handler* state, scanChain chain)
{
    if (state == NULL || chain < 0 || chain >= MAX_SCAN_CHAINS)
        return ST_ERR;

    state->active_chain = &state->chains[chain];
    return ST_OK;
}

void state_status(struct FTDI_Handler* ftdi)
{
    (void)ftdi;
}

#endif // FTDI_DISABLED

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

