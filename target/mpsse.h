// MPSSE (Multi-Protocol Synchronous Serial Engine) is the FTDI mode used to
// clock JTAG data over USB, driving TCK/TMS/TDI and sampling TDO.
#ifndef MPSSE_H
#define MPSSE_H
// Without libftdi, struct ftdi_context below is only used as an opaque pointer.
#ifndef FTDI_DISABLED
#include <ftdi.h>
#endif
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <errno.h>
#include "logging.h"
#include <asd_common.h>
enum tapState_t{
    TEST_LOGIC_RESET=0,
    RUN_TEST_IDLE=1,
    SELECT_DR_SCAN=2,
    CAPTURE_DR=3,
    SHIFT_DR=4,
    EXIT1_DR=5,
    PAUSE_DR=6,
    EXIT2_DR=7,
    UPDATE_DR=8,
    SELECT_IR_SCAN=9,
    CAPTURE_IR=10,
    SHIFT_IR=11,
    EXIT1_IR=12,
    PAUSE_IR=13,
    EXIT2_IR=14,
    UPDATE_IR=15,
    UNKNOWN=999
};
#define OUTPUT_BUFFER_SIZE 131071  // 128K bytes
#define VENDOR_ID 0x0403
#define PRODUCT_ID 0x6010
#define CHUNK_SIZE 128
#define TX_BUF (4096)
#define DEVICE_LATENCY_TIMER_VALUE 16 // 16 milliseconds
#define MAX_NUM_BYTES_USB_WRITE 4096 //32768 // 32KB
#define USBWAIT 20 // 20 milliseconds

typedef struct FTDI_DEVICE
{
    struct ftdi_context *ftdi_ctx;
    bool initialized;
    bool usb_open;
    int VID;
    int PID;
    int channel;
    unsigned char tms_buf[CHUNK_SIZE];
    unsigned char OutputByteBuffer[OUTPUT_BUFFER_SIZE];
    unsigned char usbuf[TX_BUF];
    unsigned int tms_len; /* in Bits*/
    int bptr;
    enum tapState_t tapstate;
    int dwSavedLowPinsValue;
    int dwSavedLowPinsDirection;
    int dwSavedHighPinsValue;
    int dwSavedHighPinsDirection;
    int dwNumBytesToSend;
    int tms_tdi_level;
} FTDI_Device;

void send_ftdi(FTDI_Device* ftdi);
void mpsse_add_cmd(FTDI_Device* ftdi, unsigned char const *const buf, int const len);
void cleantmsbuffer(FTDI_Device* ftdi, int force);
void set_tms(FTDI_Device* ftdi, bool val);
unsigned int ReadBytesFromDevice(FTDI_Device* ftdi, unsigned char * rbuf, unsigned long len);
void ReadWriteCmd(FTDI_Device* ftdi, const unsigned char *tdi, unsigned char *tdo,
                int length, bool last);
void generate_tms(FTDI_Device* ftdi, unsigned char *pat, int length, int force);
int ftdi_list_devices();
int ftdi_sync(FTDI_Device* ftdi);
STATUS InitDevice(FTDI_Device* ftdi, int VID, int PID, int channel, const char* description, const char* serial, unsigned int clock_divisor);
int change_interface(FTDI_Device* ftdi, int channel);
STATUS InitDeviceUART(FTDI_Device* ftdi, int VID, int PID, const char* description, unsigned int baudrate);
void AddByteToOutputBuffer(FTDI_Device* ctx, unsigned long dwOutputByte, bool bClearOutputBuffer);
STATUS SendBytesToDevice(FTDI_Device* ctx);
STATUS write_uart(FTDI_Device* ftdi, char* cmd, uint8_t cmd_size);
void deinit(FTDI_Device* ftdi);

// Low-byte GPIO. Bits 0-3 are the JTAG signals (TCK/TDI/TDO/TMS) and must not
// be touched; only bits 4-7 (ADBUS4-7 / GPIOL0-3) are usable as GPIO.
#define MPSSE_GPIO_FIRST_BIT 4
#define MPSSE_GPIO_LAST_BIT 7
#define MPSSE_JTAG_PIN_MASK 0x0F
STATUS SetLowBytePin(FTDI_Device* ftdi_dev, int bit, bool high);
STATUS GetLowBytePin(FTDI_Device* ftdi_dev, int bit, bool* high);
#define MPSSE_CLOCK_BASE_HZ 6000000u
#define MPSSE_MAX_CLOCK_DIVISOR 0xFFFFu
STATUS SetDataInOutClockFrequency(FTDI_Device* ftdi_dev, int dwClockDivisor);
#endif
