/*
 * The motion sensor's own buffer (the QMI8658's FIFO): while the chip sleeps it takes 31 readings
 * a second by itself, and they are fetched a few times a second. Its own registers only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "qmi8658.h"

/* Into the slow rate with the buffer on, and back as the board starts it. False: it did not take. */
bool imu_batch_start(qmi8658_dev_t *imu);
bool imu_batch_stop(qmi8658_dev_t *imu);
/* What it has kept, whole readings only, oldest first: how many bytes, or -1 if it failed. */
int imu_batch_read(qmi8658_dev_t *imu, uint8_t *bytes, size_t room);
/* One reading from the ordinary registers, as the chip says it. */
bool imu_batch_now(qmi8658_dev_t *imu, int16_t *x, int16_t *y, int16_t *z);
