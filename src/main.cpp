#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <Joystick_ESP32S2.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "tusb.h"

// Adjust this to your desired input pin(s)
constexpr uint8_t BUTTON_PINS[] = {4, 5};
constexpr uint8_t BUTTON_CNT = std::size(BUTTON_PINS);

// NeoPixel configuration
#define PIN 48
#define NUMPIXELS 1
#define BRIGHTNESS 84

// Configure a Joystick with only buttons enabled and no axes/hat
Joystick_ Joystick(
    JOYSTICK_DEFAULT_REPORT_ID,
    JOYSTICK_TYPE_GAMEPAD,
    BUTTON_CNT,
    0,
    false, false, false,
    false, false, false,
    false, false, false, false, false
);

// NeoPixel object
Adafruit_NeoPixel pixels(NUMPIXELS, PIN, NEO_GRB + NEO_KHZ800);

// LED animation/state manager
enum LedAnim { ANIM_SOLID, ANIM_BREATH };
struct LedState { LedAnim anim; uint8_t r, g, b; };

static LedState g_desired = { ANIM_BREATH, 255, 255, 255 }; // default: BREATH WHITE at startup
static SemaphoreHandle_t g_ledMutex = nullptr;

static inline bool statesEqual(const LedState &a, const LedState &b) {
  return a.anim == b.anim && a.r == b.r && a.g == b.g && a.b == b.b;
}

void setLed(LedAnim anim, uint8_t r, uint8_t g, uint8_t b) {
  if (!g_ledMutex) return; // not ready yet
  LedState newState{anim, r, g, b};
  if (xSemaphoreTake(g_ledMutex, 0) == pdTRUE) {
    if (!statesEqual(g_desired, newState)) {
      g_desired = newState;
    }
    xSemaphoreGive(g_ledMutex);
  }
}

void ledTask(void *param) {
  const uint32_t period_ms = 2000; // breath period
  for (;;) {
    // Copy desired state atomically
    LedState s;
    if (g_ledMutex && xSemaphoreTake(g_ledMutex, portMAX_DELAY) == pdTRUE) {
      s = g_desired;
      xSemaphoreGive(g_ledMutex);
    } else {
      s = { ANIM_BREATH, 255, 255, 255 };
    }

    if (s.anim == ANIM_SOLID) {
      pixels.fill(Adafruit_NeoPixel::Color(s.r, s.g, s.b));
      pixels.show();
      vTaskDelay(pdMS_TO_TICKS(50));
    } else { // ANIM_BREATH
      uint32_t ms = millis() % period_ms;
      float phase = (float)ms / (float)period_ms;        // 0..1
      float brightness = 0.5f - 0.5f * cosf(phase * 2.0f * PI); // smooth 0..1
      uint8_t rr = (uint8_t)roundf((float)s.r * brightness);
      uint8_t gg = (uint8_t)roundf((float)s.g * brightness);
      uint8_t bb = (uint8_t)roundf((float)s.b * brightness);
      pixels.fill(Adafruit_NeoPixel::Color(rr, gg, bb));
      pixels.show();
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }
}

void setup() {
  // Initialize NeoPixel
  pixels.begin();
  pixels.setBrightness(BRIGHTNESS);

  // Create LED state mutex and task; start with BREATH WHITE during startup
  g_ledMutex = xSemaphoreCreateMutex();
  if (g_ledMutex) {
    g_desired = { ANIM_BREATH, 255, 255, 255 };
  }
  xTaskCreate(
      ledTask,
      "LED",
      4096,
      nullptr,
      1,
      nullptr
  );

  // Set USB device descriptors
  USB.manufacturerName("KevinCo");
  USB.productName("Button Box");
  USB.serialNumber("BB001");
  USB.begin();

  // Configure button pins with internal pull-up (active LOW)
  for (uint8_t pin : BUTTON_PINS) {
    pinMode(pin, INPUT_PULLUP);
  }

  // Initialize the HID joystick
  Joystick.begin();

  // Ensure all buttons are released initially
  for (int i = 0; i < 4; ++i) {
    Joystick.setButton(i, 0);
  }
}

void loop() {
  // USB HID connection check
  static uint32_t lastReconnectMs = 0;
  bool usb_ok = tud_connected() && tud_mounted();

  // Read button states and update joystick buttons
  bool anyPressed = false;
  for (uint8_t i = 0; i < BUTTON_CNT; ++i) {
    bool pressed = (digitalRead(BUTTON_PINS[i]) == LOW);
    if (pressed) anyPressed = true;
    Joystick.setButton(i, pressed ? 1 : 0);
  }
  Joystick.sendState();

  // LED policy: BREATH RED if USB not OK, otherwise existing behavior
  if (!usb_ok) {
    setLed(ANIM_BREATH, 255, 0, 0); // BREATH RED on USB error/not mounted

    // Actively try to reconnect (throttled)
    uint32_t now = millis();
    if (now - lastReconnectMs > 2000) { // every 2 seconds
      USB.begin();          // re-init USB stack
      Joystick.begin();     // re-init HID interface
      lastReconnectMs = now;
    }
  } else {
    // Update LED state based on button activity
    if (anyPressed) {
      setLed(ANIM_SOLID, 0, 255, 0); // SOLID GREEN
    } else {
      setLed(ANIM_BREATH, 0, 0, 255); // BREATH BLUE
    }
  }

  // Small debounce / poll delay
  delay(5);
}
