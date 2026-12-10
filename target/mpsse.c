
#include "mpsse.h"

/*
 * MPSSE/JTAG implementation notes
 *
 * This module uses libftdi/libusb to communicate with FTDI devices in MPSSE
 * mode. MPSSE command semantics and timing are based on FTDI application note
 * AN_108, "Command Processor for MPSSE and MCU Host Bus Emulation Modes":
 * https://ftdichip.com/wp-content/uploads/2020/08/
 * AN_108_Command_Processor_for_MPSSE_and_MCU_Host_Bus_Emulation_Modes.pdf
 *
 * The following projects were consulted for high-level protocol behavior and
 * buffering strategy only; no source code was copied:
 * - xc3sprog ioftdi interface:
 *   https://github.com/matrix-io/xc3sprog/blob/master/ioftdi.h
 * - OpenOCD FTDI driver
 *
 * A JTAG scan is performed as follows:
 * 1. Move the TAP controller to SHIFT_IR or SHIFT_DR using TMS commands.
 * 2. For a scan that remains in the shift state, clock all requested bits
 *    using MPSSE data-byte and data-bit commands.
 * 3. For a scan that must exit the shift state, clock all but the final bit
 *    using data-byte and data-bit commands while TMS remains low.
 * 4. Clock the final TDI bit with TMS high. This moves the TAP controller to
 *    EXIT1_IR or EXIT1_DR and optionally captures the final TDO bit.
 * 5. Send the required TMS sequence to reach the requested final TAP state,
 *    typically UPDATE_IR/UPDATE_DR followed by RUN_TEST_IDLE.
 *
 * MPSSE byte-transfer commands encode their length as transfer_count - 1.
 * Bit-transfer and TMS commands use their own count encoding; consult AN_108
 * before changing those command builders. JTAG data is shifted LSB first.
 */

const int MPSSE_INTERFACE_MASK   = '\x00';
const int RESET_MPSSE_INTERFACE = '\x00';
const int ENABLE_MPSSE_INTERFACE = BITMODE_MPSSE;
const unsigned char  BAD_COMMAND_RESPONSE = '\xFA';
const unsigned char  AA_ECHO_CMD_1 = '\xAA';
const unsigned char  AB_ECHO_CMD_2 = '\xAB';
const unsigned char  SET_CLOCK_FREQUENCY_CMD = '\x86';
const unsigned char SET_LOW_BYTE_DATA_BITS_CMD = '\x80';
const unsigned char GET_LOW_BYTE_DATA_BITS_CMD = '\x81';
const unsigned char SET_HIGH_BYTE_DATA_BITS_CMD = '\x82';
const unsigned char GET_HIGH_BYTE_DATA_BITS_CMD = '\x83';
const unsigned char SEND_ANSWER_BACK_IMMEDIATELY_CMD = '\x87';
const unsigned char  TURN_ON_LOOPBACK_CMD = '\x84';
const unsigned char  TURN_OFF_LOOPBACK_CMD = '\x85';

static const ASD_LogStream stream = ASD_LogStream_MPSSE;
static const ASD_LogOption option = ASD_LogOption_None;

unsigned char ones[TX_BUF], zeros[TX_BUF];

static inline char *strChipType(enum ftdi_chip_type f)
{
    static const char *str[] = { "TYPE_AM", "TYPE_BM", "TYPE_2232C", "TYPE_R","TYPE_2232H", "TYPE_4232H","TYPE_232H"};

    return str[f];
}


static inline char *strftdiInterface(enum ftdi_interface f)
{
    static const char *str[] = { "INTERFACE_ANY", "INTERFACE_A", "INTERFACE_B", "INTERFACE_C","INTERFACE_D"};

    return str[f];
}

void send_ftdi(struct FTDI_DEVICE* ftdi_dev)
{
    if(ftdi_dev->bptr == 0)
        return;
    ASD_log_buffer(ASD_LogLevel_Debug, stream, option,ftdi_dev->usbuf, ftdi_dev->bptr, "TX");
    int sent = ftdi_write_data(ftdi_dev->ftdi_ctx, ftdi_dev->usbuf, ftdi_dev->bptr);
    if(sent != (int) ftdi_dev->bptr)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Send sent %d different to send_ftdi pointer %d, error %s\n",
               sent, ftdi_dev->bptr, ftdi_get_error_string(ftdi_dev->ftdi_ctx));
    }
    ftdi_dev->bptr = 0;
}



void AddByteToOutputBuffer(struct FTDI_DEVICE* ftdi_dev, unsigned long  dwOutputByte, bool bClearOutputBuffer)
{
    if (bClearOutputBuffer == true)
        ftdi_dev->dwNumBytesToSend = 0;
    ftdi_dev->OutputByteBuffer[ftdi_dev->dwNumBytesToSend] = (dwOutputByte & '\xFF');
    ftdi_dev->dwNumBytesToSend = ftdi_dev->dwNumBytesToSend + 1;
}

STATUS SendBytesToDevice(struct FTDI_DEVICE* ftdi_dev)
{
    STATUS Status = ST_OK;
    int dwNumDataBytesToSend = 0;
    int dwNumBytesSent = 0;
    int dwTotalNumBytesSent = 0;

    if (ftdi_dev->dwNumBytesToSend > 1000)
    {
        do
        {
            if ((dwTotalNumBytesSent + MAX_NUM_BYTES_USB_WRITE) <= ftdi_dev->dwNumBytesToSend)
                dwNumDataBytesToSend = MAX_NUM_BYTES_USB_WRITE;
            else
                dwNumDataBytesToSend = (ftdi_dev->dwNumBytesToSend - dwTotalNumBytesSent);
            dwNumBytesSent = ftdi_write_data(ftdi_dev->ftdi_ctx, &ftdi_dev->OutputByteBuffer[dwTotalNumBytesSent], dwNumDataBytesToSend);
            ASD_log_buffer(ASD_LogLevel_Debug, stream, option, ftdi_dev->OutputByteBuffer,
                           ftdi_dev->dwNumBytesToSend, "TX");
            dwTotalNumBytesSent = dwTotalNumBytesSent + dwNumBytesSent;
        }
        while (dwTotalNumBytesSent < ftdi_dev->dwNumBytesToSend);
    }
    else
    {
        dwNumBytesSent = ftdi_write_data(ftdi_dev->ftdi_ctx, ftdi_dev->OutputByteBuffer, ftdi_dev->dwNumBytesToSend);
        ASD_log_buffer(ASD_LogLevel_Debug, stream, option, ftdi_dev->OutputByteBuffer,
                       ftdi_dev->dwNumBytesToSend, "TX");
        if (dwNumBytesSent != ftdi_dev->dwNumBytesToSend)
        {
            Status = ST_ERR;
        }
    }
    ftdi_dev->dwNumBytesToSend = 0;

    return Status;
}

void cleantmsbuffer(struct FTDI_DEVICE* ftdi_dev, int force)
{
    if (ftdi_dev->tms_len)
        generate_tms(ftdi_dev, ftdi_dev->tms_buf, ftdi_dev->tms_len, force);
    memset(ftdi_dev->tms_buf, 0, sizeof(ftdi_dev->tms_buf));
    ftdi_dev->tms_len = 0;
}

void mpsse_add_cmd(struct FTDI_DEVICE* ftdi_dev, unsigned char const *const buf, int const len) {
    if (ftdi_dev->bptr + len +1 >= TX_BUF)
    {
        send_ftdi(ftdi_dev);
    }
    memcpy(ftdi_dev->usbuf + ftdi_dev->bptr, buf, len);
    ftdi_dev->bptr += len;
}

void set_tms(struct FTDI_DEVICE* ftdi_dev, bool val)
{
    if( ftdi_dev->tms_len + 1 > TX_BUF*8)
    {
        cleantmsbuffer(ftdi_dev, false);
    }
    if(val)
    {
        ftdi_dev->tms_buf[ftdi_dev->tms_len/8] |= (1 <<(ftdi_dev->tms_len &0x7));
    }
    ftdi_dev->tms_len++;
}

// ftdi_read_data() returns what is currently available, which can be fewer
// bytes than asked for - a scan's TDO can arrive split across USB packets.
// Keep reading until the full count is in, or the device stops producing data.
//
// The previous version issued a single read and tested
//     if (read < 0 || read > length)
// with `read` declared unsigned, so the `read < 0` half was dead code, and a
// short read (0 <= read < length) passed both tests silently. The caller then
// used the buffer anyway, with stale bytes in the untouched tail. OpenOCD's
// MPSSE driver resubmits until transferred == read_count for the same reason.
unsigned int ReadBytesFromDevice(struct FTDI_DEVICE* ftdi_dev, unsigned char * rbuf, unsigned long len)
{
    unsigned char buf[1] = { SEND_IMMEDIATE};
    mpsse_add_cmd(ftdi_dev, buf,1);
    send_ftdi(ftdi_dev);

    int length = (int) len;
    int total = 0;

    while (total < length)
    {
        int got = ftdi_read_data(ftdi_dev->ftdi_ctx, rbuf + total,
                                 length - total);
        if (got < 0)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "ftdi_read_data failed after %d of %d bytes: %d: %s\n",
                    total, length, got,
                    ftdi_get_error_string(ftdi_dev->ftdi_ctx));
            break;
        }
        if (got == 0)
        {
            // Zero means libftdi already waited out ftdi_ctx->usb_read_timeout
            // (5 s by default) and nothing arrived. Retrying just multiplies
            // that wait, so stop here and report what is missing.
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "ftdi_read_data timed out with %d of %d bytes\n",
                    total, length);
            break;
        }
        total += got;
    }

    if (total != length)
    {
        // Callers use rbuf regardless, so make an incomplete read loud rather
        // than letting stale buffer contents look like target data.
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Short read from FTDI: got %d of %d bytes\n", total, length);
    }
    else
    {
        ASD_log_buffer(ASD_LogLevel_Debug, stream, option, rbuf, total, "RX");
    }
    return (unsigned int)total;
}


void ReadWriteCmd(struct FTDI_DEVICE* ftdi_dev, const unsigned char *tdi, unsigned char *tdo,
                int length, bool last)
{
    unsigned char rbuf[TX_BUF];
    unsigned const char *tmpsbuf = tdi;
    unsigned char *tmprbuf = tdo;
    last = false;
    unsigned int rem=0;
    unsigned char buf[TX_BUF];
    unsigned int buflen = TX_BUF - 3 ;
    unsigned int rembits;
    if (last)
    {
        rem = length -1;
    }
    else
    {
        rem = length;
    }

    rembits = rem % 8;
    rem  = rem - rembits;
    buflen = rem/8;
    if(rem)
    {
        buf[0] = MPSSE_LSB | MPSSE_WRITE_NEG;
        if (tdo)
        {
            buf[0] = buf[0] | (MPSSE_DO_READ |MPSSE_READ_NEG);
        }
        if (tdi)
        {
            buf[0] = buf[0] | MPSSE_DO_WRITE;
        }
        buf[1] =  (buflen - 1)       & 0xff;
        buf[2] = ((buflen - 1) >> 8) & 0xff;
        mpsse_add_cmd (ftdi_dev, buf, 3);
        if(tdi)
        {
            mpsse_add_cmd (ftdi_dev, tmpsbuf, buflen );
            tmpsbuf  += buflen;
        }
    }

    if( rembits)
    {
        buf[0] = MPSSE_LSB|MPSSE_BITMODE|MPSSE_WRITE_NEG;
        if (tdo)
        {
            buf[0] = buf[0] | (MPSSE_DO_READ |MPSSE_READ_NEG);
        }
        if (tdi)
        {
            buf[0] = buf[0] | MPSSE_DO_WRITE;
        }
        buf[1] = rembits-1;
        mpsse_add_cmd (ftdi_dev, buf, 2);
        if(tdi)
        {
            mpsse_add_cmd (ftdi_dev, tmpsbuf,1) ;
        }
        buflen ++;
    }
    if(last)
    {
        bool lastbit = false;
        if(tdi)
            lastbit = (*tmpsbuf & (1<< rembits));
        //buf[0] = MPSSE_WRITE_TMS|((tdo)?(MPSSE_DO_READ|MPSSE_READ_NEG):0)| MPSSE_LSB|MPSSE_BITMODE|MPSSE_WRITE_NEG;
        buf[0] = MPSSE_LSB|MPSSE_BITMODE|MPSSE_WRITE_NEG;
        if (tdo)
        {
            buf[0] = buf[0] | (MPSSE_DO_READ |MPSSE_READ_NEG);
        }
        buf[1] = 0;     /* only one bit */
        buf[2] = (lastbit) ? 0x81 : 1 ;     /* TMS set */
        mpsse_add_cmd (ftdi_dev, buf, 3);
        buflen ++;
    }
    if(tdo)
    {
        if (!last)
        {
            ReadBytesFromDevice(ftdi_dev, tmprbuf, buflen);
            if (rembits)
            {
                tmprbuf[buflen-1] = tmprbuf[buflen-1]>>(8-rembits);
            }
        }
        else
        {
            ReadBytesFromDevice(ftdi_dev, rbuf, buflen);
            if(!rembits)
            {
                rbuf[buflen-1] = (rbuf[buflen - 1]& 0x80)?1:0;
            }
            else
            {
                rbuf[buflen-2] = rbuf[buflen-2]>>(8-rembits) | ((rbuf[buflen - 1]&0x80) >> (7 - rembits));
                buflen--;
            }
            memcpy(tmprbuf,rbuf,buflen);
        }
    }
}

void generate_tms(struct FTDI_DEVICE* ftdi_dev, unsigned char *pat, int length, int force)
{
    unsigned char buf[3] = {MPSSE_WRITE_TMS|MPSSE_LSB|MPSSE_BITMODE| MPSSE_WRITE_NEG, 0, pat[0]}; //0x40 | 0x08 | 0x02 | 0x01 -> 0x4B, 0, pat[0]
    int len = length, i, j=0;
    if (!len)
        return;
    while (len>0)
    {
        if (len > 6)
        {
            buf[1] = 5;
        }
        else
        {
            buf[1] = (len - 1);
        }
        //buf[1] = (len >6)? 5: (len-1);
        // Bit 7 of the 0x4B data byte is the TDI level held for the whole TMS
        // command. Every TMS clock shifts that value into whatever register is
        // selected, so leaving a shift state writes one more bit. Hardwiring it
        // to 1 meant a scan could never end on a 0; the caller sets it now.
        buf[2] = ftdi_dev->tms_tdi_level ? 0x80 : 0x00;
        for (i=0; i < (buf[1]+1); i++)
        {
            buf[2] |= (((pat[j>>3] & (1<< (j &0x7)))?1:0)<<i);
            j++;
        }
        len -=(buf[1]+1);
        mpsse_add_cmd (ftdi_dev, buf, 3);
    }
    if(force)
        send_ftdi(ftdi_dev);
}

int ftdi_list_devices()
{
    struct ftdi_context *ftdi_ctx;
    struct ftdi_device_list *devlist, *curdev;
    char manufacturer[128], description[128];
    int status = 0;
    ftdi_ctx = ftdi_new();
    if ((status = ftdi_usb_find_all(ftdi_ctx, &devlist, VENDOR_ID, PRODUCT_ID)) < 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "ftdi_usb_find_all failed: %d (%s)\n",
                status, ftdi_get_error_string(ftdi_ctx));
        return -1;
    }

    ASD_log(ASD_LogLevel_Error, stream, option,
            "Number of FTDI devices found: %d\n", status);
    if (status == 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Could not find any devices\n");
        return -1;
    }
    int i = 0;
    for (curdev = devlist; curdev != NULL; i++)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Checking device: %d\n", i);
        if ((status = ftdi_usb_get_strings(ftdi_ctx, curdev->dev, manufacturer, 128, description, 128, NULL, 0)) < 0)
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "ftdi_usb_get_strings failed: %d (%s)\n", status, ftdi_get_error_string(ftdi_ctx));
            return -1;
        }
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Manufacturer: %s, Description: %s\n\n", manufacturer, description);
        curdev = curdev->next;
    }
    ftdi_list_free(&devlist);
    ftdi_free(ftdi_ctx);
    return 0;
}

//Initialization to purge from FTDI 
int ftdi_sync(struct FTDI_DEVICE* ftdi_dev)
{
    uint8_t OBuf[256]; // write buffer for MPSSE commands and data written to slave device
    uint8_t IBuf[256];  // read buffer for data
    int nbWr = 0; // output buffer index
    int nbSent = 0; // number bytes sent
    int nbRd = 0; // number bytes read
    int status = 0;
    int bCommandEchoed;
    // Set MPSSE mode
    ftdi_set_bitmode(ftdi_dev->ftdi_ctx, 0xFF, BITMODE_RESET);
    usleep(10000);
    ftdi_set_bitmode(ftdi_dev->ftdi_ctx, 0xFF, BITMODE_MPSSE);
    usleep(10000);
    status |= ftdi_usb_purge_rx_buffer(ftdi_dev->ftdi_ctx);	// purge rx buffer
    status |= ftdi_usb_purge_tx_buffer(ftdi_dev->ftdi_ctx);	// purge tx buffer

    nbWr = 0;
    OBuf[nbWr++] = 0xAA; 	// Add BAD command 0xAA
    nbSent = ftdi_write_data(ftdi_dev->ftdi_ctx, OBuf, nbWr);

    int inx = 0;
    do {
        nbRd = ftdi_read_data(ftdi_dev->ftdi_ctx, IBuf, 2);
        if(nbRd < 0) {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "Error: %s\r\n", ftdi_get_error_string(ftdi_dev->ftdi_ctx));
            break;
        }
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Got %d bytes %02X %02X\r\n", nbRd, IBuf[0], IBuf[1]);
        if(++inx > 5)	// up to 5 times read
            break;
    } while (nbRd == 0);

    // Check if echo command and bad received
    for (int cnt = 0; cnt < nbRd; cnt++) {
        if ((IBuf[cnt] == 0xFA) && (IBuf[cnt+1] == 0xAA)) {
            ASD_log(ASD_LogLevel_Error, stream, option,
                    "FTDI synchronized\r\n");
            bCommandEchoed = 1;
            break;
        }
    }
    if (bCommandEchoed == 0) {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Error, cant receive echo command , fail to synchronize MPSSE interface\r\n");
        return 1;
    }
    return 0;
}

int change_interface(struct FTDI_DEVICE* ftdi_dev, int channel)
{
    ASD_log(ASD_LogLevel_Error, stream, option,
            "Enabling : %s\n", strftdiInterface(channel));
    int status = ftdi_set_interface(ftdi_dev->ftdi_ctx, (enum ftdi_interface)channel);
    if (status < 0)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Error ftdi_set_interface: %s\n", ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return -1;
    }
}

STATUS EnableMPSSEInterface(struct FTDI_DEVICE* ftdi_dev)
{
    return ftdi_set_bitmode(ftdi_dev->ftdi_ctx,
                            MPSSE_INTERFACE_MASK, ENABLE_MPSSE_INTERFACE);
}

STATUS SendReceiveCommandFromMPSSEInterface(struct FTDI_DEVICE* ftdi_dev,
                    bool bSendEchoCommandContinuouslyOnce, uint8_t EchoCommand, bool *lpbCommandEchod)
{
    STATUS Status = ST_OK;
    unsigned long dwNumBytesDeviceInputBuffer = 0;
    unsigned char InputBuffer[10];
    unsigned long dwNumBytesRead = 0;
    unsigned long dwByteCntr = 0;
    bool bBadCommandResponse = false;

    *lpbCommandEchod = false;

    if (!bSendEchoCommandContinuouslyOnce)
    {
        // Causes the device to echo back the command character and wait in command mode
        AddByteToOutputBuffer(ftdi_dev,  EchoCommand, true);
        Status = SendBytesToDevice(ftdi_dev);
    }
    do
    {
        if (bSendEchoCommandContinuouslyOnce)
        {
            AddByteToOutputBuffer(ftdi_dev,  EchoCommand, true);
            Status = SendBytesToDevice(ftdi_dev);
        }

        dwNumBytesRead = ftdi_read_data(ftdi_dev->ftdi_ctx, InputBuffer, 2);
        ASD_log_buffer(ASD_LogLevel_Debug, stream, option, InputBuffer,
                           2, "RX");
        if (dwNumBytesRead > 0)
        {
            dwByteCntr = 0;
            do
            {
                if (dwByteCntr <= (dwNumBytesRead - 1))
                {
                    if (InputBuffer[dwByteCntr] == BAD_COMMAND_RESPONSE)
                        bBadCommandResponse = true;
                    else
                    {
                        if (bBadCommandResponse == true)
                        {
                            if (InputBuffer[dwByteCntr] == EchoCommand)
                                *lpbCommandEchod = true;
                        }
                        bBadCommandResponse = false;
                    }
                }
                dwByteCntr = dwByteCntr + 1;
            }
            while ((dwByteCntr < dwNumBytesRead) && (*lpbCommandEchod == false));
        }
    }
    while (*lpbCommandEchod == false);
    return Status;
}

STATUS SynchronizeMPSSEInterface(struct FTDI_DEVICE* ftdi_dev)
{
    STATUS Status = ST_OK;
    bool bCommandEchod = false;

    Status = SendReceiveCommandFromMPSSEInterface(ftdi_dev, true, AA_ECHO_CMD_1, &bCommandEchod);

    if (Status == ST_OK)
    {
        if (bCommandEchod == true)
        {
            Status = SendReceiveCommandFromMPSSEInterface(ftdi_dev, false, AB_ECHO_CMD_2, &bCommandEchod);
            if (Status == ST_OK)
            {
                if (bCommandEchod == false)
                {
                   ASD_log(ASD_LogLevel_Error, stream, option,
                       "Failed to synchronize device mpsse: %s\n",
                       ftdi_get_error_string(ftdi_dev->ftdi_ctx));
                   Status = ST_ERR;
                }
            }
        }
        else
        {
            ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed to synchronize device mpsse: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
            Status = ST_ERR;
        }
    }
    return Status;
}

STATUS SetDataInOutClockFrequency(struct FTDI_DEVICE* ftdi_dev, int dwClockDivisor)
{
    STATUS Status;
    AddByteToOutputBuffer(ftdi_dev, SET_CLOCK_FREQUENCY_CMD, true);
    AddByteToOutputBuffer(ftdi_dev, dwClockDivisor, false);
    AddByteToOutputBuffer(ftdi_dev, (dwClockDivisor >> 8), false);
    Status = SendBytesToDevice(ftdi_dev);
    return Status;
}

STATUS InitDataInOutClockFrequency(struct FTDI_DEVICE* ftdi_dev, int dwClockDivisor)
{
    STATUS Status = ST_OK;

    // set general purpose I/O low pins 1-4 all to input except TDO
    AddByteToOutputBuffer(ftdi_dev, SET_LOW_BYTE_DATA_BITS_CMD, true);

    ftdi_dev->dwSavedLowPinsValue = (ftdi_dev->dwSavedLowPinsValue & '\xF0');
    ftdi_dev->dwSavedLowPinsValue = (ftdi_dev->dwSavedLowPinsValue | '\x08'); // TDI,TCK start low
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsValue, false);

    ftdi_dev->dwSavedLowPinsDirection = (ftdi_dev->dwSavedLowPinsDirection & '\xF0');
    ftdi_dev->dwSavedLowPinsDirection = (ftdi_dev->dwSavedLowPinsDirection | '\x0B');
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsDirection, false);

    // set general purpose I/O high pins 1-4 all to input
    AddByteToOutputBuffer(ftdi_dev, SET_HIGH_BYTE_DATA_BITS_CMD, false);
    AddByteToOutputBuffer(ftdi_dev, 0, false);
    AddByteToOutputBuffer(ftdi_dev, 0, false);

    Status = SendBytesToDevice(ftdi_dev);

    if (Status == ST_OK)
        SetDataInOutClockFrequency(ftdi_dev, dwClockDivisor);

    return Status;
}

STATUS SetDeviceLoopbackState(struct FTDI_DEVICE* ftdi_dev, bool bLoopbackState)
{
    STATUS Status;

    if (bLoopbackState == false)
        // turn off loopback
        AddByteToOutputBuffer(ftdi_dev, TURN_OFF_LOOPBACK_CMD, true);
    else
        // turn on loopback
        AddByteToOutputBuffer(ftdi_dev, TURN_ON_LOOPBACK_CMD, true);

    Status = SendBytesToDevice(ftdi_dev);

    return Status;
}

void ResetTAPContollerPins(struct FTDI_DEVICE* ftdi_dev)
{
    // set I/O low bits all out except TDO
    AddByteToOutputBuffer(ftdi_dev, SET_LOW_BYTE_DATA_BITS_CMD, true);

    ftdi_dev->dwSavedLowPinsValue = (ftdi_dev->dwSavedLowPinsValue & '\xFF');
    // TDI,TCK start low, TMS high
    ftdi_dev->dwSavedLowPinsValue = (ftdi_dev->dwSavedLowPinsValue | '\x08');
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsValue, false);

    ftdi_dev->dwSavedLowPinsDirection = (ftdi_dev->dwSavedLowPinsDirection & '\xFF');
    ftdi_dev->dwSavedLowPinsDirection = (ftdi_dev->dwSavedLowPinsDirection | '\x0B');
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsDirection, false);
    AddByteToOutputBuffer(ftdi_dev, SET_HIGH_BYTE_DATA_BITS_CMD, true);
    ftdi_dev->dwSavedHighPinsValue = (ftdi_dev->dwSavedHighPinsValue & '\xFF');
    ftdi_dev->dwSavedHighPinsValue = (ftdi_dev->dwSavedHighPinsValue | '\x00');
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedHighPinsValue, false);
    ftdi_dev->dwSavedHighPinsDirection = (ftdi_dev->dwSavedHighPinsDirection & '\xFF');
    ftdi_dev->dwSavedHighPinsDirection = (ftdi_dev->dwSavedHighPinsDirection | '\x87');
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedHighPinsDirection, false);
}

static int ftdi_count_matching(int VID, int PID)
{
    struct ftdi_context* ctx = ftdi_new();
    struct ftdi_device_list* devlist = NULL;
    int count;

    if (ctx == NULL)
        return -1;

    count = ftdi_usb_find_all(ctx, &devlist, VID, PID);
    if (count > 0)
        ftdi_list_free(&devlist);
    ftdi_free(ctx);
    return count;
}

STATUS InitDevice(struct FTDI_DEVICE* ftdi_dev, int VID, int PID, int channel, const char* description, const char* serial, unsigned int clock_divisor)
{
    STATUS status;
    const char* match_description;
    const char* match_serial;
    int matches;
    status = ftdi_set_interface(ftdi_dev->ftdi_ctx, (enum ftdi_interface)channel);
    
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed ftdi_set_interface: %s",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }
    ASD_log(ASD_LogLevel_Info, stream, option,
            "Enabling : %s", strftdiInterface(channel));
    match_description =
        (description != NULL && description[0] != '\0') ? description : NULL;
    match_serial =
        (serial != NULL && serial[0] != '\0') ? serial : NULL;

    if (match_description == NULL && match_serial == NULL)
    {
        matches = ftdi_count_matching(VID, PID);
        if (matches > 1)
        {
            ASD_log(ASD_LogLevel_Warning, stream, option,
                    "No description configured and %d adapters match VID "
                    "0x%04x PID 0x%04x; opening whichever libftdi returns "
                    "first. Set a description to choose deliberately.",
                    matches, VID, PID);
        }
        else
        {
            ASD_log(ASD_LogLevel_Info, stream, option,
                    "No description configured; matching any adapter with "
                    "VID 0x%04x PID 0x%04x", VID, PID);
        }
    }

    status = ftdi_usb_open_desc(ftdi_dev->ftdi_ctx, VID, PID,
                               match_description, match_serial);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Can't open ftdi device: %s with VID 0x%04x, PID 0x%04x, "
                "description %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx), VID, PID,
                match_description ? match_description : "(any)");
        return ST_ERR;
    }
    ftdi_dev->usb_open = true;
    ASD_log(ASD_LogLevel_Info, stream, option,
            "Open ftdi device with VID=0x%04x,PID=0x%04x,description:%s",
            VID, PID, match_description ? match_description : "(any)");
    ASD_log(ASD_LogLevel_Error, stream, option,
            "ftdi_chip_type is: %s", strChipType(ftdi_dev->ftdi_ctx->type));

    status = ftdi_set_latency_timer(ftdi_dev->ftdi_ctx,
                                    DEVICE_LATENCY_TIMER_VALUE);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed ftdi_set_latency_timer: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }

    status = EnableMPSSEInterface(ftdi_dev);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed EnableMPSSEInterface: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
    }
    status = SynchronizeMPSSEInterface(ftdi_dev);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed SynchronizeMPSSEInterface: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
    }
    status = InitDataInOutClockFrequency(ftdi_dev, clock_divisor);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed InitDataInOutClockFrequency: %s\n",
               ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }
    
    status = SetDeviceLoopbackState(ftdi_dev, false);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed SetDeviceLoopbackState: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }
    usleep(USBWAIT);
    status = ftdi_usb_purge_buffers(ftdi_dev->ftdi_ctx);
    if (status != ST_OK)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "Failed ftdi_usb_purge_buffers: %s\n",
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }
    ResetTAPContollerPins(ftdi_dev);
    return status;
}

// Drive one low-byte GPIO. The pin is switched to an output and held at the
// requested level. Bits 0-3 are JTAG and are rejected; the saved value and
// direction bytes carry the JTAG bits through untouched so this cannot disturb
// an in-progress scan setup.
STATUS SetLowBytePin(struct FTDI_DEVICE* ftdi_dev, int bit, bool high)
{
    if (ftdi_dev == NULL || bit < MPSSE_GPIO_FIRST_BIT || bit > MPSSE_GPIO_LAST_BIT)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "SetLowBytePin: bit %d is not a GPIO (valid: %d-%d)", bit,
                MPSSE_GPIO_FIRST_BIT, MPSSE_GPIO_LAST_BIT);
        return ST_ERR;
    }

    if (high)
        ftdi_dev->dwSavedLowPinsValue |= (1 << bit);
    else
        ftdi_dev->dwSavedLowPinsValue &= ~(1 << bit);
    ftdi_dev->dwSavedLowPinsDirection |= (1 << bit); // output

    AddByteToOutputBuffer(ftdi_dev, SET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsValue, false);
    AddByteToOutputBuffer(ftdi_dev, ftdi_dev->dwSavedLowPinsDirection, false);
    return SendBytesToDevice(ftdi_dev);
}

// Sample one low-byte GPIO. GET_LOW_BYTE_DATA_BITS reports the actual pin
// level whatever the direction, so this does NOT touch the direction register:
// an input reads whatever is driving it externally, and an output reads back
// the level being driven. Pins start as inputs (direction is cleared in
// initialize_ftdi_chains), so a pin is only ever an output because something
// asked for it with SetLowBytePin.
STATUS GetLowBytePin(struct FTDI_DEVICE* ftdi_dev, int bit, bool* high)
{
    unsigned char pins = 0;
    STATUS status;
    int read;

    if (ftdi_dev == NULL || high == NULL ||
        bit < MPSSE_GPIO_FIRST_BIT || bit > MPSSE_GPIO_LAST_BIT)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "GetLowBytePin: bit %d is not a GPIO (valid: %d-%d)", bit,
                MPSSE_GPIO_FIRST_BIT, MPSSE_GPIO_LAST_BIT);
        return ST_ERR;
    }

    AddByteToOutputBuffer(ftdi_dev, GET_LOW_BYTE_DATA_BITS_CMD, true);
    AddByteToOutputBuffer(ftdi_dev, SEND_IMMEDIATE, false);
    status = SendBytesToDevice(ftdi_dev);
    if (status != ST_OK)
        return status;

    read = ftdi_read_data(ftdi_dev->ftdi_ctx, &pins, 1);
    if (read != 1)
    {
        ASD_log(ASD_LogLevel_Error, stream, option,
                "GetLowBytePin: read returned %d: %s", read,
                ftdi_get_error_string(ftdi_dev->ftdi_ctx));
        return ST_ERR;
    }

    *high = ((pins >> bit) & 1) != 0;
    ASD_log(ASD_LogLevel_Debug, stream, option,
            "GetLowBytePin: raw=0x%02x bit %d = %d", pins, bit, *high ? 1 : 0);
    return ST_OK;
}

void deinit(struct FTDI_DEVICE* ftdi_dev)
{
    int read;
    /* Before shutdown, we must wait until everything is shifted out
       Do this by temporary enabling loopback mode, write something
       and wait until we can read it back */
    static unsigned char   tbuf[16] = { SET_BITS_LOW, 0xff, 0x00,
                                        SET_BITS_HIGH, 0xff, 0x00,
                                        LOOPBACK_START,
                                        MPSSE_DO_READ|MPSSE_READ_NEG|
                                        MPSSE_DO_WRITE|MPSSE_WRITE_NEG|MPSSE_LSB,
                                        0x04, 0x00,
                                        0xaa, 0x55, 0x00, 0xff, 0xaa,
                                        LOOPBACK_END};

    if (ftdi_dev == NULL || ftdi_dev->ftdi_ctx == NULL)
        return;

    if (ftdi_dev->usb_open)
    {
        mpsse_add_cmd(ftdi_dev, tbuf, 16);
        read = ReadBytesFromDevice(ftdi_dev, tbuf,5);
        if  (read != 5)
            ASD_log(ASD_LogLevel_Warning, stream, option,
                "Loopback drain did not complete (%d of 5 bytes); the last "
                "bits of this session may not have shifted out\n", read);

        ftdi_set_bitmode(ftdi_dev->ftdi_ctx, 0, BITMODE_RESET);
        ftdi_usb_reset(ftdi_dev->ftdi_ctx);
        ftdi_usb_close(ftdi_dev->ftdi_ctx);
        ftdi_dev->usb_open = false;
    }
    ftdi_deinit(ftdi_dev->ftdi_ctx);
}


