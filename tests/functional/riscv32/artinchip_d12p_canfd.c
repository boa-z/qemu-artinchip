#include "hal_canfd.h"

static bool loopback(canfd_handle *handle, unsigned length, bool extended)
{
    static canfd_msg_t tx, rx;

    tx.id = extended ? 0x1234567 : 0x321;
    tx.ide = extended;
    tx.fdf = length > 8;
    tx.dlc = hal_canfd_len2dlc(length);
    for (unsigned byte = 0; byte < length; byte++) {
        tx.data[byte] = length ^ byte;
    }
    hal_canfd_tx_frame(handle, &tx);
    canfd_tx_active(handle);
    hal_canfd_rx_frame(handle->canfd_base, &rx);
    if (rx.id != tx.id || rx.ide != tx.ide || rx.fdf != tx.fdf ||
        rx.dlc != tx.dlc || rx.rtr ||
        (readb(CANFD0_BASE + CANFD_RCTRL_REG) & CANFD_RCTRL_RSTAT_MASK)) {
        return false;
    }
    for (unsigned byte = 0; byte < length; byte++) {
        if (rx.data[byte] != tx.data[byte]) {
            return false;
        }
    }
    return true;
}

void run_probe(void)
{
    static canfd_handle handle = {
        .canfd_base = CANFD0_BASE,
        .mode.tx_mode = CANFD_TXMODE_PTB,
        .mode.tx_type = CANFD_TXTYPE_NONE,
        .obtain_data_mode = CANFD_OBTAIN_DATA_BY_CPU,
    };
    const char *result;

    writel(0x01230000, 0x18020450);
    canfd_reg_enable(CANFD0_BASE, CANFD_CFG_REG, CANFD_CFG_LBMI_FLAG);
    hal_canfd_set_reset_mode(&handle, CANFD_NO_RESET);
    result = loopback(&handle, 8, false) && loopback(&handle, 64, true) ?
             "CAN FD loopback passed\n" : "CAN FD mismatch\n";
    while (*result) {
        writel(*result++, UART0_BASE);
    }
}
