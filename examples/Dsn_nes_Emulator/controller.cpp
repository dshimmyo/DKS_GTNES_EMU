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
  // Snapshot inputs
  digitalWrite(SHIFT_REG_LATCH, HIGH);
  asm volatile("nop; nop; nop; nop;");
  digitalWrite(SHIFT_REG_LATCH, LOW);
  asm volatile("nop; nop; nop; nop;");

  uint8_t raw = 0;

  for (int i = 0; i < 8; i++) {
    raw <<= 1;
    
    // Read current bit BEFORE clocking the next one
    if (digitalRead(SHIFT_REG_DATA) == HIGH) {
      raw |= 1;
    }

    // Pulse clock to shift the next bit onto Q8
    digitalWrite(SHIFT_REG_CLOCK, HIGH);
    asm volatile("nop; nop; nop; nop;");
    digitalWrite(SHIFT_REG_CLOCK, LOW);
    asm volatile("nop; nop; nop; nop;");
  }

  // Active-low: buttons pull to GND when pressed
  uint8_t buttons = ~raw;

  int state = 0;

  // Assuming wiring: 
  // PI-1 (Pin 7) = A       -> raw bit 0
  // PI-2 (Pin 6) = B       -> raw bit 1
  // PI-3 (Pin 5) = Select  -> raw bit 2
  // PI-4 (Pin 4) = Start   -> raw bit 3
  // PI-5 (Pin 13) = Up     -> raw bit 4
  // PI-6 (Pin 14) = Down   -> raw bit 5
  // PI-7 (Pin 15) = Left   -> raw bit 6
  // PI-8 (Pin 1)  = Right  -> raw bit 7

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

