#include <Arduino.h>
#include "hw_config.h"

#define NES_A 0x01
#define NES_B 0x02
#define NES_SELECT 0x04
#define NES_START 0x08
#define NES_UP 0x10
#define NES_DOWN 0x20
#define NES_LEFT 0x40
#define NES_RIGHT 0x80

void setup_controller() {
  // pinMode(BTN_UP, INPUT_PULLUP);
  // pinMode(BTN_DOWN, INPUT_PULLUP);
  // pinMode(BTN_LEFT, INPUT_PULLUP);
  // pinMode(BTN_RIGHT, INPUT_PULLUP);
  // pinMode(BTN_A, INPUT_PULLUP);
  // pinMode(BTN_B, INPUT_PULLUP);
  // pinMode(BTN_START, INPUT_PULLUP);
  // pinMode(BTN_SELECT, INPUT_PULLUP);
  pinMode(SHIFT_REG_DATA, INPUT);
  pinMode(SHIFT_REG_LATCH, OUTPUT);
  pinMode(SHIFT_REG_CLOCK, OUTPUT);

  digitalWrite(SHIFT_REG_LATCH, LOW);
  digitalWrite(SHIFT_REG_CLOCK, LOW);
}

// extern "C" int IRAM_ATTR nes_get_gamepad_state() {
//   int state = 0;

//   if (digitalRead(BTN_A) == LOW) state |= NES_A;
//   if (digitalRead(BTN_B) == LOW) state |= NES_B;
//   if (digitalRead(BTN_SELECT) == LOW) state |= NES_SELECT;
//   if (digitalRead(BTN_START) == LOW) state |= NES_START;
//   if (digitalRead(BTN_UP) == LOW) state |= NES_UP;
//   if (digitalRead(BTN_DOWN) == LOW) state |= NES_DOWN;
//   if (digitalRead(BTN_LEFT) == LOW) state |= NES_LEFT;
//   if (digitalRead(BTN_RIGHT) == LOW) state |= NES_RIGHT;

//   return state;
// }

extern "C" int IRAM_ATTR nes_get_gamepad_state() {
  // Latch pulse to snapshot inputs
  digitalWrite(SHIFT_REG_LATCH, HIGH);
  asm volatile("nop; nop; nop; nop; nop; nop; nop; nop;");
  digitalWrite(SHIFT_REG_LATCH, LOW);
  asm volatile("nop; nop; nop; nop; nop; nop; nop; nop;");

  uint8_t raw = 0;

  // Read CD4021 bits: Pin 3 (Q8) holds PI-8 immediately after Latch LOW
  for (int i = 0; i < 8; i++) {
    raw >>= 1; // Shift right so first bit ends up at bit 0 (or adjust direction)
    
    if (digitalRead(SHIFT_REG_DATA) == HIGH) {
      raw |= 0x80;
    }

    // Toggle Clock HIGH then LOW to advance CD4021 to next internal stage
    digitalWrite(SHIFT_REG_CLOCK, HIGH);
    asm volatile("nop; nop; nop; nop;");
    digitalWrite(SHIFT_REG_CLOCK, LOW);
    asm volatile("nop; nop; nop; nop;");
  }

  // Active-low: buttons pull LOW when pressed, so invert bits
  uint8_t buttons = ~raw;

  int state = 0;

  // Check raw bits against NES masks
  if (buttons & (1 << 0)) state |= NES_A;
  if (buttons & (1 << 1)) state |= NES_B;
  if (buttons & (1 << 2)) state |= NES_SELECT;
  if (buttons & (1 << 3)) state |= NES_START;
  if (buttons & (1 << 4)) state |= NES_UP;
  if (buttons & (1 << 5)) state |= NES_DOWN;
  if (buttons & (1 << 6)) state |= NES_LEFT;
  if (buttons & (1 << 7)) state |= NES_RIGHT;

  return state;
}

