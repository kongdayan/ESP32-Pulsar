/*
 * ble_usage.cpp — 用 NimBLE-Arduino 实现轻量级 GATT server（仅 Peripheral 角色）。
 *
 * 相比 Arduino 默认 Bluedroid 栈大幅缩减内部 SRAM 与 Flash 占用。
 * 服务/特征值 UUID 与 client/pulsar_ble_client.py 保持一致，改一端必须改另一端。
 * onWrite 回调运行在 NimBLE 任务里，通过 usage_store_set() / balance_store_set()
 * 的 seqlock 交给 UI 主循环。
 */
#include "ble_usage.h"

#include <Arduino.h>
#include <NimBLEDevice.h>

#include <cstring>

#include "balance_model.h"
#include "usage_model.h"

namespace {

const char *const kDeviceName     = "ESP32-Pulsar";
const char *const kServiceUuid    = "0b1e5a10-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kUsageUuid      = "0b1e5a11-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kStatusUuid     = "0b1e5a12-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kBalanceUuid    = "0b1e5a13-7e3d-4f1a-9c2b-1a2b3c4d5e60";

const uint16_t    kPreferredMtu    = 512;
const size_t      kMaxPayloadBytes = 512;
const char *const kStatusBoot      = "boot";
const char *const kStatusOk        = "ok";
const char *const kStatusError     = "err";
/* 客户端每 60s 推一次 ~200B，40~80ms 间隔兼顾连接速度与射频功耗 */
const uint16_t    kAdvMinInterval  = 0x20;
const uint16_t    kAdvMaxInterval  = 0x40;

NimBLECharacteristic *g_status = nullptr;

bool copy_payload_cstr(const NimBLECharacteristic *characteristic, char *out, size_t out_cap)
{
    if (characteristic == nullptr || out == nullptr || out_cap == 0u) return false;
    const NimBLEAttValue val = characteristic->getValue();
    size_t len = val.size();
    if (len == 0u) return false;
    if (len >= out_cap) len = out_cap - 1u;
    std::memcpy(out, val.data(), len);
    out[len] = '\0';
    return true;
}

void publish_status(const char *text)
{
    if (g_status == nullptr || text == nullptr) return;
    g_status->setValue(text);
    g_status->notify();
}

class UsageWriteCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo) override
    {
        (void)connInfo;
        char payload[kMaxPayloadBytes];
        if (!copy_payload_cstr(characteristic, payload, sizeof(payload))) {
            publish_status(kStatusError);
            return;
        }

        usage_data_t data;
        if (!usage_parse_json(payload, &data)) {
            publish_status(kStatusError);
            return;
        }

        data.rx_ms = static_cast<uint32_t>(millis());
        usage_store_set(&data);
        publish_status(kStatusOk);
    }
};

class BalanceWriteCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo) override
    {
        (void)connInfo;
        char payload[kMaxPayloadBytes];
        if (!copy_payload_cstr(characteristic, payload, sizeof(payload))) {
            publish_status(kStatusError);
            return;
        }

        balance_data_t data;
        if (!balance_parse_json(payload, &data)) {
            publish_status(kStatusError);
            return;
        }

        data.rx_ms = static_cast<uint32_t>(millis());
        balance_store_set(&data);
        publish_status(kStatusOk);
    }
};

UsageWriteCallbacks   g_usage_cb;
BalanceWriteCallbacks g_balance_cb;

}  // namespace

void ble_usage_init(void)
{
    NimBLEDevice::init(kDeviceName);
    NimBLEDevice::setMTU(kPreferredMtu);

    NimBLEServer *server = NimBLEDevice::createServer();
    server->advertiseOnDisconnect(true); /* 断开后自动续播，客户端可随时重连 */

    NimBLEService *service = server->createService(kServiceUuid);

    NimBLECharacteristic *usage = service->createCharacteristic(
        kUsageUuid, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    usage->setCallbacks(&g_usage_cb);

    NimBLECharacteristic *balance = service->createCharacteristic(
        kBalanceUuid, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    balance->setCallbacks(&g_balance_cb);

    /* NimBLE 对 NOTIFY 特征值自动附带 2902 CCCD，无需手动 addDescriptor */
    g_status = service->createCharacteristic(
        kStatusUuid, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
    g_status->setValue(kStatusBoot);

    server->start();

    NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
    advertising->addServiceUUID(kServiceUuid);
    advertising->setName(kDeviceName);
    advertising->enableScanResponse(true);
    advertising->setPreferredParams(kAdvMinInterval, kAdvMaxInterval);
    advertising->start();
}
