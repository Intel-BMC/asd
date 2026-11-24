#ifndef FTDI_HANDLER_H
#define FTDI_HANDLER_H


#include "mpsse.h"
#include <unistd.h>
#include "asd_common.h"
#include "config.h"
#include "logging.h"
#include "jtag_handler.h"


#define DRMAXPADSIZE 250
#define IRMAXPADSIZE 2000
#define CHUNK_SIZE 128
#define TX_BUF (4096)

typedef struct ftdi_setup
{
    uint16_t VID;
    uint16_t PID;
    uint8_t channel;
    uint32_t devices;
    char* description;
    uint32_t clock_divisor;
    int device;
} ftdi_setup;

typedef struct FTDI_Chain_State
{
    FTDI_Device ftdi;
    enum tapState_t tap_state;
    unsigned char padDataOne[IRMAXPADSIZE / 8];
    unsigned char padDataZero[IRMAXPADSIZE / 8];
    JTAGShiftPadding shift_padding;
    JTAGScanState scan_state;
} FTDI_Chain_State;

typedef struct FTDI_GPIO_State
{
    int pin_map[NUM_GPIOS];
    uint8_t last_state;
    bool polling;
    int timer_fd;
} FTDI_GPIO_State;

typedef struct FTDI_Handler
{
    int found_devices;
    FTDI_Chain_State chains[MAX_SCAN_CHAINS];
    FTDI_Chain_State* active_chain;
    FTDI_GPIO_State ftdi_gpio;
} FTDI_Handler;

FTDI_Handler* FTDIHandler();
STATUS FTDI_deinitialize(FTDI_Handler* state);
STATUS FTDI_shift(FTDI_Handler* state, unsigned int number_of_bits,
                  unsigned int input_bytes, unsigned char* input,
                  unsigned int output_bytes, unsigned char* output,
                  enum tapState_t end_tap_state);
STATUS FTDI_initialize(FTDI_Handler* state, const ftdi_chain_config* chains,
                       const ASD_CHAIN_TYPE* chain_types);
STATUS FTDI_tap_reset(FTDI_Handler* state);
STATUS FTDI_set_tap_state(FTDI_Handler* chain, enum tapState_t final_tap_state);
STATUS perform_shift_ftdi(FTDI_Handler* state, unsigned int number_of_bits,
                     unsigned int input_bytes, unsigned char* input,
                     unsigned int output_bytes, unsigned char* output,
                     enum tapState_t current_tap_state,
                     enum tapState_t end_tap_state);
void state_status(struct FTDI_Handler* ftdi);
STATUS FTDI_wait_cycles(FTDI_Handler* state, unsigned int number_of_cycles);
STATUS FTDI_set_active_chain(FTDI_Handler* state, scanChain chain);
STATUS FTDI_set_jtag_tck(FTDI_Handler* state, unsigned int tck);
STATUS FTDI_set_padding(FTDI_Handler* state, const JTAGPaddingTypes padding,
                        const unsigned int value);
STATUS FTDI_get_tap_state(FTDI_Handler* state, enum jtag_states* tap_state);
STATUS FTDI_get_config_override(unsigned int chain, ftdi_chain_config* ftdi_cfg);
STATUS FTDI_resolve_config(config* cfg);
#endif
