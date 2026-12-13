
#ifndef ESP32_MOUSE_DEVICE_H
#define ESP32_MOUSE_DEVICE_H

#include "NimBLECharacteristic.h"
#include <MouseConfiguration.h>
#include <BaseCompositeDevice.h>
#include <mutex>
#include <stdint.h>

// [LOG v2.4] Ring buffer of every HID mouse report actually sent on the air.
// This is the ground truth for the "cursor drifts by itself" investigation:
// if the board never emits a non-zero dx/dy, the drift is not from this firmware.
struct HidMoveLogEntry {
    uint32_t ms;       // millis() at send time
    int8_t   dx;
    int8_t   dy;
    int8_t   wheel;
    int8_t   hwheel;
    uint8_t  buttons;  // first button byte
};
void hidMoveLogPush(uint32_t ms, int8_t dx, int8_t dy, int8_t wheel, int8_t hwheel, uint8_t buttons);
int  hidMoveLogRead(HidMoveLogEntry* out, int max);   // oldest -> newest, returns count
void hidMoveLogStats(uint32_t* total, uint32_t* nonzero);
void hidMoveLogClear();

class MouseDevice : public BaseCompositeDevice {
private:
    MouseConfiguration _config;
    NimBLECharacteristic* _input;
    NimBLECharacteristic* _output;

    uint8_t _mouseButtons[16]; // 8 bits x 16 --> 128 bits
    signed char _mouseX;
    signed char _mouseY;
    signed char _mouseWheel;
    signed char _mouseHWheel;

public:
    MouseDevice();
    MouseDevice(const MouseConfiguration& config);
    
    void init(NimBLEHIDDevice* hid) override;
    const BaseCompositeDeviceConfiguration* getDeviceConfig() const override;

    void resetButtons();
    void mouseClick(uint8_t button = MOUSE_LOGICAL_LEFT_BUTTON);
    void mousePress(uint8_t button = MOUSE_LOGICAL_LEFT_BUTTON);
    void mouseRelease(uint8_t button = MOUSE_LOGICAL_LEFT_BUTTON);
    void mouseMove(signed char x, signed char y, signed char scrollX = 0, signed char scrollY = 0);
    
    void sendMouseReport(bool defer = false);

private:
    void sendMouseReportImpl();

    // Threading
    std::mutex _mutex;
};

#endif