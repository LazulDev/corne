/*
 * SPDX-License-Identifier: MIT
 *
 * Battery sensor that reads the voltage from another one and reports the
 * percentage with the discharge curve of a LiPo cell.
 */

#define DT_DRV_COMPAT lazuldev_lipo_battery

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/sensor.h>

#include "lipo_curve.h"

struct lipo_config {
    const struct device *voltage_sensor;
};

static int lipo_sample_fetch(const struct device *dev, enum sensor_channel chan) {
    const struct lipo_config *config = dev->config;

    if (chan != SENSOR_CHAN_GAUGE_VOLTAGE && chan != SENSOR_CHAN_GAUGE_STATE_OF_CHARGE &&
        chan != SENSOR_CHAN_ALL) {
        return -ENOTSUP;
    }

    if (!device_is_ready(config->voltage_sensor)) {
        return -ENODEV;
    }

    return sensor_sample_fetch_chan(config->voltage_sensor, SENSOR_CHAN_GAUGE_VOLTAGE);
}

static int lipo_channel_get(const struct device *dev, enum sensor_channel chan,
                            struct sensor_value *val) {
    const struct lipo_config *config = dev->config;

    if (chan != SENSOR_CHAN_GAUGE_VOLTAGE && chan != SENSOR_CHAN_GAUGE_STATE_OF_CHARGE) {
        return -ENOTSUP;
    }

    struct sensor_value voltage;
    int rc = sensor_channel_get(config->voltage_sensor, SENSOR_CHAN_GAUGE_VOLTAGE, &voltage);
    if (rc != 0) {
        return rc;
    }

    if (chan == SENSOR_CHAN_GAUGE_VOLTAGE) {
        *val = voltage;
    } else {
        val->val1 = lipo_mv_to_pct(voltage.val1 * 1000 + voltage.val2 / 1000);
        val->val2 = 0;
    }

    return 0;
}

static const struct sensor_driver_api lipo_api = {
    .sample_fetch = lipo_sample_fetch,
    .channel_get = lipo_channel_get,
};

#define LIPO_INST(n)                                                                               \
    static const struct lipo_config lipo_config_##n = {                                            \
        .voltage_sensor = DEVICE_DT_GET(DT_INST_PHANDLE(n, voltage_sensor)),                       \
    };                                                                                             \
    SENSOR_DEVICE_DT_INST_DEFINE(n, NULL, NULL, NULL, &lipo_config_##n, POST_KERNEL,               \
                                 CONFIG_SENSOR_INIT_PRIORITY, &lipo_api);

DT_INST_FOREACH_STATUS_OKAY(LIPO_INST)
