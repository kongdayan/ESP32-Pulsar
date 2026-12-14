/*
 * ble_usage.cpp — 用 Arduino-ESP32 自带的 BLE（Bluedroid）实现 GATT server。
 *
 * 服务/特征值 UUID 与 client/pulsar_ble_client.py 保持一致，改一端必须改另一端。
 * onWrite 回调运行在 BLE 任务里，通过 usage_store_set() 的 seqlock 交给 UI 主循环。
 */
#include "ble_usage.h"

#include <Arduino.h>

#include <cstring>

#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#include "usage_model.h"
#include "balance_model.h"

namespace {

const char *const kDeviceName    = "ESP32-Pulsar";
const char *const kServiceUuid   = "0b1e5a10-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kUsageUuid     = "0b1e5a11-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kStatusUuid    = "0b1e5a12-7e3d-4f1a-9c2b-1a2b3c4d5e60";
const char *const kBalanceUuid   = "0b1e5a13-7e3d-4f1a-9c2b-1a2b3c4d5e60";

const uint16_t    kPreferredMtu     = 512;
const size_t      kMaxPayloadBytes  = 512;
const size_t      kStatusMaxBytes   = 16;
const char *const kStatusBoot       = "boot";
const char *const kStatusOk         = "ok";
const char *const kStatusError      = "err";
/* 客户端每 60s 推一次 ~200B，40~80ms 间隔即可快速完成传输且显著减少射频唤醒 */
const uint16_t    kAdvMinInterval   = 0x20;
const uint16_t    kAdvMaxInterval   = 0x40;

BLECharacteristic *g_status = nullptr;

/* 从 GATT 特征值拷贝到栈缓冲并补 '\0'，避免 BLE 回调内反复构造堆 String */
bool copy_payload_cstr(BLECharacteristic *characteristic, char *out, size_t out_cap)
{
    if (characteristic == nullptr || out == nullptr || out_cap == 0u) return false;
    const uint8_t *raw = characteristic->getData();
    size_t len = characteristic->getLength();
    if (raw == nullptr || len == 0u) return false;
    if (len >= out_cap) len = out_cap - 1u;
    std::memcpy(out, raw, len);
    out[len] = '\0';
    return true;
}

void set_status_value(const char *text)
{
    if (g_status == nullptr || text == nullptr) return;
    uint8_t buf[kStatusMaxBytes];
    size_t len = std::strlen(text);
    if (len > sizeof(buf)) len = sizeof(buf);
    std::memcpy(buf, text, len);
    g_status->setValue(buf, len);
}

void publish_status(const char *text)
{
    if (g_status == nullptr) return;
    set_status_value(text);
    g_status->notify();
}

class UsageWriteCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *characteristic, esp_ble_gatts_cb_param_t *param) override
    {
        (void)param;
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

        data.rx_ms = (uint32_t)millis();
        usage_store_set(&data);
        publish_status(kStatusOk);
    }
};

class BalanceWriteCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *characteristic, esp_ble_gatts_cb_param_t *param) override
    {
        (void)param;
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

        data.rx_ms = (uint32_t)millis();
        balance_store_set(&data);
        publish_status(kStatusOk);
    }
};

class ServerCallbacks : public BLEServerCallbacks {
    void onDisconnect(BLEServer *server) override
    {
        server->startAdvertising();      /* 断开后继续广播，客户端可重连 */
    }
};

}  // namespace

void ble_usage_init(void)
{
    BLEDevice::init(kDeviceName);
    BLEDevice::setMTU(kPreferredMtu);

    BLEServer *server = BLEDevice::createServer();
    server->setCallbacks(new ServerCallbacks());

    BLEService *service = server->createService(kServiceUuid);

    BLECharacteristic *usage = service->createCharacteristic(
        kUsageUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    usage->setCallbacks(new UsageWriteCallbacks());

    BLECharacteristic *balance = service->createCharacteristic(
        kBalanceUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    balance->setCallbacks(new BalanceWriteCallbacks());

    g_status = service->createCharacteristic(
        kStatusUuid, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
    g_status->addDescriptor(new BLE2902());
    set_status_value(kStatusBoot);

    service->start();

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->addServiceUUID(kServiceUuid);
    advertising->setScanResponse(true);
    advertising->setMinPreferred(kAdvMinInterval);
    advertising->setMaxPreferred(kAdvMaxInterval);
    BLEDevice::startAdvertising();
}
