#include <Arduino.h>

#define SDA_PIN 1
#define SDA_PORT PORTB
#define SCL_PIN 2
#define SCL_PORT PORTB
#include <SoftWire.h>
#include <TinyPinChange.h>
#include <avr/pgmspace.h>

namespace {

const uint8_t TACH_PIN = 0;
const uint8_t OLED_ADDRESS = 0x3C;
const unsigned long HOLDOFF_US = 5000;
const unsigned long SIGNAL_TIMEOUT_US = 500000;
const unsigned long DISPLAY_INTERVAL_MS = 200;

SoftWire oledBus;
volatile unsigned long lastSparkUs = 0;
volatile unsigned long periodUs = 0;
int8_t tachPort;
bool displayReady = false;

const uint8_t digitFont[10][5] PROGMEM = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E},
    {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4B, 0x31},
    {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3C, 0x4A, 0x49, 0x49, 0x30},
    {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1E},
};

const uint8_t letterR[5] PROGMEM = {0x7F, 0x09, 0x19, 0x29, 0x46};
const uint8_t letterP[5] PROGMEM = {0x7F, 0x09, 0x09, 0x09, 0x06};
const uint8_t letterM[5] PROGMEM = {0x7F, 0x02, 0x0C, 0x02, 0x7F};

bool sendCommandList(const uint8_t *commands, uint8_t length) {
  oledBus.beginTransmission(OLED_ADDRESS);
  oledBus.write(0x00);
  for (uint8_t i = 0; i < length; ++i) {
    oledBus.write(commands[i]);
  }
  return oledBus.endTransmission() == 0;
}

bool setPageAndColumn(uint8_t page) {
  const uint8_t commands[] = {
      static_cast<uint8_t>(0xB0 | page), 0x00, 0x10};
  return sendCommandList(commands, sizeof(commands));
}

bool clearPage(uint8_t page) {
  if (!setPageAndColumn(page)) {
    return false;
  }

  oledBus.beginTransmission(OLED_ADDRESS);
  oledBus.write(0x40);
  for (uint8_t i = 0; i < 128; ++i) {
    oledBus.write(0x00);
  }
  return oledBus.endTransmission() == 0;
}

uint8_t glyphColumn(char c, uint8_t column) {
  if (c >= '0' && c <= '9') {
    return pgm_read_byte(&digitFont[c - '0'][column]);
  }
  if (c == 'R') {
    return pgm_read_byte(&letterR[column]);
  }
  if (c == 'P') {
    return pgm_read_byte(&letterP[column]);
  }
  if (c == 'M') {
    return pgm_read_byte(&letterM[column]);
  }
  return 0;
}

bool drawText(uint8_t page, const char *text) {
  if (!setPageAndColumn(page)) {
    return false;
  }

  oledBus.beginTransmission(OLED_ADDRESS);
  oledBus.write(0x40);
  while (*text) {
    for (uint8_t column = 0; column < 5; ++column) {
      oledBus.write(glyphColumn(*text, column));
    }
    oledBus.write(0x00);
    ++text;
  }
  return oledBus.endTransmission() == 0;
}

bool beginDisplay() {
  oledBus.begin();
  const uint8_t initCommands[] = {
      0xAE,       // Display off
      0x20, 0x02, // Page addressing mode
      0xB0, 0xC8, 0x00, 0x10, 0x40,
      0x81, 0x7F, // Contrast
      0xA1, 0xA6, 0xA8, 0x3F, 0xA4, 0xD3, 0x00,
      0xD5, 0x80, 0xD9, 0xF1, 0xDA, 0x12, 0xDB, 0x40,
      0x8D, 0x14, 0xAF};
  if (!sendCommandList(initCommands, sizeof(initCommands))) {
    return false;
  }

  for (uint8_t page = 0; page < 8; ++page) {
    if (!clearPage(page)) {
      return false;
    }
  }
  return drawText(1, "RPM");
}

bool showRPM(unsigned long rpm) {
  char reversed[6];
  char digits[6];
  uint8_t count = 0;
  do {
    reversed[count++] = '0' + (rpm % 10);
    rpm /= 10;
  } while (rpm && count < sizeof(reversed));

  for (uint8_t i = 0; i < count; ++i) {
    digits[i] = reversed[count - i - 1];
  }
  digits[count] = '\0';

  return clearPage(4) && drawText(4, digits);
}

void onSpark() {
  if (!TinyPinChange_RisingEdge(tachPort, TACH_PIN)) {
    return;
  }

  const unsigned long now = micros();
  const unsigned long elapsed = now - lastSparkUs;
  if (elapsed > HOLDOFF_US) {
    periodUs = elapsed;
    lastSparkUs = now;
  }
}

} // namespace

void setup() {
  pinMode(TACH_PIN, INPUT);
  TinyPinChange_Init();
  tachPort = TinyPinChange_RegisterIsr(TACH_PIN, onSpark);
  if (tachPort >= 0) {
    TinyPinChange_EnablePin(TACH_PIN);
  }

  displayReady = beginDisplay();
}

void loop() {
  static unsigned long lastDisplayMs = 0;
  const unsigned long nowMs = millis();
  if (nowMs - lastDisplayMs < DISPLAY_INTERVAL_MS) {
    return;
  }
  lastDisplayMs = nowMs;

  noInterrupts();
  const unsigned long period = periodUs;
  const unsigned long last = lastSparkUs;
  interrupts();

  const unsigned long age = micros() - last;
  const unsigned long rpm =
      (period > 0 && age < SIGNAL_TIMEOUT_US)
          ? (60000000UL + period / 2) / period
          : 0;
  if (displayReady) {
    displayReady = showRPM(rpm);
  } else {
    displayReady = beginDisplay();
  }
}
