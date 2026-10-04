#include <noftypes.h>
#include <nesinput.h>
#include <log.h>
#include <Arduino.h>
#include "hw_config.h"

static nesinput_t *nes_input[MAX_CONTROLLERS];
static int active_entries = 0; 
static int pad0_readcount, pad1_readcount, ppad_readcount;
//extern "C" int nes_get_gamepad_state();

// Exposed from osd.cpp
extern uint16_t osd_paddle_adc;
extern uint8_t g_paddle_debug_print;
extern uint8_t g_is_arkanoid_game;

static int retrieve_type(int type)
{
   int i, value = 0;

   for (i = 0; i < active_entries; i++)
   {
      ASSERT(nes_input[i]);

      if (type == nes_input[i]->type)
         value |= nes_input[i]->data;
   }

   return value;
}

static uint8 get_pad0(void)
{
   uint8 value;

   value = (uint8) retrieve_type(INP_JOYPAD0);
 
   if ((value & INP_PAD_UP) && (value & INP_PAD_DOWN))
      value &= ~(INP_PAD_UP | INP_PAD_DOWN);

   if ((value & INP_PAD_LEFT) && (value & INP_PAD_RIGHT))
      value &= ~(INP_PAD_LEFT | INP_PAD_RIGHT);
 
   return (0x40 | ((value >> pad0_readcount++) & 1));
}

static uint8 get_pad1(void)
{
   uint8 value;

   value = (uint8) retrieve_type(INP_JOYPAD1);
 
   if ((value & INP_PAD_UP) && (value & INP_PAD_DOWN))
      value &= ~(INP_PAD_UP | INP_PAD_DOWN);

   if ((value & INP_PAD_LEFT) && (value & INP_PAD_RIGHT))
      value &= ~(INP_PAD_LEFT | INP_PAD_RIGHT);
 
   return (0x40 | ((value >> pad1_readcount++) & 1));
}

static uint8 get_zapper(void)
{
   return (uint8) (retrieve_type(INP_ZAPPER));
}

static uint8 get_powerpad(void)
{
   int value;
   uint8 ret_val = 0;
   
   value = retrieve_type(INP_POWERPAD);

   if (((value >> 8) >> ppad_readcount) & 1)
      ret_val |= 0x10;
   if (((value & 0xFF) >> ppad_readcount) & 1)
      ret_val |= 0x08;

   ppad_readcount++;

   return ret_val;
}

static uint8 get_vsdips0(void)
{
   return (retrieve_type(INP_VSDIPSW0));
}

static uint8 get_vsdips1(void)
{
   return (retrieve_type(INP_VSDIPSW1));
}

// static uint8 get_arkanoid(void)
// {
//    uint8 value = retrieve_type(INP_ARKANOID);

//    if ((value >> (7 - ark_readcount++)) & 1)
//       return 0x02;
//    else
//       return 0;
// }

static inline uint8 map_range(uint32_t val, uint32_t in_min, uint32_t in_max, uint8 out_min, uint8 out_max)
{
   if (val <= in_min) return out_min;
   if (val >= in_max) return out_max;

   return out_min + (uint8)(((val - in_min) * (out_max - out_min)) / (in_max - in_min));
}
// 12-bit smoothed ADC accumulator (16-bit fixed-point)
static uint32_t adc_ema = 0;
static uint8_t current_raw_pos = 0;

static inline uint8_t get_filtered_paddle_pos(void)
{
    uint16_t raw_adc = osd_paddle_adc;

    // Initialize accumulator on first run
    if (adc_ema == 0) {
        adc_ema = raw_adc << 3;
    }

    // 1. Exponential Moving Average (Alpha = 1/8)
    // Smooths out high-frequency ESP32 ADC thermal noise
    adc_ema = adc_ema - (adc_ema >> 3) + raw_adc;
    uint32_t smoothed_adc = adc_ema >> 3;

    // 2. Map smoothed 12-bit value to Vaus range
    uint8_t target_pos = map_range(smoothed_adc, PADDLE_INMIN, PADDLE_INMAX, PADDLE_OUTMIN, PADDLE_OUTMAX);

    // 3. Hysteresis: Only update position if moved by > 1 step or hitting end walls
    int diff = (int)target_pos - (int)current_raw_pos;
    if (diff > 1 || diff < -1 || target_pos == PADDLE_OUTMIN || target_pos == PADDLE_OUTMAX) {
        current_raw_pos = target_pos;
    }

    return current_raw_pos;
}

static uint8 latched_pos = 0;
static uint8 get_arkanoid(void)
{
   // Start with 0xF8 to pass the ROM's open bus detection
   // Bit 0 (Fire) = 0, Bit 1 (Data) = 0 by default in 0xF8
   //uint8 result = 0xF8;//ostensibly disables both ports
   
   // 0x40 sets Bit 6 (Open Bus), leaving Bits 2, 3, 4, 5 LOW (0)
   uint8 result = 0x00;//gamepad input still works but not paddle
   
   // Vaus Fire Button on Data Line 0 (Bit 0 / 0x01)
   // if (osd_paddle_fire) {
   //    result |= 0x01;
   // }

   // Latch the ADC position byte ONCE on the first read of the frame
   if (ark_readcount == 0) {
      //uint32 adc_val = osd_paddle_adc;
      //if (adc_val > PADDLE_INMAX) adc_val = PADDLE_INMAX;
      //if (adc_val < PADDLE_INMIN) adc_val = PADDLE_INMIN;

      // Scale ADC (0..4095) to valid Vaus range (0x62 to 0xF0)
      
      uint8 raw_pos = get_filtered_paddle_pos();//map_range(osd_paddle_adc, PADDLE_INMIN, PADDLE_INMAX, PADDLE_OUTMIN, PADDLE_OUTMAX);
      
      // Invert bits for the ROM's EOR #$FF instruction
      latched_pos = raw_pos ^ 0xFF;
   }


   // Stream serial position on Data Line 1 (Bit 1 / 0x02)
   if (ark_readcount < 8) {
      uint8 bit = (latched_pos >> (7 - ark_readcount)) & 0x01; //(paddle_pos >> ark_readcount) & 0x01;

      if (bit) {
         result |= 0x10; // Use Bit 4 (0x10) instead of Bit 1 (0x02)
      } 
      #if DEBUG_PADDLE
         if (ark_readcount>7) g_paddle_debug_print=1;
         if (g_paddle_debug_print){
            printf("[ARK] count:%d | pos:0x%02X | bit:%d | res:0x%02X\n", 
               ark_readcount, latched_pos, bit, result);
             if (ark_readcount >= 7) g_paddle_debug_print = 0;
         }
      #endif
      ark_readcount++;
   } else {
      // After 8 reads, hold Bit 1 LOW (or HIGH if needed)
      //result &= ~0x02;
      //result |= 0x02;// FORCE D1 HIGH (0x42) AFTER 8 READS TO SIMULATE COUNTER LATCH
      result &= ~0x10;// |= 0x10;
   }

   return result;
}

uint8 input_get(int types)
{
   uint8 value = 0;

   if (types & INP_JOYPAD0)
      value |= get_pad0();
   if (types & INP_JOYPAD1)
      value |= get_pad1();
   if (types & INP_ZAPPER)
      value |= get_zapper();
   if (types & INP_POWERPAD)
      value |= get_powerpad();
   if (types & INP_VSDIPSW0)
      value |= get_vsdips0();
   if (types & INP_VSDIPSW1)
      value |= get_vsdips1();
   if (types & INP_ARKANOID)
      value |= get_arkanoid();

   return value;
}
 
void input_register(nesinput_t *input)
{
   if (NULL == input)
      return;

   nes_input[active_entries] = input;
   active_entries++;
}

void input_event(nesinput_t *input, int state, int value)
{
   ASSERT(input);

   if (state == INP_STATE_MAKE)
      input->data |= value;  
   else  
      input->data &= ~value;  
}



void input_strobe(void)
{
   pad0_readcount = 0;
   pad1_readcount = 0;
   ppad_readcount = 0;
   ark_readcount = 0;
   #if DEBUG_PADDLE
   if (g_paddle_debug_print){printf("[STROBE] ark_readcount reset to 0\n");}
   #endif
}
