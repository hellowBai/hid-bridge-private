#include "MouseDevice.h"
#include "BleCompositeHID.h"
#include <Arduino.h>   // [LOG v2.4] millis() for HID report log timestamps

// [LOG v2.4] HID report ring buffer (thread-safe, fixed size, no heap).
static const int HID_MOVE_LOG_CAP = 128;
static HidMoveLogEntry s_move_log[HID_MOVE_LOG_CAP];
static int             s_move_head = 0;   // next write slot
static int             s_move_count = 0;  // valid entries (<= cap)
static uint32_t        s_move_total = 0;  // total reports ever logged
static uint32_t        s_move_nonzero = 0;// reports with non-zero motion
static std::mutex      s_move_log_mutex;

void hidMoveLogPush(uint32_t ms, int8_t dx, int8_t dy, int8_t wheel, int8_t hwheel, uint8_t buttons) {
    std::lock_guard<std::mutex> lock(s_move_log_mutex);
    HidMoveLogEntry &e = s_move_log[s_move_head];
    e.ms = ms; e.dx = dx; e.dy = dy; e.wheel = wheel; e.hwheel = hwheel; e.buttons = buttons;
    s_move_head = (s_move_head + 1) % HID_MOVE_LOG_CAP;
    if (s_move_count < HID_MOVE_LOG_CAP) s_move_count++;
    s_move_total++;
    if (dx || dy || wheel || hwheel) s_move_nonzero++;
}

int hidMoveLogRead(HidMoveLogEntry* out, int max) {
    std::lock_guard<std::mutex> lock(s_move_log_mutex);
    int n = s_move_count < max ? s_move_count : max;
    int start = (s_move_head - s_move_count + HID_MOVE_LOG_CAP) % HID_MOVE_LOG_CAP;
    for (int i = 0; i < n; i++) out[i] = s_move_log[(start + i) % HID_MOVE_LOG_CAP];
    return n;
}

void hidMoveLogStats(uint32_t* total, uint32_t* nonzero) {
    std::lock_guard<std::mutex> lock(s_move_log_mutex);
    if (total) *total = s_move_total;
    if (nonzero) *nonzero = s_move_nonzero;
}

void hidMoveLogClear() {
    std::lock_guard<std::mutex> lock(s_move_log_mutex);
    s_move_head = 0; s_move_count = 0; s_move_total = 0; s_move_nonzero = 0;
    memset(s_move_log, 0, sizeof(s_move_log));
}

MouseDevice::MouseDevice():
    _config(MouseConfiguration()), // Use default config
    _mouseButtons(),
    _mouseX(0),
    _mouseY(0),
    _mouseWheel(0),
    _mouseHWheel(0)
{
    this->resetButtons();
}

MouseDevice::MouseDevice(const MouseConfiguration& config):
    _config(config), // Copy config to avoid modification
    _mouseButtons(),
    _mouseX(0),
    _mouseY(0),
    _mouseWheel(0),
    _mouseHWheel(0)
{
    this->resetButtons();
}

void MouseDevice::init(NimBLEHIDDevice* hid)
{
    setCharacteristics(hid->getInputReport(_config.getReportId()), nullptr);
}

const BaseCompositeDeviceConfiguration* MouseDevice::getDeviceConfig() const
{
    return &_config;
}

void MouseDevice::resetButtons()
{
    std::lock_guard<std::mutex> lock(_mutex);
    memset(&_mouseButtons, 0, sizeof(_mouseButtons));
}

// Mouse
void MouseDevice::mouseClick(uint8_t button)
{
    // No-op
    // TODO: Send two reports one after the other for convience? Can't be both pressed and not pressed in a bitflag
}

void MouseDevice::mousePress(uint8_t button)
{
    uint8_t index = (button - 1) / 8;
    uint8_t bit = (button - 1) % 8;
    uint8_t bitmask = (1 << bit);

    uint8_t result = _mouseButtons[index] | bitmask;

    if (result != _mouseButtons[index])
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _mouseButtons[index] = result;
    }

    if (_config.getAutoReport())
    {
        sendMouseReport();
    }
}

void MouseDevice::mouseRelease(uint8_t button)
{
    uint8_t index = (button - 1) / 8;
    uint8_t bit = (button - 1) % 8;
    uint8_t bitmask = (1 << bit);

    uint64_t result = _mouseButtons[index] & ~bitmask;

    if (result != _mouseButtons[index])
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _mouseButtons[index] = result;
    }

    if (_config.getAutoReport())
    {
        sendMouseReport();
    }
}

void MouseDevice::mouseMove(signed char x, signed char y, signed char scrollX, signed char scrollY)
{
    if (x == -127)
    {
        x = -126;
    }
    if (y == -127)
    {
        y = -126;
    }
    if (scrollX == -127)
    {
        scrollX = -126;
    }
    if (scrollY == -127)
    {
        scrollY = -126;
    }

    {
        std::lock_guard<std::mutex> lock(_mutex);
        _mouseX = x;
        _mouseY = y;
        _mouseWheel = scrollY;
        _mouseHWheel = scrollX;
    }

    if (_config.getAutoReport())
    {
        sendMouseReport();
    }
}

void MouseDevice::sendMouseReport(bool defer)
{
    if (defer || _config.getAutoDefer())
    {
        queueDeferredReport(std::bind(&MouseDevice::sendMouseReportImpl, this));
    }
    else
    {
        sendMouseReportImpl();
    }
}

void MouseDevice::sendMouseReportImpl()
{
    auto input = getInput();
    auto parentDevice = this->getParent();

    if (!input || !parentDevice)
        return;
    
    if(!parentDevice->isConnected())
        return;

    uint8_t mouse_report[_config.getDeviceReportSize()];
    uint8_t currentReportIndex = 0;

    { 
        std::lock_guard<std::mutex> lock(_mutex);
        
        memset(&mouse_report, 0, sizeof(mouse_report));
        memcpy(&mouse_report, &_mouseButtons, sizeof(_mouseButtons));
        currentReportIndex += _config.getMouseButtonNumBytes();

        // TODO: Make dynamic based on axis counts
        if (_config.getMouseAxisCount() > 0)
        {
            mouse_report[currentReportIndex++] = _mouseX;
            mouse_report[currentReportIndex++] = _mouseY;
            mouse_report[currentReportIndex++] = _mouseWheel;
            mouse_report[currentReportIndex++] = _mouseHWheel;
        }
    }

    input->setValue(mouse_report, sizeof(mouse_report));
    input->notify();

    // [LOG v2.4] Record the exact report that went on the air. Capture values
    // BEFORE clearing below so the log reflects what the host actually received.
    hidMoveLogPush((uint32_t)millis(),
                   (int8_t)_mouseX, (int8_t)_mouseY,
                   (int8_t)_mouseWheel, (int8_t)_mouseHWheel,
                   _mouseButtons[0]);

    // [FIX v2.3] Relative motion is a one-shot delta. Clear it AFTER the
    // report is sent so no later report (button, key, reconnect, heartbeat)
    // replays the same dx/dy/wheel and drags the cursor to the screen edge.
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _mouseX = 0;
        _mouseY = 0;
        _mouseWheel = 0;
        _mouseHWheel = 0;
    }
}