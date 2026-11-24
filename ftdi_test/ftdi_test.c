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

#include <stdio.h>
#include "ftdi_test.h"
#include <getopt.h>
#include <safe_mem_lib.h>
#include <safe_str_lib.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef timersub
#define timersub(a, b, result)                                                 \
    do                                                                         \
    {                                                                          \
        (result)->tv_sec = (a)->tv_sec - (b)->tv_sec;                          \
        (result)->tv_usec = (a)->tv_usec - (b)->tv_usec;                       \
        if ((result)->tv_usec < 0)                                             \
        {                                                                      \
            --(result)->tv_sec;                                                \
            (result)->tv_usec += 1000000;                                      \
        }                                                                      \
    } while (0)
#endif

bool continue_loop = true;
const ASD_LogStream stream = ASD_LogStream_Test;
const ASD_LogOption option = ASD_LogOption_None;
uint64_t failures = 0;
const ir_shift_size_map ir_map[] = {{0x0E7BB013, IR14_SHIFT_SIZE},
                                    {0x00044113, IR16_SHIFT_SIZE},
                                    {0x00111113, IR16_SHIFT_SIZE},
                                    {0x00133113, IR16_SHIFT_SIZE},
                                    {0x0E7C5013, IR14_SHIFT_SIZE},
                                    {0x00155113, IR16_SHIFT_SIZE},
                                    {0x00128113, IR12_SHIFT_SIZE},
                                    {0x00125113, IR16_SHIFT_SIZE},
                                    {0x00138113, IR12_SHIFT_SIZE},
                                    {0x0E7D4113, IR08_SHIFT_SIZE},
                                    {0x0012d113, IR16_SHIFT_SIZE},
                                    {0x00168113, IR12_SHIFT_SIZE},
                                    {0x020034E5, IR05_SHIFT_SIZE}};

#define MAP_LINE_SIZE 55
char ir_size_map_str[((sizeof(ir_map)/sizeof(ir_shift_size_map)) + 6) * MAP_LINE_SIZE];

#ifndef UNIT_TEST_MAIN
int main(int argc, char** argv)
{
    return ftdi_test_main(argc, argv);
}
#endif


int countSetBits(int n) {
    int count = 0;
    while (n) {
        n &= (n - 1);
        count++;
    }
    return count;
}

int ftdi_test_main(int argc, char** argv)
{
    FTDI_Handler* state = NULL;
    uncore_info uncore;
    explicit_bzero(uncore.idcode, sizeof(uncore.idcode));
    uncore.numUncores = 0;
    ftdi_test_args args;
    bool result;
    signal(SIGINT, interrupt_handler); // catch ctrl-c

    ASD_initialize_log_settings(DEFAULT_LOG_LEVEL, DEFAULT_LOG_STREAMS, false,
                                false, NULL, NULL);

    result = parse_arguments(argc, argv, &args);

    ASD_initialize_log_settings(args.log_level, args.log_streams, false, false,
                                NULL, NULL);

    if (!result)
        return ST_ERR;

    if (result)
    {
        state = init_jtag(&args);
        result = state != NULL;
    }

    if (!result || state == NULL)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "No FTDI device found. Is a device connected?");
        return ST_ERR;
    }

    ASD_log(ASD_LogLevel_Debug, stream, option, "Open scan chains: %d",
            countSetBits(state->found_devices));
    for (uint8_t u = 0; u < MAX_SCAN_CHAINS; u++)
    {
        if ((state->found_devices & (1u << u)) == 0)
            continue;

        result = FTDI_set_active_chain(state, u) != ST_ERR;
        if (result)
            result = uncore_discovery(state, &uncore, &args);


        if (result)
        {
            if (args.ir_shift_size == 0)
            {
                args.ir_shift_size = DEFAULT_IR_SHIFT_SIZE;
                // Use lookup table to get the right ir_shift_size from idcode
                int n = sizeof(ir_map)/sizeof(ir_shift_size_map);
                for (int i = 0; i < n; i++)
                {
                    if ((uncore.idcode[0] & IR_SIG_MASK) == ir_map[i].signature)
                    {
                        args.ir_shift_size = ir_map[i].ir_shift_size;
                        break;
                    }
                }
                ASD_log(ASD_LogLevel_Debug, stream, option,
                        "Using 0x%x for ir_shift_size", args.ir_shift_size);
            }
            result = reset_jtag_to_RTI(state);
        }

        if (result)
        {
            result = ftdi_test(state, &uncore, &args);
        }

        deinit(&state->active_chain->ftdi);
    }
    return ST_OK;
}

// interrupt handler for ctrl-c
void interrupt_handler(int dummy)
{
    (void)dummy;
    continue_loop = false;
}

bool parse_arguments(int argc, char** argv, ftdi_test_args* args)
{
    int c = 0;
    opterr = 0; // prevent getopt_long from printing shell messages
    failures = 0;
    // Set Default argument values.
    args->human_readable = DEFAULT_TAP_DATA_PATTERN;
    args->ir_shift_size = 0;
    args->loop_forever = false;
    args->numIterations = DEFAULT_NUMBER_TEST_ITERATIONS;
    args->ir_value = DEFAULT_IR_VALUE;
    args->dr_shift_size = DEFAULT_DR_SHIFT_SIZE;
    args->manual_mode = DEFAULT_TO_MANUAL_MODE;
    args->count_mode = false;
    args->random_mode = false;
    args->mode = DEFAULT_JTAG_CONTROLLER_MODE;
    args->tck = DEFAULT_JTAG_TCK;
    args->log_level = DEFAULT_LOG_LEVEL;
    args->log_streams = DEFAULT_LOG_STREAMS;
    args->VID = DEFAULT_VID;
    args->PID = DEFAULT_PID;
    args->channel = DEFAULT_INTERFACE;
    args->clock_divisor = DEFAULT_CLOCK_DIVISOR;
    args->chain = SCAN_CHAIN_0;

    memset_s(args->description, sizeof(args->description), 0, 20);
    snprintf((char*)args->description, sizeof(args->description), "%s",
             FTDI_TEST_DEFAULT_DESCRIPTION);

    enum
    {
        ARG_IR_SIZE = 256,
        ARG_DR_SIZE,
        ARG_IR_VALUE,
        ARG_DR_OVERSHIFT,
        ARG_LOG_LEVEL,
        ARG_LOG_STREAMS,
        ARG_HELP,
        ARG_VID,
        ARG_PID,
        ARG_CHANNEL,
        ARG_DIVISOR,
        ARG_CHAIN,
        ARG_DESCRIPTION,
    };

    struct option opts[] = {
        {"ir-size", 1, NULL, ARG_IR_SIZE},
        {"dr-size", 1, NULL, ARG_DR_SIZE},
        {"ir-value", 1, NULL, ARG_IR_VALUE},
        {"dr-overshift", 1, NULL, ARG_DR_OVERSHIFT},
        {"log-level", 1, NULL, ARG_LOG_LEVEL},
        {"log-streams", 1, NULL, ARG_LOG_STREAMS},
        {"help", 0, NULL, ARG_HELP},
        {"vid", 1, NULL, ARG_VID},
        {"pid", 1, NULL, ARG_PID},
        {"channel", 1, NULL, ARG_CHANNEL},
        {"divisor", 1, NULL, ARG_DIVISOR},
        {"chain",1, NULL, ARG_CHAIN},
        {"description",1, NULL, ARG_DESCRIPTION},
        {NULL, 0, NULL, 0},
    };

    load_ir_size_map_str();

    while ((c = getopt_long(argc, argv, "fcri:ht:?", opts, NULL)) != -1)
    {
        switch (c)
        {
            case 'f':
                args->loop_forever = true;
                break;

            case 'c':
                args->count_mode = true;
                break;

            case 'r':
                args->random_mode = true;
                break;

            case 'i':
                if ((args->numIterations = (int)strtol(optarg, NULL, 10)) <= 0)
                {
                    showUsage(argv);
                    return false;
                }
                break;

            case 'h':
                args->mode = HW_MODE;
                break;

            case 't':
                args->tck = (unsigned int)strtol(optarg, NULL, 10);
                break;

            case ARG_IR_SIZE:
                args->ir_shift_size = (unsigned int)strtol(optarg, NULL, 16);
                if (args->ir_shift_size > MAX_IR_SHIFT_SIZE)
                {
                    showUsage(argv);
                    return false;
                }
                if (args->ir_shift_size != DEFAULT_IR_SHIFT_SIZE &&
                    args->ir_shift_size != IR14_SHIFT_SIZE &&
                    args->ir_shift_size != IR16_SHIFT_SIZE)
                {
                    ASD_log(ASD_LogLevel_Warning, stream, option,
                            "IR shift size should be 0xb for 14nm-family, 0xe"
                            " for 10nm-family and 0x10 for Intel 7 family."
                            " IR shift size given value = %d.",
                            args->ir_shift_size);
                }
                break;

            case ARG_DR_SIZE:
                args->dr_shift_size = (unsigned int)strtol(optarg, NULL, 16);
                args->manual_mode = true;
                if (args->dr_shift_size > MAX_DR_SHIFT_SIZE)
                {
                    showUsage(argv);
                    return false;
                }
                break;

            case ARG_IR_VALUE:
                args->ir_value = (unsigned int)strtol(optarg, NULL, 16);
                args->manual_mode = true;
                break;

            case ARG_DR_OVERSHIFT:
                args->human_readable = strtoull(optarg, NULL, 16);
                break;

            case ARG_LOG_LEVEL:
                if (!strtolevel(optarg, &args->log_level))
                {
                    showUsage(argv);
                    return false;
                }
                break;

            case ARG_LOG_STREAMS:
                if (!strtostreams(optarg, &args->log_streams))
                {
                    showUsage(argv);
                    return false;
                }
                break;
            case ARG_PID:
                args->PID = (unsigned int)strtol(optarg, NULL, 16);
                break;
            case ARG_VID:
                args->VID = (unsigned int)strtol(optarg, NULL, 16);
                break;
            case ARG_CHANNEL:
                args->channel = (unsigned int)strtol(optarg, NULL, 10);
                if (args->channel > 4)
                {
                    showUsage(argv);
                    return false;
                }
                break;
            case ARG_DIVISOR:
                args->clock_divisor = (unsigned int)strtol(optarg, NULL, 16);
                break;
            case ARG_DESCRIPTION:
                memset_s(args->description, sizeof(args->description), 0, 20);
                snprintf( args->description, 20, "%s", optarg );
                break;
            case ARG_CHAIN:
            {
                long chain = strtol(optarg, NULL, 10);
                if (chain < 0 || chain >= MAX_SCAN_CHAINS)
                {
                    ASD_log(ASD_LogLevel_Error, stream, option,
                            "--chain must be 0..%d", MAX_SCAN_CHAINS - 1);
                    return false;
                }
                args->chain = (uint8_t)chain;
                break;
            }
            case '?':
            case ARG_HELP:
            default:
                showUsage(argv);
                return false;
        }
    }

    if (args->dr_shift_size > MAX_TDO_SIZE * 8)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "DR shift size cannot be larger than %d", MAX_TDO_SIZE * 8);
        showUsage(argv);
        return false;
    }

    if (args->manual_mode)
    {
        ASD_log(ASD_LogLevel_Error, stream, option, "IR Value = 0x%x",
                args->ir_value);
        ASD_log(ASD_LogLevel_Error, stream, option, "IR shift size = 0x%x",
                args->ir_shift_size);
        ASD_log(ASD_LogLevel_Error, stream, option, "DR shift size = 0x%x",
                args->dr_shift_size);
    }
    if (memcpy_s(args->tap_data_pattern, sizeof(args->tap_data_pattern),
                 &args->human_readable, sizeof(args->human_readable)))
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_JTAG, ASD_LogOption_None,
                "memcpy_s: human_readable to tap_data_pattern copy failed.");
        return false;
    }

    return true;
}

void load_ir_size_map_str()
{
    int arr_size = sizeof(ir_map)/sizeof(ir_shift_size_map);
    sprintf_s(&ir_size_map_str[0], MAP_LINE_SIZE,
              "                             +------------+---------+\n");
    sprintf_s(&ir_size_map_str[MAP_LINE_SIZE - 1], MAP_LINE_SIZE,
              "                             |  ID CODE   | IR-SIZE |\n");
    sprintf_s(&ir_size_map_str[(MAP_LINE_SIZE - 1) * 2], MAP_LINE_SIZE,
              "                             +------------+---------+\n");

    for (int i=0; i<arr_size; i++) {
        sprintf_s(&ir_size_map_str[(MAP_LINE_SIZE - 1)*(3 + i)], MAP_LINE_SIZE,
                  "                             | 0x%08x | %d%s   |\n",
                  ir_map[i].signature,
                  ir_map[i].ir_shift_size,
                  ir_map[i].ir_shift_size < 10 ? "    ":
                  ir_map[i].ir_shift_size < 100 ? "   ":
                  ir_map[i].ir_shift_size < 1000 ? "  ": " ");
    }
    sprintf_s(&ir_size_map_str[(MAP_LINE_SIZE-1) * (arr_size+3)], MAP_LINE_SIZE,
              "                             | DEFAULT    | %d%s   |\n",
              DEFAULT_IR_SHIFT_SIZE,
              DEFAULT_IR_SHIFT_SIZE < 10 ? "    ":
              DEFAULT_IR_SHIFT_SIZE < 100 ? "   ":
              DEFAULT_IR_SHIFT_SIZE < 1000 ? "  ": " ");

    sprintf_s(&ir_size_map_str[(MAP_LINE_SIZE-1) * (arr_size+4)], MAP_LINE_SIZE,
              "                             +------------+---------+\n");

}

void showUsage(char** argv)
{
    ASD_log(
        ASD_LogLevel_Error, stream, option,
        "\nVersion: %s \n"
        "Usage: %s [option]\n\n"
        "  -f          Run endlessly until ctrl-c is used\n"
        "  -c          Complete all iterations and count failing cases\n"
        "  -r          Use random pattern\n"
        "  -i <number> Run [number] of iterations (default: %d)\n"
        "  -h          Run in Hardware JTAG mode (default: %s)\n"
        "  -t <number> JTAG tck divisor (default: %d)\n"
        "\n"
        "  --dr-overshift=<hex value> Specify 64bit overscan (default: "
        "0x%llx)\n"
        "  --ir-size=<hex bits>       Specify IR size (max: 0x%x)\n"
        "                             See default IR size setting rules for\n"
        "                             known ID codes in the following table:\n"
        "%s"
        "  --dr-size=<hex bits>       Specify DR size (default: 0x%x) (max: "
        "0x%x)\n"
        "  --ir-value=<hex value>     Specify IR command (default: 0x%x)\n"
        "  --pid=<hex value>          Specify FTDI pid value (default: %x)\n"
        "  --vid=<hex value>          Specify FTDI vid value (default: %x)\n"
        "  --channel=<1-4>            Specify FTDI channel (default: %d)\n"
        "  --divisor=<n>              MPSSE clock divisor 0-65535, so that\n"
        "                             TCK = 6 MHz / (1 + n) (default: %d)\n"
        "                             TCK = 6MHz / (1 + divisor)\n"
        "                               0=6MHz, 4=1.2MHz, 5=1MHz, 59=100kHz\n"
        "  --description=<string>     Match this FTDI product string (default: '%s').\n"
        "                             Empty matches any adapter with the given VID/PID.\n"
        "  --chain=<0-1>              Scan chain to configure (default: %d)\n"
        "  --log-level=<level>        Specify Logging Level (default: %s)\n"
        "                             Levels:\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "  --log-streams=<streams>    Specify Logging Streams (default: %s)\n"
        "                             Multiple streams can be comma "
        "separated.\n"
        "                             Streams:\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "                               %s\n"
        "  --help                     Show this list\n"
        "\n"
        "Examples:\n"
        "\n"
        "Log from the test app and jtag at trace level.\n"
        "     ftdi_test --log-level=trace --log-streams=test,mpsse\n"
        "\n"
        "Read a register, such as SA_TAP_LR_UNIQUEID_CHAIN.\n"
        "     ftdi_test --pid=0x603 --vid=0x403 --channel=1\n"
        "               --description=\"FS1\" --ir-value=0x1e\n"
        "\n",
        asd_version,
        argv[0], DEFAULT_NUMBER_TEST_ITERATIONS,
        DEFAULT_JTAG_CONTROLLER_MODE == SW_MODE ? "SW" : "HW", DEFAULT_JTAG_TCK,
        DEFAULT_TAP_DATA_PATTERN, MAX_IR_SHIFT_SIZE, ir_size_map_str,
        DEFAULT_DR_SHIFT_SIZE, MAX_DR_SHIFT_SIZE, DEFAULT_IR_VALUE,
        DEFAULT_PID, DEFAULT_VID, DEFAULT_INTERFACE, DEFAULT_CLOCK_DIVISOR,
        FTDI_TEST_DEFAULT_DESCRIPTION,
        SCAN_CHAIN_0, ASD_LogLevelString[DEFAULT_LOG_LEVEL],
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
        streamtostring(ASD_LogStream_Network));
}



FTDI_Handler* init_jtag(ftdi_test_args* args)
{
    FTDI_Handler* ftdi = FTDIHandler();
    ftdi_chain_config chains[MAX_SCAN_CHAINS];
    ASD_CHAIN_TYPE chain_types[MAX_SCAN_CHAINS];
    ftdi_chain_config* chain;

    if (ftdi == NULL)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed to initialize FTDI Handler memory.");
        return NULL;
    }

    memset_s(chains, sizeof(chains), 0, sizeof(chains));
    for (int i = 0; i < MAX_SCAN_CHAINS; i++)
        chain_types[i] = ASD_CHAIN_TYPE_JTAG;

    chain = &chains[args->chain];
    chain->configured = true;
    chain->vid = args->VID;
    chain->pid = args->PID;
    chain->channel = args->channel;
    chain->clock_divisor = args->clock_divisor;
    snprintf((char*)chain->description, sizeof(chain->description), "%s",
             args->description);
    chain->source = FTDI_CONFIG_SOURCE_APP_PARAM;
    chain_types[args->chain] = ASD_CHAIN_TYPE_FTDI;

    if (FTDI_initialize(ftdi, chains, chain_types) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed to initialize FTDI handler.");
        free(ftdi);
        ftdi = NULL;
    }
    return ftdi;
}



bool uncore_discovery(FTDI_Handler* state, uncore_info* uncore,
                      ftdi_test_args* args)
{
    char prefix[32];
    unsigned int shift_size = UNCORE_DISCOVERY_SHIFT_SIZE_IN_BITS;
    unsigned int index = 0;
    unsigned char tdo[MAX_TDO_SIZE];

    if (!reset_jtag_to_RTI(state))
        return false;
    if (FTDI_set_tap_state(state, SHIFT_DR) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Unable to set the tap state to ShfDR.");
        return false;
    }

    memset_s(tdo, sizeof(tdo), 0xff, sizeof(tdo));

    // shift empty array, plus our known pattern so that we can hopefully
    // read out all of the idcodes on the target system
    if (FTDI_shift(state, shift_size, sizeof(args->tap_data_pattern),
                   (unsigned char*)&args->tap_data_pattern, sizeof(tdo),
                   (unsigned char*)&tdo, RUN_TEST_IDLE) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Uncore discovery shift failed.");
        return false;
    }

    // this assumes that the idcodes are byte aligned since the spec says
    // they are 32bits each.
    // shift empty array, plus our known pattern so that we can hopefully
    // read out all of the idcodes on the target system
    index = find_pattern(tdo, shift_size, args->tap_data_pattern) * 8;
    if (index > 0)
    {
        ASD_log(ASD_LogLevel_Info, stream, option,
                "Found TDI data on TDO after %d bits.", index);
    }
    else
    {
        ASD_log(
            ASD_LogLevel_Warning, stream, option,
            "TDI data was not seen on TDO.  Please ensure the target is on.");
        ASD_log(
            ASD_LogLevel_Warning, stream, option,
            "Here is the first %d bits of data seen on TDO that might help to "
            "debug the problem:",
            shift_size);
        ASD_log_buffer(ASD_LogLevel_Warning, stream, option, tdo,
                       (shift_size / 8), "TDO");
        return false;
    }

    // The number of uncores in the system will be the number of bits in the
    // shiftDR / 32 bits (each id code is 32 bits)
    uncore->numUncores = index / 32;
    ASD_log(ASD_LogLevel_Info, stream, option, "Found %d possible device%s",
            uncore->numUncores, (uncore->numUncores == 1) ? "" : "s");
    for (int i = 0; i < uncore->numUncores; i++)
    {
        sprintf_s(prefix, sizeof(prefix), "Device %d ", i );
        ASD_log_shift(ASD_LogLevel_Info, stream, option, 32, 4, &tdo[i * 4],
                      prefix);
    }
    ASD_log_shift(ASD_LogLevel_Info, stream, option, 64, 8,
                  &tdo[uncore->numUncores * 4], "Overshift");
    // save the idcodes for later comparison
    if (memcpy_s(uncore->idcode, sizeof(uncore->idcode), tdo,
                 4 * uncore->numUncores))
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_JTAG, ASD_LogOption_None,
                "memcpy_s: tdo to uncore->idcode \
				copy buffer failed.");
        return false;
    }

    return true;
}

bool reset_jtag_to_RTI(FTDI_Handler* state)
{
    if(FTDI_set_tap_state(state, TEST_LOGIC_RESET) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Unable to set TLR tap state.");
        return false;
    }
    if (FTDI_set_tap_state(state, RUN_TEST_IDLE) != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Unable to set RTI tap state.");
        return false;
    }
    return true;
}

unsigned int find_pattern(const unsigned char* haystack,
                          unsigned int haystack_size,
                          const unsigned char* needle)
{
    int cmp = 0;
    for (unsigned int i = 0; i < (haystack_size / 8); i++)
    {
        memcmp_s(&haystack[i], sizeof(haystack), (unsigned char*)needle,
                 sizeof(haystack), &cmp);
        if (cmp == 0)
        {
            return i;
        }
    }
    return 0;
}

bool count_jtag_failure(ftdi_test_args* args, unsigned int iteration)
{
    if (args->count_mode && continue_loop)
    {
        failures++;
        return true;
    }
    else
        return false;
}


bool ftdi_test(FTDI_Handler* state, uncore_info* uncore, ftdi_test_args* args)
{
    unsigned char compare_data[MAX_TAPS_SUPPORTED * SIZEOF_ID_CODE + 8];
    unsigned int number_of_bits = 0;
    struct timeval tval_before, tval_after, tval_result;
    unsigned int shift_size = UNCORE_DISCOVERY_SHIFT_SIZE_IN_BITS;
    unsigned char tdo[MAX_TDO_SIZE];
    uint64_t micro_seconds;
    size_t ir_size = ((uncore->numUncores * args->ir_shift_size) + 7) / 8;
    unsigned char ir_command[MAX_TDO_SIZE];
    unsigned int total_bits = 0;
    int cmp = 0;
    int* random_pattern;
    explicit_bzero(&ir_command, ir_size);
    unsigned int i = 0, j = 0, iterations = 0;
    explicit_bzero(&ir_command, sizeof(ir_command));

    // set IR command for each uncore found
    for (i = 0; i < uncore->numUncores; i++)
    {
        for (j = 0; j < args->ir_shift_size; j++)
            shift_left((unsigned char*)&ir_command, ir_size);
        // for now we just support 1 byte IR values.
        ir_command[0] |= (unsigned char)args->ir_value;
    }

    explicit_bzero(compare_data, sizeof(compare_data));
    if (memcpy_s(compare_data, sizeof(compare_data), uncore->idcode,
                 4 * uncore->numUncores))
    {
        ASD_log(ASD_LogLevel_Error, ASD_LogStream_JTAG, ASD_LogOption_None,
                "memcpy_s: uncore->idcode to compare_data copy failed.");
        return false;
    }
    // Init random engine
    if (args->random_mode)
    {
        srand(time(NULL));
    }
    else
    {
        if (memcpy_s(&compare_data[(4 * uncore->numUncores)],
                     sizeof(compare_data) - (4 * uncore->numUncores),
                     args->tap_data_pattern, sizeof(args->tap_data_pattern)))
        {
            ASD_log(ASD_LogLevel_Error, ASD_LogStream_JTAG, ASD_LogOption_None,
                    "memcpy_s: tap_data_pattern to compare_data copy failed.");
            return false;
        }
    }
    gettimeofday(&tval_before, NULL);

    for (iterations = 0; args->loop_forever || iterations < args->numIterations;
         iterations++)
    {
        if (FTDI_set_tap_state(state, SHIFT_IR) != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Unable to set the tap state to jtag_shf_ir.");
            if (count_jtag_failure(args, iterations))
                continue;
            else
                return false;
        }
        //workaround
        number_of_bits = (args->ir_shift_size * uncore->numUncores)-1;
        //number_of_bits = (args->ir_shift_size * uncore->numUncores);

        // ShiftIR and remember to set the end state to something OTHER
        // than ShiftDR since we can't move from shiftIR to ShiftDR
        // directly.
        // Shifting IN IDCODE Instruction 0x2 Intel, 0x1e ARM
        explicit_bzero(tdo, sizeof(tdo));
        if (FTDI_shift(state, number_of_bits, (unsigned int)ir_size,
                       (unsigned char*)&ir_command, sizeof(tdo), tdo, RUN_TEST_IDLE) != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Unable to write IR for idcode.");
            if (count_jtag_failure(args, iterations))
                continue;
            else
                return false;
        }

        total_bits += number_of_bits;

        // ShiftIR and remember to set the end state to something OTHER
        // than ShiftDR since we can't move from shiftIR to ShiftDR
        // directly.

        memset_s(tdo, sizeof(tdo), 0xff, sizeof(tdo));

        if (FTDI_set_tap_state(state,SHIFT_DR) != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Unable to set the tap state to jtag_shf_dr.");
            if (count_jtag_failure(args, iterations))
                continue;
            else
                return false;
        }
        explicit_bzero(tdo, sizeof(tdo));

        number_of_bits = (uncore->numUncores * args->dr_shift_size) +
                         (sizeof(args->tap_data_pattern) * 8);

        // Generate a pattern in random mode
        if (args->random_mode)
        {
            random_pattern = (int*)args->tap_data_pattern;
            random_pattern[0] = rand();
            random_pattern[1] = rand();
            if (memcpy_s(&compare_data[(4 * uncore->numUncores)],
                         sizeof(compare_data) - (4 * uncore->numUncores),
                         args->tap_data_pattern,
                         sizeof(args->tap_data_pattern)))
            {
                ASD_log(ASD_LogLevel_Error, ASD_LogStream_JTAG,
                        ASD_LogOption_None,
                        "memcpy_s: random data to compare_data copy failed.");
                return false;
            }
        }

        if (FTDI_shift(state, number_of_bits, sizeof(args->tap_data_pattern),
                       (unsigned char*)args->tap_data_pattern, sizeof(tdo),
                       (unsigned char*)&tdo, RUN_TEST_IDLE) != ST_OK)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Unable to read DR shift data.");
            if (count_jtag_failure(args, iterations))
                continue;
            else
                return false;
        }

        total_bits += number_of_bits;

        if (args->manual_mode)
        {
            for (i = 0; i < uncore->numUncores; i++)
            {
                ASD_log_shift(ASD_LogLevel_Info, stream, option,
                              args->dr_shift_size, sizeof(tdo), tdo, "Buffer");
                for (j = 0; j < args->dr_shift_size; j++)
                {
                    shift_right(tdo, sizeof(tdo));
                }
            }

            // print what should be the overshift (deadbeef) pattern
            ASD_log_shift(ASD_LogLevel_Info, stream, option,
                          sizeof(args->tap_data_pattern) * 8, sizeof(tdo), tdo,
                          "Overshift");
        }
        else
        {
            memcmp_s(compare_data, sizeof(compare_data), tdo,
                     (number_of_bits + 7) / 8, &cmp);
            if (cmp != 0)
            {
                ASD_log(ASD_LogLevel_Error, stream, option,
                        "TAP results comparison failed on iteration %d",
                        iterations);
                ASD_log_shift(ASD_LogLevel_Error, stream, option,
                              number_of_bits, sizeof(tdo), tdo, "Actual");
                ASD_log_shift(ASD_LogLevel_Error, stream, option,
                              number_of_bits, sizeof(compare_data),
                              compare_data, "Expected");
                if (count_jtag_failure(args, iterations))
                    continue;
                else
                    return false;
            }
        }
        if (continue_loop == false)
            break;
    } // end iterations loop

    gettimeofday(&tval_after, NULL);
    timersub(&tval_after, &tval_before, &tval_result);
    micro_seconds = ((uint64_t)tval_result.tv_sec * (uint64_t)1000000) +
                    (uint64_t)tval_result.tv_usec;

    print_test_results(iterations, micro_seconds, total_bits, failures);

    return true;
}

void shift_left(unsigned char* buffer, size_t buffer_size)
{
    unsigned char carry = 0;
    unsigned char next = 0;
    for (size_t i = 0; i < buffer_size; i++)
    {
        next = (unsigned char)((buffer[i] & 0x80) ? 1 : 0);
        buffer[i] = (buffer[i] << 1) | carry;
        carry = next;
    }
}

void shift_right(unsigned char* buffer, size_t buffer_size)
{
    unsigned char carry = 0;
    unsigned char next = 0;
    for (size_t i = buffer_size; i > 0; --i)
    {
        next = (unsigned char)((buffer[i - 1] & 1) ? 0x80 : 0);
        buffer[i - 1] = carry | (buffer[i - 1] >> 1);
        carry = next;
    }
}

void print_test_results(uint64_t iterations, uint64_t micro_seconds,
                        uint64_t total_bits, uint64_t failures)
{
    ASD_log(ASD_LogLevel_Info, stream, option, "Total bits: %llu", total_bits);
    ASD_log(ASD_LogLevel_Info, stream, option, "Seconds elapsed: %f",
            (float)micro_seconds / 1000000);
    if (micro_seconds != 0)
        ASD_log(ASD_LogLevel_Info, stream, option,
                "Throughput: %llu bps (%f mbps)",
                ((uint64_t)1000000 * total_bits) / micro_seconds,
                (float)(((uint64_t)1000000 * total_bits) / micro_seconds) /
                    1000000);
    else
        ASD_log(ASD_LogLevel_Info, stream, option,
                "(measured zero time, could not compute bandwidth)");

    if (failures == 0)
        ASD_log(ASD_LogLevel_Info, stream, option,
                "Successfully finished %llu iteration%s of idcode with 64 "
                "bits of over-shifted data.",
                iterations, iterations > 1 ? "s" : "");
    else
        ASD_log(ASD_LogLevel_Info, stream, option,
                "Finished %llu iteration%s of idcode with 64 bits of "
                "over-shifted data. A total of %llu failed",
                iterations, iterations > 1 ? "s" : "", failures);
}