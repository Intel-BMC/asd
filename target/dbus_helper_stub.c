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

// Linked instead of dbus_helper.c when built with -DDBUS_SUPPORT=OFF.
// No libsystemd/sd-bus dependency; dbus_initialize() succeeds as a no-op and
// i3c ownership is reported as owned by the BMC (no CLTT arbiter).

#include "dbus_helper.h"

#include <stdlib.h>

bool dbus_is_enabled(void)
{
    return false;
}

STATUS dbus_connect(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

Dbus_Handle* dbus_helper()
{
    Dbus_Handle* state = (Dbus_Handle*)malloc(sizeof(Dbus_Handle));
    if (state)
    {
        state->bus = NULL;
        state->fd = -1;
        state->power_state = STATE_UNKNOWN;
    }
    return state;
}

STATUS dbus_initialize(Dbus_Handle* state)
{
    if (state == NULL)
        return ST_ERR;
    state->bus = NULL;
    state->fd = -1;
    state->power_state = STATE_UNKNOWN;
    return ST_OK;
}

STATUS dbus_deinitialize(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

STATUS dbus_power_reset(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

STATUS dbus_power_toggle(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

STATUS dbus_power_on(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

STATUS dbus_power_off(Dbus_Handle* state)
{
    (void)state;
    return ST_ERR;
}

STATUS dbus_process_event(Dbus_Handle* state, ASD_EVENT* event)
{
    (void)state;
    (void)event;
    return ST_ERR;
}

STATUS dbus_get_powerstate(Dbus_Handle* state, int* value)
{
    (void)state;
    (void)value;
    return ST_ERR;
}

STATUS dbus_get_platform_path(const Dbus_Handle* state, char* path)
{
    (void)state;
    (void)path;
    return ST_ERR;
}

STATUS dbus_get_path(const Dbus_Handle* state, char* name, char* path)
{
    (void)state;
    (void)name;
    (void)path;
    return ST_ERR;
}

STATUS dbus_get_platform_id(const Dbus_Handle* state, uint64_t* pid)
{
    (void)state;
    (void)pid;
    return ST_ERR;
}

STATUS dbus_read_asd_config(const Dbus_Handle* state, const char* interface,
                            const char* name, char type, void* var)
{
    (void)state;
    (void)interface;
    (void)name;
    (void)type;
    (void)var;
    return ST_ERR;
}

STATUS dbus_get_asd_interface_paths(const Dbus_Handle* state,
                                    const char* names[],
                                    char interfaces[][MAX_PLATFORM_PATH_SIZE],
                                    int arr_size)
{
    (void)state;
    (void)names;
    (void)interfaces;
    (void)arr_size;
    return ST_ERR;
}

STATUS dbus_get_i2c_i3c_bus_config(const Dbus_Handle* state,
                                   bus_options* busopt)
{
    (void)state;
    (void)busopt;
    return ST_ERR;
}

STATUS dbus_get_platform_bus_config(const Dbus_Handle* state,
                                    bus_options* busopt, config* cfg)
{
    (void)state;
    (void)busopt;
    (void)cfg;
    return ST_ERR;
}

STATUS dbus_read_i3c_ownership(const Dbus_Handle* state, I3c_Ownership* owner)
{
    if ((state == NULL) || (owner == NULL))
        return ST_ERR;
    *owner = BMC_OWNER;
    return ST_OK;
}

STATUS dbus_req_i3c_ownership(const Dbus_Handle* state, int* token)
{
    if ((state == NULL) || (token == NULL))
        return ST_ERR;
    *token = 0;
    return ST_OK;
}

STATUS dbus_rel_i3c_ownership(const Dbus_Handle* state, int token)
{
    (void)token;
    return (state == NULL) ? ST_ERR : ST_OK;
}

STATUS dbus_get_chain_select_delay(const Dbus_Handle* state,
                                   uint32_t* delay_us)
{
    (void)state;
    (void)delay_us;
    return ST_ERR;
}
