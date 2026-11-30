#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/logging/log.h>
#include "ble_nus.h"
#include "gadgetbridge.h"
#include "watch_state.h"
#include "periph/flight_log.h"

LOG_MODULE_REGISTER(ble_nus, LOG_LEVEL_INF);

/* Nordic UART Service (NUS) UUIDs */
#define BT_UUID_NUS_VAL \
    BT_UUID_128_ENCODE(0x6e400001, 0xb5a3, 0xf393, 0xe0a9, 0xe50e24dcca9e)
#define BT_UUID_NUS_RX_VAL \
    BT_UUID_128_ENCODE(0x6e400002, 0xb5a3, 0xf393, 0xe0a9, 0xe50e24dcca9e)
#define BT_UUID_NUS_TX_VAL \
    BT_UUID_128_ENCODE(0x6e400003, 0xb5a3, 0xf393, 0xe0a9, 0xe50e24dcca9e)

static struct bt_uuid_128 nus_uuid = BT_UUID_INIT_128(BT_UUID_NUS_VAL);
static struct bt_uuid_128 nus_rx_uuid = BT_UUID_INIT_128(BT_UUID_NUS_RX_VAL);
static struct bt_uuid_128 nus_tx_uuid = BT_UUID_INIT_128(BT_UUID_NUS_TX_VAL);

static struct bt_conn *current_conn = NULL;
static ble_nus_received_cb_t on_rx_callback = NULL;
static bool notify_enabled = false;
static bool is_low_power_adv = false;
static bool applied_low_power_adv = false;
static bool adv_stopped_for_conn = false;
static atomic_t suppress_recycled = ATOMIC_INIT(0);
static bool bt_ready = false;

/* Fast advertising (100-150ms) when awake; Slow advertising (500-625ms) when sleeping */
#define ADV_PARAM_FAST BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONNECTABLE, \
                                       BT_GAP_ADV_FAST_INT_MIN_2, \
                                       BT_GAP_ADV_FAST_INT_MAX_2, NULL)

#define ADV_PARAM_SLOW BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONNECTABLE, \
                                       0x0320, /* 500 ms */ \
                                       0x03E8, /* 625 ms */ NULL)

static void hello_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(hello_work, hello_work_fn);
static void adv_work_fn(struct k_work *work);
static K_WORK_DEFINE(adv_work, adv_work_fn);

static void nus_ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value) {
    notify_enabled = (value == BT_GATT_CCC_NOTIFY);
    LOG_INF("NUS notification %s", notify_enabled ? "enabled" : "disabled");
    if (notify_enabled) {
        /* Defer: don't send from inside the GATT callback */
        k_work_reschedule(&hello_work, K_MSEC(500));
    }
}

static ssize_t nus_rx_write(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                            const void *buf, uint16_t len, uint16_t offset, uint8_t flags) {
    if (on_rx_callback && len > 0) {
        on_rx_callback((const uint8_t *)buf, len);
    }
    return len;
}

/* GATT Service Definition */
BT_GATT_SERVICE_DEFINE(nus_svc,
    BT_GATT_PRIMARY_SERVICE(&nus_uuid),
    BT_GATT_CHARACTERISTIC(&nus_tx_uuid.uuid,
                           BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_NONE,
                           NULL, NULL, NULL),
    BT_GATT_CCC(nus_ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
    BT_GATT_CHARACTERISTIC(&nus_rx_uuid.uuid,
                           BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE,
                           NULL, nus_rx_write, NULL),
);

/* Connection Callbacks */
static void connected(struct bt_conn *conn, uint8_t err) {
    adv_stopped_for_conn = true;
    if (err) {
        LOG_ERR("BLE connection failed (err %u)", err);
        return;
    }
    current_conn = bt_conn_ref(conn);
    ws_set_ble(true);
    LOG_INF("BLE connected");
    flight_log_printf("BLE connected");
}

static void disconnected(struct bt_conn *conn, uint8_t reason) {
    LOG_INF("BLE disconnected (reason 0x%02x)", reason);
    flight_log_printf("BLE disconnected (0x%02x)", reason);
    if (current_conn) {
        bt_conn_unref(current_conn);
        current_conn = NULL;
    }
    adv_stopped_for_conn = true;
    notify_enabled = false;
    ws_set_ble(false);
}

/* Called once the connection object is freed: safe point to re-advertise */
static void recycled(void) {
    /*
     * Stopping connectable advertising in bt_le_adv_stop() frees the pre-allocated
     * advertising conn object and triggers recycled() synchronously. Ignore it
     * during deliberate interval reconfiguration so adv_work_fn never loops.
     */
    if (atomic_get(&suppress_recycled)) {
        return;
    }
    if (bt_ready && current_conn == NULL && adv_stopped_for_conn) {
        k_work_submit(&adv_work);
    }
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
    .recycled = recycled,
};

/* Authentication & Pairing Callbacks for Android / Gadgetbridge */
static void auth_pairing_confirm(struct bt_conn *conn) {
    int err = bt_conn_auth_pairing_confirm(conn);
    LOG_INF("BLE pairing confirm: %d", err);
}

static void auth_cancel(struct bt_conn *conn) {
    LOG_WRN("BLE pairing cancelled");
}

static struct bt_conn_auth_cb auth_callbacks = {
    .pairing_confirm = auth_pairing_confirm,
    .cancel = auth_cancel,
};

static void pairing_complete(struct bt_conn *conn, bool bonded) {
    LOG_INF("BLE pairing complete (bonded: %d)", bonded);
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason) {
    LOG_WRN("BLE pairing failed (reason %d)", reason);
}

static struct bt_conn_auth_info_cb auth_info_callbacks = {
    .pairing_complete = pairing_complete,
    .pairing_failed = pairing_failed,
};

/* Advertising data: Service UUID MUST be in ad[] for Gadgetbridge ScanFilter */
static const struct bt_data ad[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_NUS_VAL),
};

/* Scan response: Device name for Android device discovery */
static const struct bt_data sd[] = {
    BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static void adv_work_fn(struct k_work *work) {
    ARG_UNUSED(work);
    if (!bt_ready || current_conn != NULL) {
        return;
    }

    bool target_low = is_low_power_adv;
    if (!adv_stopped_for_conn && applied_low_power_adv == target_low) {
        return;
    }

    if (!adv_stopped_for_conn) {
        atomic_set(&suppress_recycled, 1);
        bt_le_adv_stop();
        atomic_set(&suppress_recycled, 0);
        adv_stopped_for_conn = true;
    }

    const struct bt_le_adv_param *param = target_low ? ADV_PARAM_SLOW : ADV_PARAM_FAST;
    int err = bt_le_adv_start(param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    if (err == -EALREADY) {
        atomic_set(&suppress_recycled, 1);
        bt_le_adv_stop();
        atomic_set(&suppress_recycled, 0);
        err = bt_le_adv_start(param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    }

    if (err == 0) {
        unsigned int key = irq_lock();
        if (current_conn == NULL) {
            adv_stopped_for_conn = false;
            applied_low_power_adv = target_low;
        }
        irq_unlock(key);
        LOG_INF("[BLE] Advertising %s (%s ms)",
                target_low ? "low-power" : "fast",
                target_low ? "500-625" : "100-150");
    } else if (err != -ENOMEM) {
        LOG_ERR("Advertising start failed (err %d)", err);
    }
}

void ble_nus_set_low_power_adv(bool low_power) {
    if (is_low_power_adv == low_power) {
        return;
    }
    is_low_power_adv = low_power;
    if (bt_ready && current_conn == NULL) {
        k_work_submit(&adv_work);
    }
}

static void hello_work_fn(struct k_work *work) {
    watch_state_t s;
    ws_get(&s);
    gadgetbridge_tx_version();
    k_msleep(150);
    gadgetbridge_tx_status(s.batt_pct, s.charging);
}

int ble_nus_init(ble_nus_received_cb_t rx_callback) {
    on_rx_callback = rx_callback;

    int err = bt_conn_auth_cb_register(&auth_callbacks);
    if (err) {
        LOG_WRN("Failed to register auth callbacks (err %d)", err);
    }
    err = bt_conn_auth_info_cb_register(&auth_info_callbacks);
    if (err) {
        LOG_WRN("Failed to register auth info callbacks (err %d)", err);
    }

    err = bt_enable(NULL);
    if (err) {
        LOG_ERR("Bluetooth init failed (err %d)", err);
        return err;
    }
    bt_ready = true;
    LOG_INF("Bluetooth initialized");

    err = bt_le_adv_start(ADV_PARAM_FAST, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    if (err) {
        LOG_ERR("Advertising failed to start (err %d)", err);
        return err;
    }
    LOG_INF("Advertising started as '%s'", CONFIG_BT_DEVICE_NAME);
    return 0;
}

int ble_nus_send(const uint8_t *data, size_t len) {
    if (!current_conn || !notify_enabled) {
        return -ENOTCONN;
    }
    /* Split into ATT-MTU sized chunks (MTU - 3 byte ATT header) */
    uint16_t chunk = bt_gatt_get_mtu(current_conn) - 3;
    if (chunk < 20) chunk = 20;
    while (len > 0) {
        uint16_t n = (len > chunk) ? chunk : (uint16_t)len;
        int err = bt_gatt_notify(current_conn, &nus_svc.attrs[1], data, n);
        if (err) return err;
        data += n;
        len -= n;
        if (len > 0) k_msleep(20);
    }
    return 0;
}

bool ble_nus_is_connected(void) {
    return (current_conn != NULL);
}
