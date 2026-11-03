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
static int nes_controller_state = 0;
//extern uint8_t hybrid_vaus_paddle_byte;

void setup_controller() {
  pinMode(GPAD_SHIFT_REG_DATA, INPUT);
  pinMode(GPAD_SHIFT_REG_LATCH, OUTPUT);
  pinMode(GPAD_SHIFT_REG_CLOCK, OUTPUT);
  pinMode (PADDLE_ADC_PIN, INPUT);//paddle

  digitalWrite(GPAD_SHIFT_REG_LATCH, LOW);
  digitalWrite(GPAD_SHIFT_REG_CLOCK, LOW);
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
extern "C" int nes_get_ingame_gamepad_state(){
  return nes_controller_state; //assuming 8 bits or lower 8 bits
}

extern "C" int IRAM_ATTR nes_get_gamepad_state() {
  // 1. Snapshot inputs into shift registers
  digitalWrite(GPAD_SHIFT_REG_LATCH, HIGH);
  delayMicroseconds(1); // 1,000 ns setup time
  digitalWrite(GPAD_SHIFT_REG_LATCH, LOW);
  delayMicroseconds(1);
  
  // #if USE_HYBRID_ADC_VAUS
  // uint16_t raw = 0;
  // for (int i = 0; i < 16; i++) {
  //   raw <<= 1;
    
  //   // Read current bit
  //   if (digitalRead(GPAD_SHIFT_REG_DATA) == HIGH) {
  //     raw |= 1;
  //   }

  //   // Pulse clock to shift the next bit onto Q8
  //   digitalWrite(GPAD_SHIFT_REG_CLOCK, HIGH);
  //   delayMicroseconds(1); // 1,000 ns pulse width
  //   digitalWrite(GPAD_SHIFT_REG_CLOCK, LOW);
  //   delayMicroseconds(1); // 1,000 ns propagation wait for next iteration
  // }

  // // Active-low buttons (clocks 1-8 / upper byte)
  // uint8_t buttons = ~(raw >> 8);

  // // Vaus ADC byte (clocks 9-16 / lower byte)
  // uint8_t prevPaddle = hybrid_vaus_paddle_byte;
  // hybrid_vaus_paddle_byte = (uint8_t)(raw & 0xFF);

  // #if DEBUG_PADDLE
  //   // Prevent unsigned wraparound false positives at 0/255 boundaries
  //   int delta = (int)hybrid_vaus_paddle_byte - (int)prevPaddle;
  //   if (delta > 1 || delta < -1) {
  //       printf("[controller.cpp] VAUS: %d\n", hybrid_vaus_paddle_byte);
  //   }
  // #endif

  // #else // Standard 8-bit controller
  uint8_t raw = 0;  
  for (int i = 0; i < 8; i++) {
    raw <<= 1;
    
    if (digitalRead(GPAD_SHIFT_REG_DATA) == HIGH) {
      raw |= 1;
    }

    digitalWrite(GPAD_SHIFT_REG_CLOCK, HIGH);
    delayMicroseconds(1);
    digitalWrite(GPAD_SHIFT_REG_CLOCK, LOW);
    delayMicroseconds(1);
  }
  uint8_t buttons = ~raw;
  //#endif

  int state = 0;
  if (buttons & (1 << 7)) state |= NES_A;
  if (buttons & (1 << 6)) state |= NES_B;
  if (buttons & (1 << 5)) state |= NES_SELECT;
  if (buttons & (1 << 4)) state |= NES_START;
  if (buttons & (1 << 3)) state |= NES_UP;
  if (buttons & (1 << 2)) state |= NES_DOWN;
  if (buttons & (1 << 1)) state |= NES_LEFT;
  if (buttons & (1 << 0)) state |= NES_RIGHT;
  
  nes_controller_state = state;
  return state;
}

