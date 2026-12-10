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

#include "asd_main.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <fcntl.h>
#include <getopt.h>
#include <netdb.h>
#include <pthread.h>
#include <safe_str_lib.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#ifdef ASD_DBUS_SUPPORT
#include <systemd/sd-journal.h>
#else
#include <syslog.h>
#endif
#include <unistd.h>

#include "asd_target_interface.h"
asd_state main_state = {};
extnet_conn_t* p_extconn = NULL;
bool b_data_pending = false;
bool is_connected = false;

static void send_remote_log_message(ASD_LogLevel asd_level,
                                    ASD_LogStream asd_stream,
                                    const char* message);

bool is_auto_sync_remote_logging_enabled(void)
{
    return main_state.args.auto_sync_remote_logging;
}

ASD_LogStream get_auto_sync_remote_logging_streams(void)
{
    return main_state.args.auto_sync_remote_logging_streams;
}

#ifndef UNIT_TEST_MAIN
int main(int argc, char** argv)
{
    return asd_main(argc, argv);
}
#endif

int asd_main(int argc, char** argv)
{
    STATUS result = ST_ERR;

    ASD_initialize_log_settings(DEFAULT_LOG_LEVEL, DEFAULT_LOG_STREAMS, false,
                                false, NULL, NULL);

    if (process_command_line(argc, argv, &main_state.args))
    {
        result = init_asd_state();

        if (result == ST_OK)
        {
            result = request_processing_loop(&main_state);
            ASD_log(ASD_LogLevel_Warning, ASD_LogStream_Daemon,
                    ASD_LogOption_None, "ASD server closing.");
        }
        deinit_asd_state(&main_state);
        free(main_state.extnet);
        free(main_state.session);
    }
    return result == ST_OK ? 0 : 1;
}

bool validateCharInputs(char* input, char* bad_char, bool alphabetUpper,
                        bool alphabetLower, bool numerics,
                        bool extraChars, bool comma, bool dash)
{
    uint16_t strSize = strlen(input);
    bool goodValues=false;
    if (strSize > 0 && strSize < MAX_INPUT_SIZE)
    {
        for (size_t i = 0; i < strSize; i++)
        {
            if (alphabetUpper && (input[i] >= 'A' && input[i] <= 'Z'))
            {
                goodValues = true;
            }
            else if (alphabetLower && (input[i] >= 'a' && input[i] <= 'z'))
            {
                goodValues = true;
            }
            else if (numerics && (input[i] >= '0' && input[i] <= '9'))
            {
                goodValues = true;
            }
            else if (extraChars && (input[i] == '.' || input[i] == '/'))
            {
                goodValues = true;
            }
            else if (comma && (input[i] == ','))
            {
                goodValues = true;
            }
            else if (dash && (input[i] == '-'))
            {
                goodValues = true;
            }
            else if (dash && (input[i] == '_'))
            {
                goodValues = true;
            }
            else
            {
                *bad_char = input[i];
                goodValues = false;
                break;
            }
        }
    }
    return goodValues;
}

// Parse an entire unsigned number. strtoul alone skips leading whitespace,
// accepts a sign and stops at the first bad character, so "0x6010" read as
// decimal would quietly become 0.
static bool parse_ftdi_number(const char* s, int base, unsigned long max,
                              unsigned long* out)
{
    char* end = NULL;
    unsigned long n;

    if (!isxdigit((unsigned char)s[0]) ||
        (base == 10 && !isdigit((unsigned char)s[0])))
        return false;
    n = strtoul(s, &end, base);
    if (end == s || *end != '\0' || n > max)
        return false;
    *out = n;
    return true;
}

#define FTDI_KEY_VID (1u << 0)
#define FTDI_KEY_PID (1u << 1)
#define FTDI_KEY_CHANNEL (1u << 2)
#define FTDI_KEY_CHAIN (1u << 3)
#define FTDI_KEY_DESC (1u << 4)
#define FTDI_KEY_SERIAL (1u << 5)
#define FTDI_KEY_DIV (1u << 6)
#define FTDI_KEYS_REQUIRED (FTDI_KEY_VID | FTDI_KEY_PID | FTDI_KEY_CHANNEL)

// One entry: vid=V:pid=P:channel=C[:chain=N][:desc=S][:serial=S][:div=D], in any order.
// *chain_index holds the positional default on entry and the chosen chain on
// return.
static bool parse_ftdi_bus_entry(char* entry, ftdi_chain_config* chain,
                                 int* chain_index)
{
    unsigned int seen = 0;
    char* field = entry;

    memset(chain, 0, sizeof(*chain));
    chain->configured = true;
    chain->devices = DEFAULT_DEVICES;
    chain->clock_divisor = DEFAULT_CLOCK_DIVISOR;
    snprintf((char*)chain->description, sizeof(chain->description), "%s",
             DEFAULT_DESCRIPTION);
    chain->source = FTDI_CONFIG_SOURCE_APP_PARAM;

    while (field != NULL)
    {
        char* next = strchr(field, ':');
        char* val = strchr(field, '=');
        unsigned int key = 0;
        unsigned long n = 0;
        bool ok = false;

        if (next != NULL)
            *next++ = '\0';
        if (val == NULL || val == field || val[1] == '\0')
        {
            fprintf(stderr, "Invalid FTDI bus field '%s': expected key=value\n",
                    field);
            return false;
        }
        *val++ = '\0';

        if (strcmp(field, "vid") == 0)
        {
            key = FTDI_KEY_VID;
            ok = parse_ftdi_number(val, 16, UINT16_MAX, &n);
            chain->vid = (uint16_t)n;
        }
        else if (strcmp(field, "pid") == 0)
        {
            key = FTDI_KEY_PID;
            ok = parse_ftdi_number(val, 16, UINT16_MAX, &n);
            chain->pid = (uint16_t)n;
        }
        else if (strcmp(field, "channel") == 0)
        {
            key = FTDI_KEY_CHANNEL;
            ok = parse_ftdi_number(val, 10, 4, &n);
            chain->channel = (uint8_t)n;
        }
        else if (strcmp(field, "chain") == 0)
        {
            key = FTDI_KEY_CHAIN;
            ok = parse_ftdi_number(val, 10, MAX_SCAN_CHAINS - 1, &n);
            *chain_index = (int)n;
        }
        else if (strcmp(field, "desc") == 0)
        {
            key = FTDI_KEY_DESC;
            ok = strlen(val) < sizeof(chain->description);
            if (ok)
                snprintf((char*)chain->description,
                         sizeof(chain->description), "%s", val);
        }
        else if (strcmp(field, "serial") == 0)
        {
            key = FTDI_KEY_SERIAL;
            ok = strlen(val) < sizeof(chain->serial);
            if (ok)
                snprintf((char*)chain->serial,
                         sizeof(chain->serial), "%s", val);
        }
        else if (strcmp(field, "div") == 0)
        {
            key = FTDI_KEY_DIV;
            ok = parse_ftdi_number(val, 10, UINT32_MAX, &n) && n != 0;
            chain->clock_divisor = (uint32_t)n;
        }
        else
        {
            fprintf(stderr, "Unknown FTDI bus key '%s'\n", field);
            return false;
        }

        if (!ok || (seen & key))
        {
            fprintf(stderr, "Invalid or repeated FTDI bus value %s=%s\n",
                    field, val);
            return false;
        }
        seen |= key;
        field = next;
    }

    if ((seen & FTDI_KEYS_REQUIRED) != FTDI_KEYS_REQUIRED)
    {
        fprintf(stderr, "FTDI bus entry needs vid=, pid= and channel=\n");
        return false;
    }
    return true;
}

// --ftdi-buses=ENTRY[,ENTRY...]. An entry without chain= takes the chain
// after the previous entry. Nothing is applied unless every entry is valid.
static bool parse_ftdi_bus_overrides(const char* value, config* cfg)
{
    ftdi_chain_config chains[MAX_SCAN_CHAINS];
    bool assigned[MAX_SCAN_CHAINS] = {false};
    char copy[512];
    char* cursor = copy;
    int next_chain = 0;

    if (!value || !cfg || value[0] == '\0' || strlen(value) >= sizeof(copy))
        return false;
    snprintf(copy, sizeof(copy), "%s", value);

    while (cursor != NULL)
    {
        char* entry = cursor;
        ftdi_chain_config chain;
        int chain_index = next_chain;

        cursor = strchr(cursor, ',');
        if (cursor != NULL)
            *cursor++ = '\0';

        if (!parse_ftdi_bus_entry(entry, &chain, &chain_index))
            return false;
        if (chain_index >= MAX_SCAN_CHAINS || assigned[chain_index])
        {
            fprintf(stderr, "FTDI bus entry for chain %d is out of range or "
                            "repeated\n", chain_index);
            return false;
        }
        chains[chain_index] = chain;
        assigned[chain_index] = true;
        next_chain = chain_index + 1;
    }

    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
    {
        if (assigned[i])
        {
            cfg->buscfg.ftdi_chains[i] = chains[i];
            cfg->jtag.chains_type[i] = ASD_CHAIN_TYPE_FTDI;
        }
    }
    return true;
}

// Copy value into dst, adding prefix when the short form is used
// (e.g. "GPIOD" -> "PIN_GPIOD").
static bool copy_pin_value(char* dst, const char* value, const char* prefix)
{
    int len = 0;
    if (value[0] == '\0')
        return false;
    if (strncmp(value, prefix, strlen(prefix)) == 0)
        len = snprintf(dst, ASD_PIN_CFG_STR_SIZE, "%s", value);
    else
        len = snprintf(dst, ASD_PIN_CFG_STR_SIZE, "%s%s", prefix, value);
    return len > 0 && len < ASD_PIN_CFG_STR_SIZE;
}

// --pin=PIN[,name=LINE][,type=T][,direction=D][,edge=E][,active_low=0|1]
// Examples using the default PRDY and PREQ settings (can be multiple entries):
// --pin=BMC_PRDY_N,name=PRDY_N,type=GPIOD,direction=IN,edge=FALLING,active_low=1
// --pin=BMC_PREQ_N,name=PREQ_N,type=GPIOD,direction=HIGH,edge=NONE,active_low=1
static bool parse_pin_override(const char* value, config* cfg)
{
    char copy[256];
    asd_pin_config pin_cfg;
    asd_pin_config* slot = NULL;
    char* saveptr = NULL;
    char* token = NULL;

    if (!value || !cfg || strlen(value) >= sizeof(copy))
        return false;

    for (const char* p = value; *p; p++)
    {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' ||
              *p == '.' || *p == ',' || *p == '='))
        {
            fprintf(stderr, "Invalid character in pin config: %c.\n", *p);
            return false;
        }
    }

    snprintf(copy, sizeof(copy), "%s", value);
    memset(&pin_cfg, 0, sizeof(pin_cfg));

    token = strtok_r(copy, ",", &saveptr);
    if (token == NULL || strchr(token, '=') != NULL ||
        strlen(token) >= ASD_PIN_CFG_STR_SIZE)
        return false;
    snprintf(pin_cfg.pin, sizeof(pin_cfg.pin), "%s", token);

    for (int i = 0; i < NUM_GPIOS; i++)
    {
        if (strcmp(cfg->pins[i].pin, pin_cfg.pin) == 0)
        {
            slot = &cfg->pins[i];
            pin_cfg = *slot;
            break;
        }
        if (slot == NULL && cfg->pins[i].pin[0] == '\0')
            slot = &cfg->pins[i];
    }
    if (slot == NULL)
        return false;

    while ((token = strtok_r(NULL, ",", &saveptr)) != NULL)
    {
        char* val = strchr(token, '=');
        bool ok = false;
        if (val == NULL)
            return false;
        *val++ = '\0';

        if (strcmp(token, "name") == 0)
        {
            int len = snprintf(pin_cfg.name, sizeof(pin_cfg.name), "%s", val);
            ok = len > 0 && len < (int)sizeof(pin_cfg.name);
        }
        else if (strcmp(token, "type") == 0)
            ok = copy_pin_value(pin_cfg.type, val, "PIN_");
        else if (strcmp(token, "direction") == 0)
            ok = copy_pin_value(pin_cfg.direction, val, "GPIO_DIRECTION_");
        else if (strcmp(token, "edge") == 0)
            ok = copy_pin_value(pin_cfg.edge, val, "GPIO_EDGE_");
        else if (strcmp(token, "active_low") == 0)
        {
            ok = true;
            if (strcmp(val, "1") == 0 || strcmp(val, "true") == 0)
                pin_cfg.active_low = ASD_PIN_ACTIVE_LOW_TRUE;
            else if (strcmp(val, "0") == 0 || strcmp(val, "false") == 0)
                pin_cfg.active_low = ASD_PIN_ACTIVE_LOW_FALSE;
            else
                ok = false;
        }

        if (!ok)
        {
            fprintf(stderr, "Invalid pin config field: %s\n", token);
            return false;
        }
    }

    *slot = pin_cfg;
    return true;
}

bool process_command_line(int argc, char** argv, asd_args* args)
{
    int c = 0;
    opterr = 0;              // prevent getopt_long from printing shell messages
    uint8_t bus_counter = 0; // Up to 4 buses
    uint8_t spp_counter = 0; // Up to 8 buses

    // Set Default argument values.

    args->busopt.enable_i2c = DEFAULT_I2C_ENABLE;
    args->busopt.enable_i3c = DEFAULT_I3C_ENABLE;
    args->busopt.enable_spp = DEFAULT_SPP_ENABLE;
    args->busopt.bus = DEFAULT_I2C_BUS;
    args->use_syslog = DEFAULT_LOG_TO_SYSLOG;
    args->log_level = DEFAULT_LOG_LEVEL;
    args->log_streams = DEFAULT_LOG_STREAMS;
    args->auto_sync_remote_logging = false;
    args->auto_sync_remote_logging_streams = ASD_LogStream_All;
    args->session.n_port_number = DEFAULT_PORT;
    args->session.cp_certkeyfile = DEFAULT_CERT_FILE;
    args->session.cp_net_bind_device = NULL;
    args->session.e_extnet_type = EXTNET_HDLR_TLS;
    args->session.e_auth_type = AUTH_HDLR_PAM;
    args->xdp_fail_enable = DEFAULT_XDP_FAIL_ENABLE;
    main_state.config.jtag.xdp_fail_enable = DEFAULT_XDP_FAIL_ENABLE;
    args->timeout.is_timeout_enabled = IDLE_TIMEOUT_ENABLED;
    args->timeout.idle_timeout = IDLE_TIMEOUT_MS;

    enum
    {
        ARG_LOG_LEVEL = 256,
        ARG_LOG_STREAMS,
        ARG_LOG_TIMESTAMP,
        ARG_HELP,
        ARG_XDP,
        ARG_TIMEOUT,
        ARG_AUTO_SYNC_REMOTE_LOG,
        ARG_FTDI_BUSES,
        ARG_PIN,
        ARG_CHAIN_SELECT_DELAY
    };

    struct option opts[] = {
        {"xdp-ignore", 0, NULL, ARG_XDP},
        {"log-level", 1, NULL, ARG_LOG_LEVEL},
        {"log-streams", 1, NULL, ARG_LOG_STREAMS},
        {"log-time", 0, NULL, ARG_LOG_TIMESTAMP},
        {"idle-timeout", 1, NULL, ARG_TIMEOUT},
        {"auto-sync-log", 1, NULL, ARG_AUTO_SYNC_REMOTE_LOG},
        {"ftdi-buses", 1, NULL, ARG_FTDI_BUSES},
        {"pin", 1, NULL, ARG_PIN},
        {"chain-select-delay", 1, NULL, ARG_CHAIN_SELECT_DELAY},
        {"help", 0, NULL, ARG_HELP},
        {NULL, 0, NULL, 0},
    };

    while ((c = getopt_long(argc, argv, "p:uk:n:si:c:d:", opts, NULL)) != -1)
    {
        switch (c)
        {
            case 'p':
            {
                char ch=0;
                if(validateCharInputs(optarg, &ch, false, false, true, false,
                                       false, false))
                {
                    uint16_t port = (uint16_t)strtol(optarg, NULL, 10);
                    fprintf(stderr, "Setting Port: %d\n", port);
                    args->session.n_port_number = port;
                }
                else
                {
                    fprintf(stderr,
                            "Invalid character in port: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case 's':
            {
                args->use_syslog = true;
                break;
            }
            case 'u':
            {
                args->session.e_extnet_type = EXTNET_HDLR_NON_ENCRYPT;
                args->session.e_auth_type = AUTH_HDLR_NONE;
                break;
            }
            case 'k':
            {
                char ch=0;
                if(validateCharInputs(optarg, &ch, true, true, true, true,
                                       false, false))
                {
                    args->session.cp_certkeyfile = optarg;
                }
                else
                {
                    fprintf(stderr,
                            "Invalid character in certificate filename: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case 'n':
            {
                char ch=0;
                if(validateCharInputs(optarg, &ch, true, true, true, false,
                                       false, false))
                {
                    args->session.cp_net_bind_device = optarg;
                }
                else
                {
                    fprintf(stderr,
                            "Invalid character in network bind device: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case 'i':
            {
                char* pch;
                uint8_t bus;
                bool first_i2c = true;
                char* endptr;
                args->busopt.enable_i2c = true;
                char ch=0;
                if(!validateCharInputs(optarg, &ch, false, false, true, false,
                                        true, false))
                {
                    fprintf(stderr,
                            "Invalid character in i2c bus: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                pch = strtok(optarg, ",");
                while (pch != NULL)
                {
                    errno = 0;
                    bus = (uint8_t)strtol(pch, &endptr, 10);
                    if ((errno == ERANGE) || (endptr == pch))
                    {
                        fprintf(stderr, "Wrong I2C bus list arguments(-i)\n");
                        break;
                    }
                    if (bus_counter >= MAX_IxC_BUSES)
                    {
                        fprintf(stderr, "Discard I2C bus: %d\n", bus);
                    }
                    else
                    {
                        if (first_i2c)
                        {
                            args->busopt.bus = bus;
                            first_i2c = false;
                        }
                        fprintf(stderr, "Enabling I2C bus: %d\n", bus);
                        args->busopt.bus_config_type[bus_counter] =
                            BUS_CONFIG_I2C;
                        args->busopt.bus_config_map[bus_counter] = bus;
                    }
                    pch = strtok(NULL, ",");
                    bus_counter++;
                }
                break;
            }
            case 'c':
            {
                char* pch;
                uint8_t bus;
                bool first_i3c = true;
                char* endptr;
                args->busopt.enable_i3c = true;
                char ch = 0;
                if(!validateCharInputs(optarg, &ch, false, false, true, false,
                                        true, false))
                {
                    fprintf(stderr,
                            "Invalid character in i3c bus list: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                pch = strtok(optarg, ",");
                while (pch != NULL)
                {
                    errno = 0;
                    bus = (uint8_t)strtol(pch, &endptr, 10);
                    if ((errno == ERANGE) || (endptr == pch))
                    {
                        fprintf(stderr, "Wrong I3C bus list arguments(-c)\n");
                        break;
                    }
                    if (bus_counter >= MAX_IxC_BUSES)
                    {
                        fprintf(stderr, "Discard I3C bus: %d\n", bus);
                    }
                    else
                    {
                        if (first_i3c)
                        {
                            args->busopt.bus = bus;
                            first_i3c = false;
                        }
                        fprintf(stderr, "Enabling I3C bus: %d\n", bus);
                        args->busopt.bus_config_type[bus_counter] =
                            BUS_CONFIG_I3C;
                        args->busopt.bus_config_map[bus_counter] = bus;
                    }
                    pch = strtok(NULL, ",");
                    bus_counter++;
                }
                break;
            }
            case 'd':
            {
                char* pch;
                uint8_t bus;
                uint8_t spp_bus_index = 0;
                bool first_spp = true;
                char* endptr;
                args->busopt.enable_spp = true;
                char ch = 0;
                if(!validateCharInputs(optarg, &ch, false, false, true, false,
                                        true, false))
                {
                    fprintf(stderr,
                            "Invalid character in i3c_dbg bus list: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                pch = strtok(optarg, ",");
                while (pch != NULL)
                {
                    errno = 0;
                    bus = (uint8_t)strtol(pch, &endptr, 10);
                    if ((errno == ERANGE) || (endptr == pch))
                    {
                        fprintf(stderr, "Wrong i3c_dbg bus list arguments(-d)\n");
                        break;
                    }
                    if (spp_counter >= MAX_SPP_BUSES)
                    {
                        fprintf(stderr, "Discard i3c_dbg bus: %d\n", bus);
                    }
                    else
                    {
                        if (first_spp)
                        {
                            args->busopt.bus = bus;
                            first_spp = false;
                        }
                        fprintf(stderr, "Enabling i3c_dbg bus: %d\n", bus);
                        spp_bus_index = MAX_IxC_BUSES + spp_counter;
                        args->busopt.bus_config_type[spp_bus_index] =
                            BUS_CONFIG_SPP;
                        args->busopt.bus_config_map[spp_bus_index] = bus;
                    }
                    pch = strtok(NULL, ",");
                    spp_counter++;
                }
                break;
            }
            case ARG_XDP:
            {
                args->xdp_fail_enable = false;
                main_state.config.jtag.xdp_fail_enable = false;
                fprintf(stderr, "Ignore XDP presence\n");
                break;
            }
            case ARG_FTDI_BUSES:
            {
                if (!parse_ftdi_bus_overrides(optarg, &main_state.config))
                {
                    fprintf(stderr,
                            "Error: invalid FTDI bus override format. Use "
                            "vid=V:pid=P:channel=C[:chain=N][:desc=S][:serial=S][:div=D],...\n");
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_PIN:
            {
                if (!parse_pin_override(optarg, &main_state.config))
                {
                    fprintf(stderr,
                            "Error: invalid pin config. Use "
                            "PIN[,name=LINE][,type=T][,direction=D][,edge=E]"
                            "[,active_low=0|1]\n");
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_CHAIN_SELECT_DELAY:
            {
                char ch = 0;
                if (!validateCharInputs(optarg, &ch, false, false, true, false,
                                        false, false))
                {
                    fprintf(stderr,
                            "Invalid character in chain select delay: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                unsigned long delay = strtoul(optarg, NULL, 10);
                if (delay > UINT32_MAX)
                {
                    fprintf(stderr, "Chain select delay out of range\n");
                    showUsage(argv);
                    return false;
                }
                main_state.config.chain_select_delay.set = true;
                main_state.config.chain_select_delay.us = (uint32_t)delay;
                break;
            }
            case ARG_LOG_LEVEL:
            {
                char ch=0;
                if(!validateCharInputs(optarg, &ch, true, true, false, false,
                                        false, true))
                {
                    fprintf(stderr,
                            "Invalid character in log level: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                if (!strtolevel(optarg, &args->log_level))
                {
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_LOG_STREAMS:
            {
                char ch = 0;
                if(!validateCharInputs(optarg, &ch, true, true, true, false,
                                        true, true))
                {
                    fprintf(stderr,
                            "Invalid character in log streams: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                if (!strtostreams(optarg, &args->log_streams))
                {
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_LOG_TIMESTAMP:
            {
                args->log_timestamp_enable = true;
                fprintf(stderr, "Logging timestamp\n");
                break;
            }
            case ARG_AUTO_SYNC_REMOTE_LOG:
            {
                args->auto_sync_remote_logging = true;
                if (strtostreams(optarg, &args->auto_sync_remote_logging_streams))
                {
                    fprintf(stderr, "Auto-sync remote logging enabled for streams: %s\n", optarg);
                }
                else
                {
                    fprintf(stderr, "Error: Invalid stream provided: %s\n", optarg);
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_TIMEOUT:
            {
                char ch = 0;
                if (validateCharInputs(optarg, &ch, false, false, true, false,
                                       false, false))
                {
                    long input_val = strtol(optarg, NULL, 10);
                    if(input_val>0 && input_val<=65535){
                        uint16_t idle_minutes = (uint16_t)input_val;
                        args->timeout.idle_timeout = idle_minutes * MINUTESTOMS; 
                        args->timeout.is_timeout_enabled = true;
                    }else{
                        fprintf(stderr,"Error value in idle time:%ld",input_val);
                        showUsage(argv);
                        return false;
                    }
                }
                else
                {
                    fprintf(stderr, "Invalid character in idle time: %c.\n",
                            ch);
                    showUsage(argv);
                    return false;
                }
                break;
            }
            case ARG_HELP:
            default:
            {
                showUsage(argv);
                return false;
            }
        }
    }

    return true;
}

void showUsage(char** argv)
{
    ASD_log(
        ASD_LogLevel_Error, ASD_LogStream_Daemon, ASD_LogOption_No_Remote,
        "\nVersion: %s"
        "\nUsage: %s [option]\n\n"
        "  -p <number> Port number (default=%d)\n\n"
        "  -s          Route log messages to the system log\n"
        "  -u          Run in plain TCP, no SSL (default: SSL/Auth Mode)\n"
        "  -k <file>   Specify SSL Certificate/Key file (default: %s)\n"
        "  -n <device> Bind only to specific network device (eth0, etc)\n"
        "  -i <buses>  Decimal i2c allowed bus list(default: none)\n"
        "              Use comma to enable multiple i2c buses: -i 2,9\n"
        "              The first bus will be used as default bus.\n"
        "              The total number of i2c/i3c bus assignments cannot\n"
        "              exceed %d buses.\n"
        "  -c <buses>  Decimal i3c allowed bus list(default: none)\n"
        "              Use comma to enable multiple i3c buses: -c 0,1,2,3\n"
        "              The first bus will be used as default bus.\n"
        "              The total number of i2c/i3c bus assignments cannot\n"
        "              exceed %d buses.\n"
        "  -d <buses>  Decimal i3c_dbg allowed bus list(default: none)\n"
        "              Use comma to enable multiple i3c buses: -d 0,1,2,3\n"
        "              The first bus will be used as default bus.\n"
        "              The total number of i3c bus assignments cannot exceed\n"
        "              8 buses.\n"
        "  --xdp-ignore               Connect ASD even with XDP connected\n"
        "                             Warning: Driving signals from both\n"
        "                             ASD and XDP may cause electrical issues\n"
        "                             or lead into a HW damage.\n"
        "  --idle-timeout=<minutes>   If no transactions within the idle timeout\n"
        "                             ASD will end the session.\n"
        "  --log-level=<level>        Specify Logging Level (default: %s)\n"
        "                             Levels:\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "  --log-streams=<streams>    Specify Logging Streams (default: %s)\n"
        "                             Multiple streams can be comma\n"
        "                             separated.\n"
        "                             Streams:\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "  --log-time                 Include timestamps on logs.\n"
        "  --auto-sync-log=STREAMS    Auto-sync local logging with remote logging\n"
        "                             settings for specified streams.\n"
        "                             STREAMS is a comma-separated list.\n"
        "                             Available: network,jtag,pins,i2c,test,daemon,\n"
        "                             sdk,i3c_dbg,mpsse,all\n"
        "  --help                     Show this list\n"
        "  --ftdi-buses=vid=V:pid=P:channel=C[:chain=N][:desc=S][:div=D],...\n"
        "                             Override FTDI chains with one or more\n"
        "                             USB devices mapped to scan chains. Entries\n"
        "                             are comma-separated, one per scan chain;\n"
        "                             fields are colon-separated key=value pairs\n"
        "                             in any order. vid, pid and channel are\n"
        "                             required. vid/pid are hexadecimal.\n"
        "                             channel is the MPSSE channel: 1 is A,\n"
        "                             2 is B. Two chains on one adapter repeat\n"
        "                             the same vid/pid and differ only in\n"
        "                             channel. chain defaults to the one after\n"
        "                             the previous entry (0 for the first).\n"
        "                             desc is the USB description (max 19\n"
        "                             chars). serial is the USB serial number.\n"
        "                             div is a clock divisor, not\n"
        "                             hertz: TCK = 6 MHz / (1 + div), so div=4\n"
        "                             is 1.2 MHz and div=1 is 3 MHz. The\n"
        "                             default is 4; 0 is rejected.\n"
        "                             Examples: --ftdi-buses=vid=0x0403:pid=0x6010:channel=1:desc=FS0:div=10,vid=0x0403:pid=0x6011:channel=2:desc=FS1\n"
        "                                       --ftdi-buses=chain=1:vid=0x0403:pid=0x6010:channel=2:div=4\n"
        "  --pin=PIN[,name=LINE][,type=T][,direction=D][,edge=E][,active_low=0|1]\n"
        "                             Override a target pin (repeatable). PIN is\n"
        "                             e.g. BMC_CPU_PWRGD, POWER_BTN, RESET_BTN,\n"
        "                             BMC_PREQ_N. T: GPIOD|DBUS|NONE|FTDI,\n"
        "                             D: IN|OUT|HIGH|LOW, E: NONE|RISING|FALLING|BOTH\n"
        "                             Example: --pin=POWER_BTN,name=POWER_OUT,type=GPIOD\n"
        "  --chain-select-delay=<us>  Delay after JTAG chain select (ASD object\n"
        "                             ChainSelectDelayUs).\n"
        "\n"
        "Examples:\n"
        "\n"
        "Log from the daemon and jtag at trace level.\n"
        "     asd --log-level=trace --log-streams=daemon,jtag\n"
        "Trace the FTDI bytes on the wire, for diagnosing a scan chain.\n"
        "     asd --log-level=debug --log-streams=mpsse\n"
        "Enable i2c bus 2 and bus 9.\n"
        "     asd -i 2,9\n"
        "\n"
        "Enable auto-sync for network and jtag streams only.\n"
        "     asd --auto-sync-log=network,jtag\n"
        "\n"
        "Default logging, only listen on eth0.\n"
        "     asd -n eth0\n"
        "\n"
        "GPIO based power good/buttons and i2c bus 2.\n"
        "     asd -i 2 --pin=BMC_CPU_PWRGD,name=SIO_POWER_GOOD,type=GPIOD \\\n"
        "         --pin=POWER_BTN,name=POWER_OUT,type=GPIOD \\\n"
        "         --pin=RESET_BTN,name=RESET_OUT,type=GPIOD\n"
        "\n",
        asd_version, argv[0], DEFAULT_PORT, DEFAULT_CERT_FILE,
        MAX_IxC_BUSES, MAX_IxC_BUSES,
        ASD_LogLevelString[DEFAULT_LOG_LEVEL],
        ASD_LogLevelString[ASD_LogLevel_Off],
        ASD_LogLevelString[ASD_LogLevel_Error],
        ASD_LogLevelString[ASD_LogLevel_Warning],
        ASD_LogLevelString[ASD_LogLevel_Info],
        ASD_LogLevelString[ASD_LogLevel_Debug],
        ASD_LogLevelString[ASD_LogLevel_Trace],
        streamtostring(DEFAULT_LOG_STREAMS), streamtostring(ASD_LogStream_All),
        streamtostring(ASD_LogStream_Test), streamtostring(ASD_LogStream_I2C),
        streamtostring(ASD_LogStream_Pins), streamtostring(ASD_LogStream_JTAG),
        streamtostring(ASD_LogStream_MPSSE),
        streamtostring(ASD_LogStream_Network),
        streamtostring(ASD_LogStream_Daemon),
        streamtostring(ASD_LogStream_SDK),
        streamtostring(ASD_LogStream_SPP));
}

// This function maps the open ipc log levels to the levels
// we have already defined in this codebase.
void init_logging_map(void)
{
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Off] = IPC_LogType_Off;
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Debug] = IPC_LogType_Debug;
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Info] = IPC_LogType_Info;
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Warning] = IPC_LogType_Warning;
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Error] = IPC_LogType_Error;
    main_state.config.ipc_asd_log_map[ASD_LogLevel_Trace] = IPC_LogType_Trace;
}

bool main_should_remote_log(ASD_LogLevel asd_level, ASD_LogStream asd_stream)
{
    (void)asd_stream;
    bool result = false;
    if (main_state.config.remote_logging.logging_level != IPC_LogType_Off)
    {
        if (main_state.config.remote_logging.logging_level <=
            main_state.config.ipc_asd_log_map[asd_level])
            result = true;
    }
    return result;
}

STATUS init_asd_state(void)
{

    STATUS result = set_config_defaults(&main_state.config,
                                        &main_state.args.busopt,
                                        &main_state.args.timeout);

    if (result == ST_OK)
    {
        ASD_initialize_log_settings(main_state.args.log_level,
                                    main_state.args.log_streams,
                                    main_state.args.use_syslog,
                                    main_state.args.log_timestamp_enable,
                                    NULL, NULL);

        main_state.extnet =
            extnet_init(main_state.args.session.e_extnet_type,
                        main_state.args.session.cp_certkeyfile, MAX_SESSIONS);
        if (!main_state.extnet)
        {
            result = ST_ERR;
        }
    }

    if (result == ST_OK)
    {
        result = auth_init(main_state.args.session.e_auth_type, NULL);
    }

    if (result == ST_OK)
    {
        main_state.session = session_init(main_state.extnet);
        if (!main_state.session)
            result = ST_ERR;
        else
        {
            main_state.event_fd = eventfd(0, O_NONBLOCK);
            if (main_state.event_fd == -1)
            {
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                        ASD_LogOption_None,
                        "Could not setup event file descriptor.");
                result = ST_ERR;
            }
            else
            {
                result = extnet_open_external_socket(
                    main_state.extnet, main_state.args.session.cp_net_bind_device,
                    main_state.args.session.n_port_number, &main_state.host_fd);
                if (result != ST_OK)
                    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                            ASD_LogOption_None,
                            "Could not open the external socket");
            }
        }
    }

    return result;
}

void deinit_asd_state(asd_state* state)
{
    session_close_all(state->session);
    if (state->host_fd != 0)
        close(state->host_fd);

    if (asd_api_target_deinit() != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                ASD_LogOption_None, "Failed to de-initialize the asd_msg");
    }
}

STATUS send_out_msg_on_socket(unsigned char* buffer, size_t length)
{
    extnet_conn_t authd_conn;

    int cnt = 0;
    STATUS result = ST_ERR;

    if (buffer)
    {
        result = ST_OK;
        if (session_get_authenticated_conn(main_state.session,
                                           &authd_conn) != ST_OK)
        {
            result = ST_ERR;
        }

        if (result == ST_OK)
        {
            cnt = extnet_send(main_state.extnet, &authd_conn, buffer,
                              length);
            if (cnt != length)
            {
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                        ASD_LogOption_No_Remote,
                        "Failed to write to the socket: %d", cnt);
                result = ST_ERR;
            }
        }
    }

    return result;
}

void send_warning_message(long idle_timeout_ms, long warning_time_ms) {
    long remaining_time_ms = idle_timeout_ms - warning_time_ms;
    long hours = remaining_time_ms / (HOURSTOMS);
    long minutes = (remaining_time_ms % (HOURSTOMS)) / (MINUTESTOMS);
    long seconds = (remaining_time_ms % (MINUTESTOMS)) / MSTOSEC;

    char message[100] = {0}; 
    char *ptr = message;

    if (hours > 0) {
        ptr += sprintf(ptr, "%ld hour%s, ", hours, (hours == 1) ? "" : "s");
    }
    if (minutes > 0 || hours > 0) { 
        ptr += sprintf(ptr, "%ld minute%s", minutes, (minutes == 1) ? "" : "s");
    }
    if (seconds > 0 && hours == 0) { 
        if (minutes > 0) {
            ptr += sprintf(ptr, " and ");
        }
        ptr += sprintf(ptr, "%ld second%s", seconds, (seconds == 1) ? "" : "s");
    }

    ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon,
    ASD_LogOption_None, "The session will expire in %s", message);
}


bool check_idle_timeout(struct timeval* last_activity_time,
                        bool* send_idle_warning_message, long idle_timeout_ms,
                        long warning_time_ms)
{
    struct timeval current_time;
    gettimeofday(&current_time, NULL);
    long elapsed_time_ms =
        (current_time.tv_sec - last_activity_time->tv_sec) * MSTOSEC;
    elapsed_time_ms +=
        (current_time.tv_usec - last_activity_time->tv_usec) / MSTOSEC;

    if (!*send_idle_warning_message && elapsed_time_ms > warning_time_ms)
    {
        send_warning_message(idle_timeout_ms, warning_time_ms);
        *send_idle_warning_message = true;
    }

    if (elapsed_time_ms > idle_timeout_ms)
    {
        ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon, ASD_LogOption_None,
                "Time limit reached, disconnect");
        return true; // Idle timeout occurred
    }

    return false; // No idle timeout
}

STATUS request_processing_loop(asd_state* state)
{
    STATUS result = ST_OK;
    struct pollfd poll_fds[MAX_FDS] = {{0}};

    struct timeval last_activity_time;
    gettimeofday(&last_activity_time, NULL);
    bool send_idle_warning_message = false;
    long warning_time = main_state.config.timecfg.idle_timeout * 0.9;
    poll_fds[HOST_FD_INDEX].fd = state->host_fd;
    poll_fds[HOST_FD_INDEX].events = POLLIN;
    while (1)
    {
        session_fdarr_t session_fds = {-1};
        int n_clients = 0, i;
        int n_gpios = 0;
        int n_poll_ret = -1;
        int n_timeout = -1;       // infinite
        int n_poll_timeout = 10;  // 10 milliseconds
        int client_fd_index = 0;
        asd_target_interface_events target_events;

        if (is_connected && main_state.config.timecfg.is_timeout_enabled)
        {
            if (check_idle_timeout(&last_activity_time,
                                   &send_idle_warning_message,
                                   main_state.config.timecfg.idle_timeout,
                                   warning_time))
            {
                close_connection(state);
                gettimeofday(&last_activity_time, NULL);
                send_idle_warning_message = false;
                continue;
            }
        }
        if (asd_api_target_ioctl(NULL, &target_events,
                                 IOCTL_TARGET_GET_PIN_FDS) == ST_OK)
        {
            n_gpios = target_events.num_fds;
            for (i = 0; i < n_gpios; i++)
            {
                poll_fds[GPIO_FD_INDEX + i] = target_events.fds[i];
            }
        }
        if (result == ST_OK)
        {
            client_fd_index = GPIO_FD_INDEX + n_gpios;
            if (session_getfds(state->session, &session_fds, &n_clients,
                               &n_timeout) != ST_OK)
            {
#ifdef ENABLE_DEBUG_LOGGING
                ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon,
                        ASD_LogOption_None, "Cannot get client session fds!");
#endif
                result = ST_ERR;
            }
            else
            {
                for (i = 0; i < n_clients; i++)
                {
                    poll_fds[client_fd_index + i].fd = session_fds[i];
                    poll_fds[client_fd_index + i].events = POLLIN;
                }
            }
        }
        if (result == ST_OK)
        {
            // Processing network events
            n_poll_ret = poll(poll_fds, (nfds_t)(client_fd_index + n_clients),
                              n_poll_timeout);

            if (n_poll_ret == -1)      // poll error
            {
                result = ST_ERR;
            }
            else if (n_poll_ret > 0)   // poll returned with network events
            {
                if (poll_fds[HOST_FD_INDEX].revents & POLLIN)
                {
                    process_new_client(state, poll_fds, MAX_FDS, &n_clients,
                                       client_fd_index);
                }
                process_all_client_messages(
                    state, (const struct pollfd*)(&poll_fds[client_fd_index]),
                    (size_t)n_clients);

                if (is_connected)
                {
                    gettimeofday(&last_activity_time,
                                 NULL); // Update last activity time
                    send_idle_warning_message = false;
                }
            }
        }
        if (result == ST_OK)
        {
            if (n_gpios > 0)
            {
                poll_asd_target_interface_events poll_target_fds;
                poll_target_fds.poll_fds = &poll_fds[GPIO_FD_INDEX];
                poll_target_fds.num_fds = n_gpios;

                if (asd_api_target_ioctl(
                        &poll_target_fds, NULL,
                        IOCTL_TARGET_PROCESS_ALL_PIN_EVENTS) != ST_OK)
                {
                    close_connection(state);
                    continue;
                }
            }
        }
        if (result != ST_OK)
            break;
    }
    return result;
}

STATUS close_connection(asd_state* state)
{
    STATUS result = ST_OK;
    extnet_conn_t authd_conn;

    if (session_get_authenticated_conn(state->session, &authd_conn) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon, ASD_LogOption_None,
                "Authorized client already disconnected.");
    }
    else
    {
        ASD_log(ASD_LogLevel_Warning, ASD_LogStream_Daemon, ASD_LogOption_None,
                "Disconnecting client.");
        result = on_client_disconnect(state);
        if (result == ST_OK)
            session_close(state->session, &authd_conn);
    }
    return result;
}

STATUS process_new_client(asd_state* state, struct pollfd* poll_fds,
                          size_t num_fds, int* num_clients, int client_index)
{
    ASD_log(ASD_LogLevel_Warning, ASD_LogStream_Daemon, ASD_LogOption_None,
            "Client Connecting.");
    extnet_conn_t new_extconn = {0};
    STATUS result = ST_OK;

    if (!state || !poll_fds || !num_clients)
        result = ST_ERR;

    if (result == ST_OK)
    {
        result = extnet_accept_connection(state->extnet, state->host_fd,
                                          &new_extconn);
        if (result != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None,
                    "Failed to accept incoming connection.");
            on_connection_aborted();
        }
    }

    if (result == ST_OK)
    {
        result = session_open(state->session, &new_extconn);
        if (result != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None,
                    "Unable to add session for new connection fd %d",
                    new_extconn.sockfd);
            extnet_close_client(state->extnet, &new_extconn);
        }
        else
        {
            // Set flag is connected to true for timeout use
            is_connected = true;
        }
    }

    if (result == ST_OK && state->args.session.e_auth_type == AUTH_HDLR_NONE)
    {
        /* Special case where auth is not required.
         * Stuff fd to the poll_fds array to immediately
         * process the connection. Otherwise it may be
         * timed out as unauthenticated. */
        if (client_index + (*num_clients) < num_fds)
        {
            poll_fds[client_index + *num_clients].fd = new_extconn.sockfd;
            poll_fds[client_index + *num_clients].revents |= POLLIN;
            (*num_clients)++;
        }
        // Set flag is connected to true for timeout use
        is_connected = true;
    }
    return result;
}

STATUS process_all_client_messages(asd_state* state,
                                   const struct pollfd* poll_fds,
                                   size_t num_fds)
{
    STATUS result = ST_OK;
    if (!state || !poll_fds)
    {
        result = ST_ERR;
    }
    else
    {
        session_close_expired_unauth(state->session);

        for (int i = 0; i < num_fds; i++)
        {
            struct pollfd poll_fd = poll_fds[i];
            if ((poll_fd.revents & POLLIN) == POLLIN)
            {
                STATUS client_result = process_client_message(state, poll_fd);

                // If we error processing 1 client, we will
                // still process the others
                if (client_result != ST_OK)
                    result = client_result;
            }
        }
    }
    return result;
}

bool is_data_pending(void)
{
    return b_data_pending;
}

STATUS process_client_message(asd_state* state, const struct pollfd poll_fd)
{
    STATUS result = ST_OK;
    b_data_pending = false;

    if (!state)
        result = ST_ERR;

    if (result == ST_OK)
    {
        p_extconn = session_lookup_conn(state->session, poll_fd.fd);
        if (!p_extconn)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None, "Session for fd %d vanished!",
                    poll_fd.fd);
            result = ST_ERR;
        }
    }

    if (result == ST_OK)
    {
        result = session_get_data_pending(state->session, p_extconn,
                                          &b_data_pending);
        if (result != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None,
                    "Cannot get session data pending for fd %d!", poll_fd.fd);
        }
    }

    if (result == ST_OK && (b_data_pending || poll_fd.revents & POLLIN))
    {
        // Drive the non-blocking transport handshake to completion before
        // authentication. Keeps the single event loop responsive under a
        // slow-handshake (DoS) attack instead of blocking in SSL_accept().
        if (!p_extconn->b_handshake_complete)
        {
            result = state->extnet->p_hdlrs->process_handshake(state->extnet,
                                                               p_extconn);
            if (result != ST_OK)
            {
                // Handshake failed or exceeded its deadline; drop the client.
                session_close(state->session, p_extconn);
            }
            // If still pending or just completed, authentication runs on a
            // later poll wakeup when the client sends its credentials.
        }
        else
        {
            result = ensure_client_authenticated(state, p_extconn);

            if (result == ST_OK)
            {
                result = asd_api_target_ioctl(NULL, NULL,
                                              IOCTL_TARGET_PROCESS_MSG);
                if (result != ST_OK)
                {
                    on_client_disconnect(state);
                    session_close(state->session, p_extconn);
                }
                else
                {
                    result = session_set_data_pending(state->session,
                                                      p_extconn, b_data_pending);
                }
            }
        }
    }
    return result;
}

size_t read_data(void* buffer, size_t length)
{
    size_t size = 0;
    if (p_extconn && buffer)
    {

        int cnt = extnet_recv(main_state.extnet, p_extconn, buffer, length,
                              &b_data_pending);

        if (cnt < 1)
        {
            if (cnt == 0)
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                        ASD_LogOption_None, "Client disconnected");
            else
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                        ASD_LogOption_None, "Socket buffer receive failed: %d",
                        cnt);
        }
        else
        {
            size = (size_t) cnt;
        }
    }
    return size;
}

static void send_remote_log_message(ASD_LogLevel asd_level,
                                    ASD_LogStream asd_stream,
                                    const char* message)
{
    asd_target_interface_remote_log remote_log = {
        asd_level,
        asd_stream,
        message
    };
    asd_api_target_ioctl(&remote_log, NULL, IOCTL_TARGET_SEND_REMOTE_LOG_MSG);
}

STATUS ensure_client_authenticated(asd_state* state, extnet_conn_t* p_extconn)
{
    STATUS result = ST_ERR;
    if (state && p_extconn)
    {
        result = session_already_authenticated(state->session, p_extconn);
        if (result != ST_OK)
        {
            // Authenticate the client
            result =
                auth_client_handshake(state->session, state->extnet, p_extconn);
            if (result == ST_OK)
            {
                result = session_auth_complete(state->session, p_extconn);
            }
            if (result == ST_OK)
            {
                // Handshake and authentication stay non-blocking (DoS
                // protection); the authenticated session uses bounded
                // blocking I/O so high-latency links don't drop it.
                result = extnet_set_session_blocking(state->extnet, p_extconn);
            }
            if (result == ST_OK)
            {
#ifdef ENABLE_DEBUG_LOGGING
                ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon,
                        ASD_LogOption_None,
                        "Session on fd %d now authenticated",
                        p_extconn->sockfd);
#endif

                result = on_client_connect(state, p_extconn);
                if (result != ST_OK)
                {
                    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                            ASD_LogOption_None, "Connection attempt failed.");
                    on_client_disconnect(state);
                }
            }

            if (result != ST_OK)
            {
                on_connection_aborted();
                session_close(state->session, p_extconn);
            }
        }
    }
    return result;
}

STATUS on_client_connect(asd_state* state, extnet_conn_t* p_extcon)
{
    STATUS result = ST_OK;
    static bus_options target_bus_options;
    static ftdi_chain_config fetched_ftdi_chains[MAX_SCAN_CHAINS];
    static ASD_CHAIN_TYPE fetched_chain_types[MAX_SCAN_CHAINS];

    if (!state || !p_extcon)
    {
        result = ST_ERR;
    }

    if (result == ST_OK)
    {
#ifdef ENABLE_DEBUG_LOGGING
        ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon, ASD_LogOption_None,
                "Preparing for client connection");
#endif

        log_client_address(p_extcon);

        asd_target_interface_platform_config platform_cfg = {
            .busopt = &target_bus_options,
            .cfg = &state->config,
        };
        if (asd_api_target_ioctl(NULL, &platform_cfg,
                                 IOCTL_TARGET_GET_PLATFORM_BUS_CONFIG) != ST_OK)
        {
#ifdef ENABLE_DEBUG_LOGGING
            ASD_log(ASD_LogLevel_Warning, ASD_LogStream_Daemon,
                    ASD_LogOption_No_Remote,
                    "Failed to read i2c/i3c platform config");
#endif
            // Non-fatal: proceed with all buses disabled (JTAG-only).
            // target_bus_options is already initialized to
            // BUS_CONFIG_NOT_ALLOWED by target_get_platform_config.
        }

        // set_config_defaults() below resets any FTDI chain not sourced
        // from the CLI, so snapshot what was just read from dbus and
        // reapply it afterwards (mirrors the FTDI ioctl previously being
        // issued after set_config_defaults).
        memcpy(fetched_ftdi_chains, state->config.buscfg.ftdi_chains,
               sizeof(fetched_ftdi_chains));
        memcpy(fetched_chain_types, state->config.jtag.chains_type,
               sizeof(fetched_chain_types));

        if (state->args.busopt.enable_i2c || state->args.busopt.enable_i3c ||
            state->args.busopt.enable_spp)
        {
            result = set_config_defaults(&state->config, &state->args.busopt,
                                         &state->args.timeout);
        }
        else
        {
            for (int i = 0; i < MAX_IxC_BUSES + MAX_SPP_BUSES; i++)
            {
                if (target_bus_options.bus_config_type[i] == BUS_CONFIG_I2C)
                {
                    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                            ASD_LogOption_No_Remote, "Enabling I2C bus: %d",
                            target_bus_options.bus_config_map[i]);
                }
                if (target_bus_options.bus_config_type[i] == BUS_CONFIG_I3C)
                {
                    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                            ASD_LogOption_No_Remote, "Enabling I3C bus: %d",
                            target_bus_options.bus_config_map[i]);
                }
                if (target_bus_options.bus_config_type[i] == BUS_CONFIG_SPP)
                {
                    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                            ASD_LogOption_No_Remote, "Enabling i3c_dbg bus: %d",
                            target_bus_options.bus_config_map[i]);
                }
            }
            result = set_config_defaults(&state->config, &target_bus_options,
                                         &state->args.timeout);
        }

        // Restore the dbus-sourced FTDI chains that set_config_defaults()
        // just reset; CLI (APP_PARAM) overrides are untouched by defaults
        // already, so only chains fetched from dbus need reapplying.
        for (int i = 0; i < MAX_SCAN_CHAINS; i++)
        {
            if (fetched_ftdi_chains[i].source == FTDI_CONFIG_SOURCE_DBUS)
            {
                state->config.buscfg.ftdi_chains[i] = fetched_ftdi_chains[i];
                state->config.jtag.chains_type[i] = fetched_chain_types[i];
            }
        }
    }

    if (result == ST_OK)
    {
        result = asd_api_target_init(&state->config);
        if (result != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None, "Failed to init asd_msg.");
        }
    }

    if (result == ST_OK)
    {
        init_logging_map();
        ASD_initialize_log_settings(
            state->args.log_level, state->args.log_streams,
            state->args.use_syslog, state->args.log_timestamp_enable,
            main_should_remote_log, send_remote_log_message);
    }

    return result;
}

// Without libsystemd the event goes to syslog, without the Redfish fields.
static int log_system_event(const char* message, const char* redfish_id,
                            const char* redfish_args)
{
#ifdef ASD_DBUS_SUPPORT
    if (redfish_args != NULL)
    {
        return sd_journal_send("MESSAGE=%s", message, "PRIORITY=%i", LOG_INFO,
                               "REDFISH_MESSAGE_ID=%s", redfish_id,
                               "REDFISH_MESSAGE_ARGS=%s", redfish_args, NULL);
    }
    return sd_journal_send("MESSAGE=%s", message, "PRIORITY=%i", LOG_INFO,
                           "REDFISH_MESSAGE_ID=%s", redfish_id, NULL);
#else
    (void)redfish_id;
    syslog(LOG_INFO, "%s%s%s", message, redfish_args ? " " : "",
           redfish_args ? redfish_args : "");
    return 0;
#endif
}

void log_client_address(const extnet_conn_t* p_extcon)
{
    struct sockaddr_in6 addr;
    uint8_t client_addr[INET6_ADDRSTRLEN];
    socklen_t addr_sz = sizeof(addr);
    int retcode = 0;

    if (!getpeername(p_extcon->sockfd, (struct sockaddr*)&addr, &addr_sz))
    {
        if (inet_ntop(AF_INET6, &addr.sin6_addr, client_addr,
                      sizeof(client_addr)))
        {
            ASD_log(ASD_LogLevel_Info, ASD_LogStream_Daemon, ASD_LogOption_None,
                    "client %s connected", client_addr);
        }
        else
        {
            if (strcpy_s(client_addr, INET6_ADDRSTRLEN, "address unknown"))
            {
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                        ASD_LogOption_None, "strcpy_safe: address unknown");
            }
        }
#ifdef ENABLE_DEBUG_LOGGING
        ASD_log(ASD_LogLevel_Info, ASD_LogStream_Daemon, ASD_LogOption_None,
                "ASD is now connected %s", client_addr);
#endif
        // Log ASD connection event into the systems logs
        retcode = log_system_event("At-Scale-Debug is now connected",
                                   "OpenBMC.0.1.AtScaleDebugConnected",
                                   (const char*)client_addr);
        if (retcode < 0)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None, "sd_journal_send failed %d", retcode);
        }
    }
}

STATUS on_client_disconnect(asd_state* state)
{
    STATUS result = ST_OK;
    int retcode;

    if (!state)
    {
        result = ST_ERR;
    }

    if (result == ST_OK)
    {
        is_connected = false;
#ifdef ENABLE_DEBUG_LOGGING
        ASD_log(ASD_LogLevel_Debug, ASD_LogStream_Daemon, ASD_LogOption_None,
                "Cleaning up after client connection");
#endif

        result = set_config_defaults(&state->config, &state->args.busopt,
                                     &state->args.timeout);
    }

    if (result == ST_OK)
    {
        ASD_initialize_log_settings(state->args.log_level,
                                    state->args.log_streams,
                                    state->args.use_syslog,
                                    state->args.log_timestamp_enable,
                                    NULL, NULL);

        if (asd_api_target_deinit() != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None,
                    "Failed to de-initialize the asd_msg");
            result = ST_ERR;
        }
    }

    if (result == ST_OK)
    {
#ifdef ENABLE_DEBUG_LOGGING
        ASD_log(ASD_LogLevel_Info, ASD_LogStream_Daemon, ASD_LogOption_None,
                "ASD is now disconnected");
#endif
        // Log ASD connection event into the systems logs
        retcode = log_system_event("At-Scale-Debug is now disconnected",
                                   "OpenBMC.0.1.AtScaleDebugDisconnected",
                                   NULL);

        if (retcode < 0)
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon,
                    ASD_LogOption_None, "sd_journal_send failed %d", retcode);
        }
    }
    return result;
}

void on_connection_aborted(void)
{
    int retcode = 0;
    // log connection aborted
#ifdef ENABLE_DEBUG_LOGGING
    ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon, ASD_LogOption_None,
            "ASD connection aborted");
#endif
    retcode = log_system_event("At-Scale-Debug connection failed",
                               "OpenBMC.0.1.AtScaleDebugConnectionFailed",
                               NULL);

    if (retcode < 0)
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_Daemon, ASD_LogOption_None,
                "sd_journal_send failed %d", retcode);
    }
}
