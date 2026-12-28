#include "imu_batch.h"

#include "esp_rom_sys.h"

/* QMI8658A datasheet, register map and "CTRL9 protocol" */
#define CTRL2           0x03        /* accelerometer: range in bits 6:4, rate in bits 3:0 */
#define CTRL7           0x08        /* sensors on */
#define CTRL8           0x09        /* bit 7: a command's end is shown in STATUSINT */
#define CTRL9           0x0A        /* commands */
#define FIFO_CTRL       0x14
#define FIFO_SMPL_CNT   0x15        /* and FIFO_STATUS after it */
#define FIFO_DATA       0x17
#define STATUSINT       0x2D
#define AX_L            0x35

#define ACCEL_8G_31HZ   0x28
#define ACCEL_8G_1000HZ 0x23        /* as qmi8658_init leaves it */
#define FIFO_STREAM_32  0x06        /* 32 readings, the oldest making way */
#define CMD_ACK         0x00
#define CMD_RST_FIFO    0x04
#define CMD_REQ_FIFO    0x05
#define CMD_DONE        0x80
#define WAIT_TURNS      40          /* of 50 us: a command takes far less */

static bool put(qmi8658_dev_t *imu, uint8_t reg, uint8_t value)
{
    return qmi8658_write_register(imu, reg, value) == ESP_OK;
}

static bool get(qmi8658_dev_t *imu, uint8_t reg, uint8_t *out, uint8_t n)
{
    return qmi8658_read_register(imu, reg, out, n) == ESP_OK;
}

static bool done_is(qmi8658_dev_t *imu, bool done)
{
    for (int i = 0; i < WAIT_TURNS; i++) {
        uint8_t status = 0;
        if (!get(imu, STATUSINT, &status, 1)) return false;
        if (((status & CMD_DONE) != 0) == done) return true;
        esp_rom_delay_us(50);
    }
    return false;
}

/* a command, its end, and the answer that it was seen */
static bool command(qmi8658_dev_t *imu, uint8_t cmd)
{
    if (!put(imu, CTRL9, cmd)) return false;
    const bool done = done_is(imu, true);
    return put(imu, CTRL9, CMD_ACK) && done_is(imu, false) && done;
}

bool imu_batch_start(qmi8658_dev_t *imu)
{
    return put(imu, CTRL7, QMI8658_DISABLE_ALL) && put(imu, CTRL8, CMD_DONE) && put(imu, CTRL2, ACCEL_8G_31HZ)
           && put(imu, FIFO_CTRL, FIFO_STREAM_32) && command(imu, CMD_RST_FIFO)
           && put(imu, CTRL7, QMI8658_ENABLE_ACCEL);
}

bool imu_batch_stop(qmi8658_dev_t *imu)
{
    /* every step is tried: the sensor must be left reading */
    bool ok = put(imu, CTRL7, QMI8658_DISABLE_ALL);
    ok = put(imu, FIFO_CTRL, 0) && ok;
    ok = put(imu, CTRL2, ACCEL_8G_1000HZ) && ok;
    return put(imu, CTRL7, QMI8658_ENABLE_ACCEL) && ok;
}

int imu_batch_read(qmi8658_dev_t *imu, uint8_t *bytes, size_t room)
{
    uint8_t count[2];
    if (!get(imu, FIFO_SMPL_CNT, count, 2)) return -1;
    size_t len = (size_t)((count[1] & 3) << 8 | count[0]) * 2;      /* counted in pairs of bytes */
    if (len > room) len = room;
    if (len > 252) len = 252;
    len -= len % 6;
    if (!len) return 0;
    bool ok = command(imu, CMD_REQ_FIFO) && get(imu, FIFO_DATA, bytes, (uint8_t)len);
    ok = put(imu, FIFO_CTRL, FIFO_STREAM_32) && ok;     /* out of reading mode, so it fills again */
    return ok ? (int)len : -1;
}

bool imu_batch_now(qmi8658_dev_t *imu, int16_t *x, int16_t *y, int16_t *z)
{
    uint8_t b[6];
    if (!get(imu, AX_L, b, 6)) return false;
    *x = (int16_t)(b[1] << 8 | b[0]);
    *y = (int16_t)(b[3] << 8 | b[2]);
    *z = (int16_t)(b[5] << 8 | b[4]);
    return true;
}
