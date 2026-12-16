#include "wled.h"

// Geglaetteter Rohwert (0..4095, -1 = kein Sensor) fuer andere Usermods, z.B. das Watchface.
// Schwaches Symbol: Usermods, die es mit "extern" deklarieren, lesen denselben Wert.
extern "C" { __attribute__((weak)) volatile int16_t um_ldr_raw = -1; }

class UsermodLDRAutoBrightness : public Usermod {
  private:
    bool enabled = true;
    int8_t ldrPin = 4;           // ESP32-S3 ADC1-Pin (GPIO 1..10)
    uint8_t minBrightness = 15;  // Minimale Helligkeit (0..255)
    uint8_t maxBrightness = 220; // Maximale Helligkeit (0..255)
    float gammaValue = 2.2f;     // Gamma-Kurve für augengerechte Regelung

    unsigned long lastReadTime = 0;
    unsigned long lastFadeTime = 0;
    float smoothedAdc = -1.0f;
    float currentBriFloat = -1.0f;
    int8_t activePin = -1;

    static constexpr const char* _name = "LDR AutoBrightness";

    void syncPin() {
      if (enabled && ldrPin >= 0) {
        if (activePin != ldrPin) {
          pinMode(ldrPin, INPUT);
          activePin = ldrPin;
          smoothedAdc = -1.0f;
        }
      } else {
        activePin = -1;
        um_ldr_raw = -1;
      }
    }

  public:
    void setup() override {
      syncPin();
    }

    void loop() override {
      syncPin();
      if (!enabled || activePin < 0 || strip.isUpdating()) return;

      unsigned long now = millis();

      // Sensor alle 100 ms lesen und glätten (Tiefpass gegen kurze Schatten/Blitze)
      if (now - lastReadTime >= 100) {
        lastReadTime = now;
        int raw = analogRead(activePin);

        if (smoothedAdc < 0.0f) {
          smoothedAdc = (float)raw;
        } else {
          smoothedAdc = (smoothedAdc * 0.95f) + ((float)raw * 0.05f);
        }
        um_ldr_raw = (int16_t)smoothedAdc;
      }

      // Zielhelligkeit über Gamma-Kurve berechnen und weich nachführen
      if (now - lastFadeTime >= 30 && smoothedAdc >= 0.0f) {
        lastFadeTime = now;

        float normalized = constrain(smoothedAdc / 4095.0f, 0.0f, 1.0f);
        float gammaCorrected = powf(normalized, gammaValue);

        uint8_t low = min(minBrightness, maxBrightness);
        uint8_t high = max(minBrightness, maxBrightness);
        float targetBri = low + (gammaCorrected * (float)(high - low));

        if (currentBriFloat < 0.0f) {
          currentBriFloat = (float)bri;
        }

        currentBriFloat = (currentBriFloat * 0.92f) + (targetBri * 0.08f);
        uint8_t newBri = (uint8_t)roundf(currentBriFloat);

        if (bri > 0 && newBri != bri) {
          bri = newBri;
          stateUpdated(CALL_MODE_NO_NOTIFY);
        }
      }
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)].to<JsonObject>();
      top["enabled"] = enabled;
      top["pin"] = ldrPin;
      top["minBri"] = minBrightness;
      top["maxBri"] = maxBrightness;
      top["gamma"] = gammaValue;
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)];
      if (top.isNull()) return false;

      bool oldEnabled = enabled;
      enabled       = top["enabled"] | enabled;
      ldrPin        = top["pin"]     | ldrPin;
      minBrightness = top["minBri"]  | minBrightness;
      maxBrightness = top["maxBri"]  | maxBrightness;
      gammaValue    = top["gamma"]   | gammaValue;

      activePin = -1;
      syncPin();

      if (!oldEnabled && enabled) {
        smoothedAdc = -1.0f;
        currentBriFloat = (float)bri;
      }

      return true;
    }

    void addToJsonInfo(JsonObject& root) override {
      JsonObject user = root["u"];
      if (user.isNull()) user = root["u"].to<JsonObject>();

      JsonArray infoArr = user["LDR Sensor (Rohwert)"].to<JsonArray>();
      if (enabled && activePin >= 0 && smoothedAdc >= 0.0f) {
        infoArr.add((int)smoothedAdc);
        infoArr.add(F(" / 4095"));
      } else {
        infoArr.add(F("Deaktiviert"));
      }
    }

    uint16_t getId() override {
      return USERMOD_ID_UNSPECIFIED;
    }
};

static UsermodLDRAutoBrightness ldrAutoBrightnessMod;
REGISTER_USERMOD(ldrAutoBrightnessMod);