#include <Arduino.h>
#include <SPI.h>
#include "hw_config.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/stream_buffer.h>
#include <esp_adc/adc_oneshot.h>

#if USE_SD_MMC
#include <SD_MMC.h>
#else
#include <SD.h>
#endif

#include <FS.h>
#include "tft_driver.h"
//#include "turning.h"
#include "SplashScreen.h"

#define SplashScreen_W 280
#define SplashScreen_H 240

#include <driver/i2s.h>
#define AUDIO_BUF_BYTES 4096

#include <string.h>
#include <stdarg.h>
#include "gametank_gte.h"

extern "C" {
#include "noftypes.h"
#include "bitmap.h"
#include "osd.h"
#include "nofrendo.h"
#include "nesinput.h"
#include "event.h"
#include "nofconfig.h"
}
 
#define AUDIO_GAIN 100  
#define TARGET_FRAME_MICROS 16666   
 
ActiveSystem targetSystem = SYSTEM_NES;

int master_volume = 100;
bool show_fps = false;
bool select_pressed = false;
static bool runtime_sound_enabled = false;

extern TFTDriver tft;
extern "C" int get_gamepad_state();
extern "C" int nes_get_ingame_gamepad_state();
static unsigned long last_print = 0;

spi_device_handle_t spi_handle = NULL;
// // Helper function sitting at file scope
// static void output_pwm_sample(int16_t raw_sample) {
//   int32_t sample = raw_sample;

//   // Apply volume / attenuation math
//   sample = (sample * master_volume) / 100;

//   // Clamp 16-bit signed limits
//   if (sample > 32767) sample = 32767;
//   if (sample < -32768) sample = -32768;

//   // Convert 16-bit signed (-32768..32767) to 8-bit unsigned (0..255)
//   uint8_t pwm_duty = (uint8_t)(((sample + 32768) >> 8) & 0xFF);

//   // Write duty cycle to hardware timer on GPIO 13
//   ledcWrite(AUDIO_PWM_PIN, pwm_duty);
// }

static inline uint16_t scale_color_565(uint16_t color565, uint8_t alpha) {
    // Extract raw 5-6-5 channels
    uint32_t r = (color565 >> 11) & 0x1F;
    uint32_t g = (color565 >> 5)  & 0x3F;
    uint32_t b =  color565        & 0x1F;

    // Scale channels by alpha (0-255)
    r = (r * alpha) >> 8;
    g = (g * alpha) >> 8;
    b = (b * alpha) >> 8;

    // Recombine into RGB565
    uint16_t scaled = (uint16_t)((r << 11) | (g << 5) | b);

    // Swap bytes to Big-Endian for ST7789 SPI input
    return __builtin_bswap16(scaled);
}
static inline uint16_t scale_color_444(uint16_t color565, uint8_t alpha) {
    uint32_t r = (((color565 >> 11) & 0x1F) * alpha) >> 8; // 5-bit Red scaled
    uint32_t g = (((color565 >> 5)  & 0x3F) * alpha) >> 8; // 6-bit Green scaled
    uint32_t b = (( color565        & 0x1F) * alpha) >> 8; // 5-bit Blue scaled

    // Shift down to 4 bits per channel and construct 0x0RGB
    return (((r >> 1) & 0x0F) << 8) | (((g >> 2) & 0x0F) << 4) | ((b >> 1) & 0x0F);
}
static uint16_t swap_rb_565(uint16_t color) {
  uint16_t r = (color >> 11) & 0x1F;
  uint16_t g = (color >> 5) & 0x3F;
  uint16_t b = color & 0x1F;
  return (uint16_t)((b << 11) | (g << 5) | r);
}
static uint16_t swap_rb_444(uint16_t color) {
  uint16_t r = (color >> 11) & 0x1F;
  uint16_t g = (color >> 5) & 0x3F;
  uint16_t b = color & 0x1F;
  uint16_t color444 = (r << 8) | (g << 4) | b;
  return color444;//(uint16_t)((b << 11) | (g << 5) | r);
}

static int phase = 0;

static void draw_magic(uint8_t alpha) {
  int x_offset = (HW_TFT_DISPLAY_WIDTH - SplashScreen_W)>>1;// 20;
  if (!IS_GMT028) x_offset += 20;

#if USE_12BIT
  // 12bpp requires 1.5 bytes per pixel (e.g., 256px -> 384 bytes)
  static uint8_t line[(SplashScreen_W * 3) / 2];

  for (int y = 0; y < SplashScreen_H; y++) {
    int row = y * SplashScreen_W;
    int dst_idx = 0;

    for (int x = 0; x < SplashScreen_W; x += 2) {
      uint16_t cA = pgm_read_word(&SplashScreen[row + x]);
      uint16_t cB = pgm_read_word(&SplashScreen[row + x + 1]);

      // scale_color_444 returns 12-bit color formatted as 0x0RGB
      uint16_t pA = scale_color_444(cA, alpha);
      uint16_t pB = scale_color_444(cB, alpha);

      // Pack 2 pixels (pA, pB) into 3 sequential SPI bytes
      line[dst_idx++] = (pA >> 4) & 0xFF;                          // R1 | G1
      line[dst_idx++] = ((pA & 0x0F) << 4) | ((pB >> 8) & 0x0F);   // B1 | R2
      line[dst_idx++] = pB & 0xFF;                                 // G2 | B2
    }

    tft.pushImage12bpp(x_offset, y, SplashScreen_W, 1, line, true);
  }
  #else
  static uint16_t line[SplashScreen_W];
  for (int y = 0; y < SplashScreen_H; y++) {
    int row = y * SplashScreen_W;
    for (int x = 0; x < SplashScreen_W; x++) {
      uint16_t c = pgm_read_word(&SplashScreen[row + x]);
      //c = swap_rb_565(c);
      line[x] = scale_color_565(c, alpha);
    }
    tft.pushImageBarebones(x_offset, y, SplashScreen_W, 1, line, true);
  }
  #endif
}

static void show_magic() {
  static bool shown = false;
  if (shown) {
    return;
  }
  shown = true;

  const int fade_in_ms = 300;
  const int hold_ms = 500;
  const int fade_out_ms = 500;
  const int steps = 30;
  const int step_delay_in = fade_in_ms / steps;
  const int step_delay_out = fade_out_ms / steps;

  tft.fillScreen(0x0000);
  for (int i = 0; i <= steps; i++) {
    if (get_gamepad_state() == NES_A) return;
    uint8_t alpha = (uint8_t)((i * 255) / steps);
    draw_magic(alpha);
    delay(step_delay_in);
  }

  delay(hold_ms);

  for (int i = steps; i >= 0; i--) {
    if (get_gamepad_state() == NES_A) return;
    uint8_t alpha = (uint8_t)((i * 255) / steps);
    draw_magic(alpha);
    delay(step_delay_out);
  }

  tft.fillScreen(0x0000);
}
 
static int16_t stereo_buffer[2048];
static int16_t mono_buffer[1024];
static void (*emulator_audio_callback)(void *buffer, int length) = NULL;
 
static uint16_t myPalette444[256];
static uint16_t myPalette565[256];
static uint16_t myPalette565_swapped[256];

static bitmap_t *game_bitmap = NULL;
static bool video_ready = false;
#if USE12BIT
static uint8_t *frame_buffer = NULL;  
#else
static uint16_t *frame_buffer = NULL;  
#endif
static bool low_mem_video_mode = false;
 
//unsigned long frame_start_time = 0;
unsigned long frame_count = 0;
unsigned long last_fps_update = 0;
int current_fps = 0;
 
#define INP_JOYPAD0 0x0001
static nesinput_t joypad_p1;

#define HW_MASK_A 0x01
#define HW_MASK_B 0x02
#define HW_MASK_SELECT 0x04
#define HW_MASK_START 0x08
#define HW_MASK_UP 0x10
#define HW_MASK_DOWN 0x20
#define HW_MASK_LEFT 0x40
#define HW_MASK_RIGHT 0x80

#define INP_PAD_A 0x01
#define INP_PAD_B 0x02
#define INP_PAD_SELECT 0x04
#define INP_PAD_START 0x08
#define INP_PAD_UP 0x10
#define INP_PAD_DOWN 0x20
#define INP_PAD_LEFT 0x40
#define INP_PAD_RIGHT 0x80
 
esp_timer_handle_t nes_timer_handle = NULL;
void (*emu_timer_callback)(void) = NULL;

void IRAM_ATTR timer_callback_handler(void *arg) {
  if (emu_timer_callback) emu_timer_callback();
}
 
void selectGameTankRom(const char* filepath) {
    gametank::gametank_console.nextfilename = filepath;
    gametank::gametank_console.nexttype = gametank::GTE_SYSTEM_GAMETANK;
}

extern char *global_rom_data;
extern int global_rom_size;

extern "C" bool vid_preload_rom(const char *path);
extern "C" int osd_rom_open(const char *path);
extern "C" int osd_rom_read(void *dst, int len);
extern "C" void osd_rom_close(void);
 // Global variables to expose to nesinput.c
extern "C" {
    //uint8_t hybrid_vaus_paddle_byte = 0;
    uint8_t osd_paddle_adc = 128;//2048; // Default center
    //uint8_t g_is_arkanoid_game = 0;
    uint8_t g_paddle_debug_print = 0;
    uint8_t ppu_dirty_lines[240];
    uint8_t field_parity = 0;
}
#define MAX_GAMES 50
struct {
  char names[MAX_GAMES][32];
  int count;
  int selected;
} game_list = {{}, 0, 0};

int menu_volume = AUDIO_VOLUME;
bool menu_brightness = true;
 
void scan_games() {
  // Use SD_MMC instead of SD to match your mounted card slot
  #if USE_SD_MMC
  File root = SD_MMC.open("/");
  #else
  File root = SD.open("/");
  #endif
  game_list.count = 0;
  
  if (!root) {
    #if USE_SD_MMC
    Serial.println("[MENU] Failed to open root directory on SD_MMC!");
    #else
    Serial.println("[MENU] Failed to open root directory on SD!");
    #endif
    return;
  }
  
  while (true) {
    File entry = root.openNextFile();
    if (!entry) break;
    
    if (!entry.isDirectory() && game_list.count < MAX_GAMES) {
      String name = entry.name();
      
      // Strip leading slash if present (e.g. "/smb.nes" -> "smb.nes")
      if (name.startsWith("/")) {
        name = name.substring(1);
      }

      if ((name.endsWith(".nes") || name.endsWith(".NES") || name.endsWith(".gtr")) && (!name.startsWith("._"))) {
        strncpy(game_list.names[game_list.count], name.c_str(), 31);
        game_list.names[game_list.count][31] = '\0';
        game_list.count++;
        if (name.endsWith(".gtr")) Serial.printf("[MENU] Found GameTank ROM: %s\n", name.c_str());
        else Serial.printf("[MENU] Found NES ROM: %s\n", name.c_str());
      }
    }
    entry.close();
  }
  root.close();
}
 
void draw_menu() {
  int x_offset = 20;
  if (!IS_GMT028) x_offset += 20;

  tft.fillScreen(0x0000);  
  delay(100);
   
  tft.drawFilledRect(x_offset, 0, DISPLAY_WIDTH, 50, 0xF800);  
  delay(50);
   
  Serial.println("[MENU] Drawing title...");
  tft.drawString(20 + x_offset, 10, "NES EMULATOR", 0xFFFF, 0xF800, 2);
   
  Serial.println("[MENU] Drawing game list...");
  int start_y = 70;
  for (int i = 0; i < game_list.count && i < 4; i++) {
    uint16_t color = (i == game_list.selected) ? 0xF800 : 0xFFFF;  
    char display_name[32];
    strncpy(display_name, game_list.names[i], 31);
    display_name[31] = '\0';
     
    char *dot = strchr(display_name, '.');
    if (dot) *dot = '\0';
    
    Serial.printf("  [%d] %s\n", i, display_name);
    tft.drawString(20 + x_offset, start_y + (i * 30), display_name, color, 0x0000, 1);
  }
  
  Serial.println("[MENU] Drawing controls...");
  #if USE_12BIT
  tft.drawString(10 + x_offset, 220, "UP/DOWN:Select  A:Play  SELECT:Settings", myPalette444[0xFFFF], 0x0000, 1);
  #else
  tft.drawString(10 + x_offset, 220, "UP/DOWN:Select  A:Play  SELECT:Settings", 0xFFFF, 0x0000, 1);
  #endif
  delay(100);
}

void draw_settings() {
  int x_offset = 20;
  if (!IS_GMT028) x_offset += 20;

  tft.fillScreen(0x0000);
  delay(50);
   
  tft.drawFilledRect(x_offset, 0, DISPLAY_WIDTH, 50, 0x001F); 
  
  tft.drawString(20 + x_offset, 10, "SETTINGS", 0xFFFF, 0x001F, 2);
  
  tft.drawString(20 + x_offset, 80, "Volume: ", 0xFFFF, 0x0000, 1);
  char vol_str[10];
  snprintf(vol_str, 10 + x_offset, "%d%%", menu_volume);
  tft.drawString(100 + x_offset, 80, vol_str, 0x07E0, 0x0000, 1);
  
  tft.drawString(10 + x_offset, 220, "UP/DOWN:Volume  A:Save  B:Back", 0xFFFF, 0x0000, 1);
}
extern "C" int show_menu() {
  int x_offset = 20;
  if (!IS_GMT028) x_offset += 20;

  Serial.println("\n[MENU] Starting menu system...");
  digitalWrite(TFT_BLK_PIN, LOW);

  show_magic();
  tft.fillScreen(0x0000);

  
  scan_games();
  Serial.printf("[MENU] Found %d games\n", game_list.count);
  
  if (game_list.count == 0) {
    Serial.println("[MENU] No games found!");
    tft.fillScreen(0xF800); 
    delay(3000);
    return -1;
  }
  
  game_list.selected = 0;
  int top_index = 0; 
  bool in_menu = true;
  unsigned long last_input = 0;
  int last_selected = -1;
  
  bool needs_full_redraw = true;
  bool needs_list_redraw = false;

  auto draw_menu_item = [&](int screen_idx, int game_idx, bool selected) {
    int y_pos = 50 + (screen_idx * 40);
    uint16_t bg = selected ? 0xF800 : 0x0000;
    uint16_t fg = 0xFFFF;
    int x_offset = 20;
    if (!IS_GMT028) x_offset += 20;
    
    char display_name[32];
    strncpy(display_name, game_list.names[game_idx], 31);
    display_name[31] = '\0';
    char *dot = strchr(display_name, '.');
    if (dot) *dot = '\0';
    #if USE_12BIT
    tft.drawFilledRect_12bit(x_offset, y_pos - 5, DISPLAY_WIDTH, 35, bg);
    #else
    tft.drawFilledRect(x_offset, y_pos - 5, DISPLAY_WIDTH, 35, bg);
    #endif
    tft.drawString(20 + x_offset, y_pos, display_name, fg, bg, 1);
  };
  
  while (in_menu) {
    if (needs_full_redraw) {
      tft.fillScreen(0x0000); 
      tft.drawString(10 + x_offset, 10, "GAME MENU", 0xFFFF, 0x0000, 2);
      
      for (int i = 0; i < 4 && (top_index + i) < game_list.count; i++) {
        draw_menu_item(i, top_index + i, (top_index + i) == game_list.selected);
      }
      
      tft.drawString(10 + x_offset, DISPLAY_HEIGHT - 40, "UP/DN: Select", 0x07E0, 0x0000, 1);
      tft.drawString(10 + x_offset, DISPLAY_HEIGHT - 20, "A: Play  SEL: Settings", 0x07E0, 0x0000, 1);
      
      last_selected = game_list.selected;
      needs_full_redraw = false;
      needs_list_redraw = false;
    } 
    else if (needs_list_redraw) {
      tft.drawFilledRect(x_offset, 45, DISPLAY_WIDTH, 155, 0x0000); 
      
      for (int i = 0; i < 4 && (top_index + i) < game_list.count; i++) {
        draw_menu_item(i, top_index + i, (top_index + i) == game_list.selected);
      }
      
      last_selected = game_list.selected;
      needs_list_redraw = false;
    } 
    else if (last_selected != game_list.selected) {
      if (last_selected >= top_index && last_selected < top_index + 4) {
        draw_menu_item(last_selected - top_index, last_selected, false);
      }
      draw_menu_item(game_list.selected - top_index, game_list.selected, true);
      last_selected = game_list.selected;
    }
    
    int hw = get_gamepad_state();
    
    if ((millis() - last_input) > 150) {
      if (hw & HW_MASK_UP) {
        if (game_list.selected > 0) {
          game_list.selected--;
          if (game_list.selected < top_index) {
            top_index = game_list.selected;
            needs_list_redraw = true; 
          }
          last_input = millis();
        }
      }
      if (hw & HW_MASK_DOWN) {
        if (game_list.selected < game_list.count - 1) {
          game_list.selected++;
          if (game_list.selected >= top_index + 4) {
            top_index = game_list.selected - 3;
            needs_list_redraw = true;
          }
          last_input = millis();
        }
      }
      if (hw & HW_MASK_A) {
        tft.fillScreen(0x0000);  
        delay(300);
        //g_is_arkanoid_game = 1;//always enable vaus controller
        //Serial.println("[MENU] Not Arkanoid Game!");
        return game_list.selected;
      }
      if (hw & HW_MASK_SELECT) {
        bool in_settings = true;
        unsigned long settings_input = 0;
        int last_menu_volume = -1;
        bool settings_full_redraw = true;
        
        while (in_settings) {
          if (settings_full_redraw) {
            tft.fillScreen(0x0000);
            tft.drawString(10, 10, "VOLUME SETTINGS", 0xFFFF, 0x0000, 2);
            tft.drawString(10, DISPLAY_HEIGHT - 40, "UP/DN: Adjust", 0x07E0, 0x0000, 1);
            tft.drawString(10, DISPLAY_HEIGHT - 20, "A: Save  B: Cancel", 0x07E0, 0x0000, 1);
            settings_full_redraw = false;
            last_menu_volume = -1;
          }

          if (last_menu_volume != menu_volume) {
            char vol_str[20];
            sprintf(vol_str, "Vol: %d%%", menu_volume);
            tft.drawFilledRect(20, 60, 200, 20, 0x0000);
            tft.drawString(20, 60, vol_str, 0x07E0, 0x0000, 2);

            int bar_width = (menu_volume * (DISPLAY_WIDTH - 40)) / 200;
            tft.drawFilledRect(20, 120, DISPLAY_WIDTH - 40, 30, 0x4208); 
            tft.drawFilledRect(20, 120, bar_width, 30, 0xF800);

            last_menu_volume = menu_volume;
          }
          
          int hw2 = get_gamepad_state();
          
          if ((millis() - settings_input) > 150) {
            if (hw2 & HW_MASK_UP) {
              menu_volume = min(200, menu_volume + 10);
              master_volume = menu_volume;
              settings_input = millis();
            }
            if (hw2 & HW_MASK_DOWN) {
              menu_volume = max(0, menu_volume - 10);
              master_volume = menu_volume;
              settings_input = millis();
            }
            if (hw2 & HW_MASK_A || hw2 & HW_MASK_B) {
              in_settings = false;
            }
          }
          delay(50);
        }
        last_input = millis();
        needs_full_redraw = true; 
      }
    }
    delay(20);
  }
  return -1;
}

extern "C" const char *get_selected_game() {
  static char game_path[64];
  if (game_list.selected < game_list.count) {
    // Cleanly format path with a single leading slash
    const char *name = game_list.names[game_list.selected];
    if (name[0] == '/') {
      snprintf(game_path, 64, "%s", name);
    } else {
      snprintf(game_path, 64, "/%s", name);
    }
    if (((String) game_path).endsWith(".gtr")) {
      Serial.println("GameTank Game Selected!");
      targetSystem = SYSTEM_GAMETANK;
      selectGameTankRom(game_path);
    } else {targetSystem = SYSTEM_NES;}
    return game_path;
  }
  return "/smb.nes";  // Default fallback
}
/*
extern "C" char *osd_getromdata(void) {
  const char *rom_path = get_selected_game();
  
  Serial.printf("[ROM] osd_getromdata loading: %s\n", rom_path);
  Serial.flush();
  
  if (global_rom_data == NULL) {
    Serial.println("[ROM] global_rom_data is NULL - loading from SD...");
    Serial.flush();
    
    bool loaded = false;
    try {
      loaded = vid_preload_rom(rom_path);
    } catch (...) {
      Serial.println("[ROM] EXCEPTION during ROM preload!");
      loaded = false;
    }
    
    if (!loaded) {
      Serial.printf("[ROM] CRITICAL: Failed to load ROM file: %s\n", rom_path);
      return NULL;
    }
  }
  
  if (global_rom_data == NULL) {
    Serial.println("[ROM] FATAL: Still no ROM data after load attempt!");
    return NULL;
  }

  Serial.printf("[ROM] ROM ready: %d bytes\n", global_rom_size);
  return global_rom_data;
}

extern "C" void osd_release_romdata(void) {
  if (global_rom_data) {
    free(global_rom_data);
    global_rom_data = NULL;
    global_rom_size = 0;
  }
}*/
// Private module-scoped variables
static StreamBufferHandle_t audioStreamBuffer = NULL;
static TaskHandle_t audioTaskHandle = NULL;

// Background I2S DMA worker pinned to Core 0
static void audio_task_core0(void *pvParameters) {
  uint8_t pcmBuffer[512];
  size_t bytes_written = 0;

  for (;;) {
    size_t bytes_read = xStreamBufferReceive(
      audioStreamBuffer,
      pcmBuffer,
      sizeof(pcmBuffer),
      pdMS_TO_TICKS(10)
    );

    if (bytes_read > 0) {
      // Blocking write occurs strictly on Core 0
      i2s_write(I2S_NUM_0, pcmBuffer, bytes_read, &bytes_written, portMAX_DELAY);
    } else {
      vTaskDelay(pdMS_TO_TICKS(1)); // Yield to keep Watchdog Timer happy
    }
  }
}

extern "C" int osd_init_sound(void) {
  if (!runtime_sound_enabled) {
    Serial.println("Audio disabled by runtime config (-sound not set)");
    return 0;
  }

  Serial.println("Initializing I2S audio...");
  
  vTaskDelay(pdMS_TO_TICKS(50)); //let caps fill up

  i2s_config_t i2s_config = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
      .sample_rate = AUDIO_SAMPLE_RATE,//22050, // Match your emulator core output rate (e.g. 22050 or 44100)
      .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
      .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT, //I2S_CHANNEL_FMT_RIGHT_LEFT, //
      .communication_format = I2S_COMM_FORMAT_STAND_I2S,
      .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
      .dma_buf_count = DMA_BUFFER_COUNT,//12,//8,   // Increase from 2-4 to 8
      .dma_buf_len = DMA_BUFFER_LENGTH,//256,//512,//256   // Increase buffer length (e.g., 256 to 512)
      .use_apll = false,
      .tx_desc_auto_clear = true // Automatically clear DMA descriptors on underrun to prevent loud buzz
  };
  i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_BCK,
    .ws_io_num = I2S_WS,
    .data_out_num = I2S_DO,
    .data_in_num = I2S_PIN_NO_CHANGE
  };

  esp_err_t err;
  if ((err = i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL)) != ESP_OK) {
    Serial.printf("I2S driver install failed: %d\n", err);
    return -1;
  }
  if ((err = i2s_set_pin(I2S_NUM_0, &pin_config)) != ESP_OK) {
    Serial.printf("I2S set pin failed: %d\n", err);
    return -1;
  }
  i2s_set_clk(I2S_NUM_0, AUDIO_SAMPLE_RATE, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_MONO);
  i2s_zero_dma_buffer(I2S_NUM_0);
  // uint8_t silence[512] = {0};
  // size_t bytes_written = 0;
  // for (int i = 0; i < 4; i++) {
  //   i2s_write(I2S_NUM_0, silence, sizeof(silence), &bytes_written, portMAX_DELAY);
  // }

// Allocate ring buffer and spawn Core 0 consumer task
  if (audioStreamBuffer == NULL) {
    audioStreamBuffer = xStreamBufferCreate(AUDIO_BUF_BYTES, 32);
    xTaskCreatePinnedToCore(
      audio_task_core0,
      "AudioCore0",
      3072,
      NULL,
      5,
      &audioTaskHandle,
      0 // Core 0
    );
  }

  Serial.println("I2S audio initialized successfully");

  return 0;

}

extern "C" void osd_getsoundinfo(sndinfo_t *info) {
  info->sample_rate = AUDIO_SAMPLE_RATE;
  info->bps = 16;
}

extern "C" void osd_setsound(void (*playfunc)(void *buffer, int length)) {
  emulator_audio_callback = runtime_sound_enabled ? playfunc : NULL;
}

extern "C" void osd_stopsound(void) {
  if (!runtime_sound_enabled) return;
  i2s_zero_dma_buffer(I2S_NUM_0);
}

// Non-blocking hand-off from Core 1 to Core 0
extern "C" void osd_getsamples(void *stream, int len) {
  if (audioStreamBuffer != NULL && stream != NULL && len > 0) {
    int bytes = len * sizeof(int16_t);
    xStreamBufferSend(audioStreamBuffer, stream, bytes, 0);
  }
}

extern "C" void osd_writesound(void *stream, int len) {}

extern "C" void osd_initvideo(int *lines) {
  *lines = NES_SCREEN_HEIGHT;
  Serial.printf("osd_initvideo called, lines=%d\n", *lines);
}

extern "C" void osd_shutdownvideo() {}

extern "C" void osd_setscreen(int x, int y, int width, int height) {}

void init_palette_444(rgb_t *pal) {
if (!pal) return;
  for (int i = 0; i < 256; i++) {
    int nes_idx = i & 0x3F; 

    // Extract upper 4 bits for each channel (0-255 -> 0-15)
    uint8_t r4 = pal[nes_idx].r >> 4;
    uint8_t g4 = pal[nes_idx].g >> 4;
    uint8_t b4 = pal[nes_idx].b >> 4;

    // Store as 0x0RGB
    myPalette444[i] = ((uint16_t)r4 << 8) | ((uint16_t)g4 << 4) | b4;
  }
}

extern "C" void osd_setpalette(rgb_t *pal) {
  if (!pal) return;

  for (int i = 0; i < 256; i++) {
    // Mask to 64-color NES palette range to handle offset indices
    int nes_idx = i & 0x3F; 

    uint16_t c = tft.color565(pal[nes_idx].r, pal[nes_idx].g, pal[nes_idx].b);
    
    myPalette565[i] = c;
    myPalette565_swapped[i] = __builtin_bswap16(c);
  }
}

extern "C" int get_gamepad_state();

static adc_oneshot_unit_handle_t adc1_handle = NULL;

void init_fast_adc() {
    if (adc1_handle != NULL) return;

    // Configure ADC Unit 1
    adc_oneshot_unit_init_cfg_t init_config = {};
    init_config.unit_id = ADC_UNIT_1;
    init_config.ulp_mode = ADC_ULP_MODE_DISABLE;
    
    adc_oneshot_new_unit(&init_config, &adc1_handle);

    // Configure Channel 6 (GPIO 7)
    adc_oneshot_chan_cfg_t config = {};
    config.atten = ADC_ATTEN_DB_12;
    config.bitwidth = ADC_BITWIDTH_12;

    adc_oneshot_config_channel(adc1_handle, PADDLE_ADC_CHAN, &config);
}

inline uint16_t fast_adc_read_raw() {
    int raw_val = 0;
    // Bypasses Arduino layer locks and pin re-configurations
    adc_oneshot_read(adc1_handle, PADDLE_ADC_CHAN, &raw_val);
    return (uint16_t)raw_val;
}

uint8_t read_internal_adc_vaus() { //over-sampled
    // Oversample 4 times to smooth out Gaussian noise
    // 4X is the best performance, 8X is solid with hysteresis

    //4x oversampling
    uint32_t sum = 0;
    for (int i = 0; i < 4; i++) {//4 => 58, 8 57.5,16 gets about 56fps - rock solid
        sum += fast_adc_read_raw();//analogRead(PADDLE_ADC_PIN); // 0 - 4095
    }
    uint16_t avg12 = sum >> 2; // Divide by 4
    // Truncate 12-bit down to 8-bit
    uint8_t current_8bit = (uint8_t)(avg12 >> 4);

    // // Apply 1-LSB Hysteresis deadband to eliminate edge jitter
    //static uint16_t last_stable = 0;
    // ***KEEP HYSTERESIS!***
    // static uint8_t last_stable = 0;
    // uint8_t diff = current_8bit - last_stable;
    // // // Only update if movement exceeds 1 LSB step
    // if (diff > 1 || diff < -1) {//16
    //     last_stable = current_8bit;
    // }

    // return last_stable; //hysteresis
    return current_8bit;//oversampling
    //return (uint8_t) (fast_adc_read_raw()>>4);//raw
}

extern "C" void osd_getinput(void) {
  int hw = get_gamepad_state();
  int nes_data = 0;

  if (hw & HW_MASK_A) nes_data |= INP_PAD_A;
  if (hw & HW_MASK_B) nes_data |= INP_PAD_B;
  if (hw & HW_MASK_SELECT) nes_data |= INP_PAD_SELECT;
  if (hw & HW_MASK_START) nes_data |= INP_PAD_START;
  if (hw & HW_MASK_UP) nes_data |= INP_PAD_UP;
  if (hw & HW_MASK_DOWN) nes_data |= INP_PAD_DOWN;
  if (hw & HW_MASK_LEFT) nes_data |= INP_PAD_LEFT;
  if (hw & HW_MASK_RIGHT) nes_data |= INP_PAD_RIGHT;
  joypad_p1.data = nes_data;


  uint8_t prevPaddle = osd_paddle_adc;
  // Read potentiometer on GPIO 7
  osd_paddle_adc = read_internal_adc_vaus();// analogRead(PADDLE_ADC_PIN);
  #if DEBUG_PADDLE
    //#if !USE_HYBRID_ADC_VAUS
      if ((osd_paddle_adc - prevPaddle > 1 || osd_paddle_adc - prevPaddle < -1)) {
          printf("[OSD] ADC: %d\n", osd_paddle_adc);
          g_paddle_debug_print = 1;
      }
    //#endif
  #endif

}

void ppu_reset_dirty_lines(void) {
    // Force a full redraw on game load / scene reset
    memset(ppu_dirty_lines, 1, sizeof(ppu_dirty_lines));
}

extern "C" int osd_init() {
  Serial.println("[OSD] Initializing...");
  Serial.printf("[OSD] Heap=%u, SPIRAM=%u\n", esp_get_free_heap_size(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  
  Serial.println("[OSD] Initializing joypad...");
  joypad_p1.type = INP_JOYPAD0;
  joypad_p1.data = 0;
  
  input_register(&joypad_p1);
  Serial.println("[OSD] Input registered successfully");
  
  init_fast_adc();

  if (osd_init_sound() != 0) { 
    Serial.println("[OSD] Sound Init FAILED"); 
  }
  
  Serial.printf("[OSD] Post-init Heap=%u, SPIRAM=%u\n", esp_get_free_heap_size(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  ppu_reset_dirty_lines();
  Serial.println("[OSD] Initialization complete");
  return 0;
}

extern "C" void osd_shutdown() {
  if (nes_timer_handle) {
    esp_timer_stop(nes_timer_handle);
    esp_timer_delete(nes_timer_handle);
  }
}

extern "C" int osd_installtimer(int freq, void *func, int func_param, void *func2, int func2_param) {
  emu_timer_callback = (void (*)(void))func;
  const esp_timer_create_args_t timer_args = { .callback = &timer_callback_handler, .name = "nes_timer" };
  esp_timer_create(&timer_args, &nes_timer_handle);
  esp_timer_start_periodic(nes_timer_handle, 1000000 / freq);
  return 0;
}

extern "C" int osd_gettime(void) {
  return millis();
}

extern "C" int osd_makesnapname(char *buf, int len) {
  return 0;
}

extern "C" void osd_getmouse(int *x, int *y, int *button) {
  *x = 0;
  *y = 0;
  *button = 0;
}

char *global_rom_data = NULL;
int global_rom_size = 0;
static File rom_stream_file;

extern "C" bool vid_preload_rom(const char *path) {
  if (global_rom_data) {
    free(global_rom_data);
    global_rom_data = NULL;
  }
  
  Serial.printf("[ROM] Opening file: %s\n", path);
  Serial.flush();
  delay(100);
  
  File file;
  try {
#if USE_SD_MMC
    file = SD_MMC.open(path, FILE_READ);
#else
    file = SD.open(path, FILE_READ);
#endif
  } catch (...) {
    Serial.println("[ROM] EXCEPTION during SD.open()!");
    return false;
  }
  
  if (!file) {
    Serial.println("[ROM] Failed to open file");
    return false;
  }
  
  global_rom_size = file.size();
  Serial.printf("[ROM] File size: %d bytes\n", global_rom_size);
  
  Serial.println("[ROM] Allocating memory...");
  global_rom_data = (char *)heap_caps_malloc(global_rom_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!global_rom_data) {
    Serial.println("[ROM] SPIRAM allocation failed, trying regular heap...");
    global_rom_data = (char *)malloc(global_rom_size);
  }
  
  if (!global_rom_data) {
    Serial.println("[ROM] Memory allocation failed!");
    file.close();
    return false;
  }
  
  Serial.println("[ROM] Reading file into memory...");
  size_t bytes_read = file.readBytes(global_rom_data, global_rom_size);
  file.close();
  
  Serial.printf("[ROM] Read %d bytes\n", bytes_read);
  if (bytes_read != global_rom_size) {
    Serial.printf("[ROM] Error: Expected %d bytes, got %d\n", global_rom_size, bytes_read);
    free(global_rom_data);
    global_rom_data = NULL;
    return false;
  }
  
  Serial.println("[ROM] ROM loaded successfully!");
  return true;
}

#if USE_12BIT

// Packs two 12-bit 0x0RGB palette entries into 3 sequential SPI bytes
static inline void pack_2pixels_rgb444(uint8_t *dst, uint16_t pA, uint16_t pB) {
    dst[0] = (pA >> 4) & 0xFF;                         // R_A (4b) | G_A (4b)
    dst[1] = ((pA & 0x0F) << 4) | ((pB >> 8) & 0x0F);  // B_A (4b) | R_B (4b)
    dst[2] = pB & 0xFF;                                // G_B (4b) | B_B (4b)
}
#endif

static uint8_t alternateChunk = 0;
#define NESSCREENWIDTH_12BIT (int)(NES_SCREEN_WIDTH * 3 / 2)

#if ROLLING_CHUNKS
inline __attribute__((always_inline)) void osd_blit(bitmap_t *bmp, uint8_t phase) {
    if (!bmp || !frame_buffer) return;

    uint8_t c1 = phase % 4;
    uint8_t c2 = (phase + 1) % 4;

    for (int chunk = 0; chunk < 4; chunk++) {
      if (chunk != c1 && chunk != c2) continue;

      int start_y = chunk * 60;
      int end_y = start_y + 60;

      for (int y = start_y; y < end_y; y++) {
        if (!ppu_dirty_lines[y]) {
            continue; 
        }
        if ((y<OVER_SCAN_BORDER) || (y>NES_SCREEN_HEIGHT-OVER_SCAN_BORDER) ) continue;
        uint8_t *src_row = bmp->line[y];
        if (!src_row) continue;
        #if USE_12BIT
        //uint8_t *dst_ptr = &frame_buffer[y * NESSCREENWIDTH_12BIT];
        //uint8_t *dst_ptr = (uint8_t *)(frame_buffer + (y * NESSCREENWIDTH_12BIT));
        uint8_t *dst_ptr = ((uint8_t *)frame_buffer) + (y * NESSCREENWIDTH_12BIT);
        for (int x = 0; x < 256; x += 2) {
            uint16_t pA = myPalette444[src_row[x]];
            uint16_t pB = myPalette444[src_row[x + 1]];

            pack_2pixels_rgb444(dst_ptr, pA, pB);
            dst_ptr += 3;
        }
        #else
        uint32_t *dst32 = (uint32_t *)(frame_buffer + (y * NES_SCREEN_WIDTH));

        for (int x = 0; x < NES_SCREEN_WIDTH; x += 4) {
            uint32_t p0 = myPalette565_swapped[src_row[x]];// & 0x3F];
            uint32_t p1 = myPalette565_swapped[src_row[x + 1]];// & 0x3F];
            uint32_t p2 = myPalette565_swapped[src_row[x + 2]];// & 0x3F];
            uint32_t p3 = myPalette565_swapped[src_row[x + 3]];// & 0x3F];

            *dst32++ = p0 | (p1 << 16);
            *dst32++ = p2 | (p3 << 16);
        }
        #endif
        ppu_dirty_lines[y] = 0;
      }
  }
}
#else //rolling
//normal mode 
  void osd_blit(bitmap_t *bmp, uint8_t chunk_phase) {
    if (!bmp || !frame_buffer) return;

    for (int chunk = chunk_phase; chunk < 4; chunk += 2) {
      int start_y = 0;//chunk * LINES_PER_CHUNK;
      int end_y = NES_SCREEN_HEIGHT;//start_y + LINES_PER_CHUNK;

   #if BLIT_INTERLACE
       for (int y = start_y + field_parity; y < end_y; y += 2) {
   #else
      for (int y = start_y; y < end_y; y++) {
   #endif
          // Skip line if PPU made no changes to this scanline
          if (!ppu_dirty_lines[y]) {
              continue; 
          }
          if ((y<OVER_SCAN_BORDER) || (y>NES_SCREEN_WIDTH-OVER_SCAN_BORDER) ) continue;
          uint8_t *src_row = bmp->line[y];
          if (!src_row) continue;
          #if USE_12BIT
          uint8_t *dst_ptr = ((uint8_t *)frame_buffer) + (y * NESSCREENWIDTH_12BIT);
          if (dst_ptr == NULL) {
              Serial.printf("NULL DST PTR: y=%d\n", y);
              continue;
          }
          for (int x = 0; x < 256; x += 2) {
              uint16_t pA = myPalette444[src_row[x]];
              uint16_t pB = myPalette444[src_row[x + 1]];

              pack_2pixels_rgb444(dst_ptr, pA, pB);
              dst_ptr += 3;
          }
          #else
          uint32_t *dst32 = (uint32_t *)(frame_buffer + (y * NES_SCREEN_WIDTH));

          for (int x = 0; x < NES_SCREEN_WIDTH; x += 4) {
              uint32_t p0 = myPalette565_swapped[src_row[x]];//     & 0x3F];
              uint32_t p1 = myPalette565_swapped[src_row[x + 1]];// & 0x3F];
              uint32_t p2 = myPalette565_swapped[src_row[x + 2]];// & 0x3F];
              uint32_t p3 = myPalette565_swapped[src_row[x + 3]];// & 0x3F];

              *dst32++ = p0 | (p1 << 16);
              *dst32++ = p2 | (p3 << 16);
          }
          #endif
          ppu_dirty_lines[y] = 0;
      }
    }//chunk
  }
#endif //rolling

#if USE_12BIT
  #define NES_BYTES_PER_LINE 384 // 256 pixels * 1.5 bytes
#else
  #define NES_BYTES_PER_LINE 512 // 256 pixels * 2.0 bytes
#endif

#if PINGPONG_BUFFERS_ENABLED

// Volatile flag to synchronize PPU frame completion with OSD blit
volatile bool frame_ready = false;

extern "C" void osd_mark_frame_ready(void) {
    frame_ready = true;
}

#define NES_CHUNK_SIZE (60 * NES_BYTES_PER_LINE) // 23,040 (12-bit) or 30,720 (16-bit)
#define NUM_DMA_BUFFERS 4
static uint8_t *dma_buf[NUM_DMA_BUFFERS];
static spi_transaction_t trans[4];
static bool trans_in_flight[4] = { false, false, false, false };
static int in_flight_count = 0;
// static uint32_t frame_counter = 0;

extern "C" void osd_init_dma_buffers(void) {
    printf("\n--- DMA Buffer Initialization ---\n");
    printf("Free DMA Heap: %u bytes\n", heap_caps_get_free_size(MALLOC_CAP_DMA));

    for (int i = 0; i < NUM_DMA_BUFFERS; i++) {
        if (dma_buf[i] == NULL) {
            dma_buf[i] = (uint8_t *)heap_caps_calloc(1, NES_CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        }
        
        if (dma_buf[i] == NULL) {
            printf("dma_buf[%d]: ALLOCATION FAILED\n", i);
        } else {
            printf("dma_buf[%d]: Addr=%p | Size=%d bytes\n", i, (void*)dma_buf[i], NES_CHUNK_SIZE);
        }
    }
    printf("----------------------------------\n\n");
}

static inline void lcd_send_cmd(uint8_t cmd) {
    spi_transaction_t t = {};
    t.length = 8;
    t.tx_buffer = &cmd;
    gpio_set_level((gpio_num_t)HW_TFT_DC, 0);
    spi_device_polling_transmit(spi_handle, &t);
}

static inline void lcd_send_data(const void *data, size_t len_bytes) {
    spi_transaction_t t = {};
    t.length = len_bytes * 8;
    t.tx_buffer = data;
    gpio_set_level((gpio_num_t)HW_TFT_DC, 1);
    spi_device_polling_transmit(spi_handle, &t);
}

extern "C" void osd_start_frame(void) {
    if (spi_handle == NULL) return;

    // Drain previous frame's DMA transfers from SPI queue
    for (int i = 0; i < NUM_DMA_BUFFERS; i++) {
        if (trans_in_flight[i]) {
            spi_transaction_t *rtrans;
            spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
            trans_in_flight[i] = false;
        }
    }

    // Reset ST7789 window address
    static const uint8_t caset[4] = { 0, 32, 1, 31 }; // Cols 32..287
    static const uint8_t paset[4] = { 0, 0, 0, 239 }; // Rows 0..239

    lcd_send_cmd(0x2A);
    lcd_send_data(caset, 4);

    lcd_send_cmd(0x2B);
    lcd_send_data(paset, 4);

    lcd_send_cmd(0x2C);

    gpio_set_level((gpio_num_t)HW_TFT_DC, 1);
}


// extern "C" void osd_blit_chunk(int chunk) { //12-bit color bars
//     if (chunk < 0 || chunk > 3) return;

//     uint8_t *dst = dma_buf[chunk];
//     if (!dst) return;

//     // Solid test colors per chunk (RGB444 format):
//     // Chunk 0 = Red, Chunk 1 = Green, Chunk 2 = Blue, Chunk 3 = White
//     uint16_t color;
//     switch (chunk) {
//         case 0: color = 0x0F00; break; // Red
//         case 1: color = 0x00F0; break; // Green
//         case 2: color = 0x000F; break; // Blue
//         default: color = 0x0FFF; break; // White
//     }

//     for (int i = 0; i < NES_CHUNK_SIZE; i += 3) {
//         // Pack 2 identical test pixels into 3 bytes
//         dst[i + 0] = (uint8_t)((color >> 4) & 0xFF);
//         dst[i + 1] = (uint8_t)(((color & 0x0F) << 4) | ((color >> 8) & 0x0F));
//         dst[i + 2] = (uint8_t)(color & 0xFF);
//     }
// }

#if TEST_PATTERN
extern "C" void osd_blit_chunk(int chunk) {//wireframe test
    if (chunk < 0 || chunk >= NUM_DMA_BUFFERS) return;

    uint8_t *dst = dma_buf[chunk];
    if (!dst) return;

    // Clear chunk buffer to solid black
    memset(dst, 0, NES_CHUNK_SIZE);

    int start_y = chunk * 60;
    int end_y = start_y + 60;

    for (int y = start_y; y < end_y; y++) {
        int local_y = y - start_y;
        uint8_t *line_dst = dst + (local_y * NESSCREENWIDTH_12BIT);

        bool is_top_or_bottom_edge = (y == 0 || y == 239);

        for (int x = 0; x < 256; x += 2) {
            uint16_t pA = 0x0000; // Black
            uint16_t pB = 0x0000; // Black

            // Outer border (White 0x0FFF)
            if (is_top_or_bottom_edge) {
                pA = 0x0FFF;
                pB = 0x0FFF;
            } else {
                if (x == 0)   pA = 0x0FFF; // Left border
                if (x == 254) pB = 0x0FFF; // Right border
                
                // Center line (Red 0x0F00) at column 128
                if (x == 128) pA = 0x0F00;
            }

            // Pack 2 pixels into 3 bytes
            *line_dst++ = (uint8_t)((pA >> 4) & 0xFF);
            *line_dst++ = (uint8_t)(((pA & 0x0F) << 4) | ((pB >> 8) & 0x0F));
            *line_dst++ = (uint8_t)(pB & 0xFF);
        }
    }
}
#else
extern "C" void osd_blit_chunk(int chunk) {
  if (chunk < 0 || chunk >= NUM_DMA_BUFFERS) return;

  uint8_t *dst_buf = dma_buf[chunk];
  if (!dst_buf) return;

  bitmap_t *bmp = vid_getbuffer();
  if (!bmp) {
      memset(dst_buf, 0, NES_CHUNK_SIZE);
      return;
  }

  int start_y = chunk * 60;
  int end_y = start_y + 60;

  for (int y = start_y; y < end_y; y++) {
        int local_y = y - start_y; // 0..59 offset inside current chunk

        #if USE_12BIT
        uint8_t *line_dst = dst_buf + (local_y * NESSCREENWIDTH_12BIT);
        #else
        uint16_t *line_dst16 = (uint16_t *)(dst_buf + (local_y * NES_SCREEN_WIDTH * 2));
        #endif

        #if BLIT_INTERLACE
        if ((y & 1) != field_parity) {
            #if USE_12BIT
            memset(line_dst, 0, NES_BYTES_PER_LINE);
            #else
            memset(line_dst16, 0, NES_BYTES_PER_LINE);
            #endif
            ppu_dirty_lines[y] = 0;
            continue;
        }
        #endif

        if ((y < OVER_SCAN_BORDER) || (y >= NES_SCREEN_HEIGHT - OVER_SCAN_BORDER)) {
            #if USE_12BIT
            memset(line_dst, 0, NES_BYTES_PER_LINE);
            #else
            memset(line_dst16, 0, NES_BYTES_PER_LINE);
            #endif
            ppu_dirty_lines[y] = 0;
            continue;
        }

        uint8_t *src_row = bmp->line[y];
        if (!src_row) {
            #if USE_12BIT
            memset(line_dst, 0, NES_BYTES_PER_LINE);
            #else
            memset(line_dst16, 0, NES_BYTES_PER_LINE);
            #endif
            continue;
        }

        #if USE_12BIT
        uint8_t *dst_ptr = line_dst;
        for (int x = 0; x < 256; x += 2) {
            uint16_t pA = myPalette444[src_row[x]];
            uint16_t pB = myPalette444[src_row[x + 1]];

            pack_2pixels_rgb444(dst_ptr, pA, pB);
            dst_ptr += 3;
        }
        #else
        uint32_t *dst32 = (uint32_t *)line_dst16;
        for (int x = 0; x < NES_SCREEN_WIDTH; x += 4) {
            uint32_t p0 = myPalette565_swapped[src_row[x]];
            uint32_t p1 = myPalette565_swapped[src_row[x + 1]];
            uint32_t p2 = myPalette565_swapped[src_row[x + 2]];
            uint32_t p3 = myPalette565_swapped[src_row[x + 3]];

            *dst32++ = p0 | (p1 << 16);
            *dst32++ = p2 | (p3 << 16);
        }
        #endif
        ppu_dirty_lines[y] = 0;
    }
    // Reset flag after last chunk processes
    if (chunk == 3) {
        frame_ready = false;
    }
}
// extern "C" void osd_blit_chunk(int chunk) {//test version
//     if (chunk < 0 || chunk >= NUM_DMA_BUFFERS) return;

//     uint8_t *dst_buf = dma_buf[chunk];
//     if (!dst_buf) return;

//     bitmap_t *bmp = vid_getbuffer();
//     if (!bmp) {
//         memset(dst_buf, 0, NES_CHUNK_SIZE);
//         return;
//     }

//     int start_y = chunk * 60;
//     int end_y = start_y + 60;

//     for (int y = start_y; y < end_y; y++) {
//         int local_y = y - start_y;
//         uint8_t *dst_ptr = dst_buf + (local_y * NESSCREENWIDTH_12BIT);

//         // Overscan border check
//         if ((y < OVER_SCAN_BORDER) || (y >= NES_SCREEN_HEIGHT - OVER_SCAN_BORDER)) {
//             memset(dst_ptr, 0, NESSCREENWIDTH_12BIT);
//             continue;
//         }

//         uint8_t *src_row = bmp->line[y];
//         if (!src_row) {
//             memset(dst_ptr, 0, NESSCREENWIDTH_12BIT);
//             continue;
//         }

//         // Blit all 256 pixels unconditionally
//         for (int x = 0; x < 256; x += 2) {
//             // Mask palette indices strictly to 0..63 (0x3F) to prevent reading random RAM
//             uint16_t pA = myPalette444[src_row[x] & 0x3F];
//             uint16_t pB = myPalette444[src_row[x + 1] & 0x3F];

//             // Pack 2 pixels (24 bits) into 3 bytes
//             *dst_ptr++ = (uint8_t)((pA >> 4) & 0xFF);
//             *dst_ptr++ = (uint8_t)(((pA & 0x0F) << 4) | ((pB >> 8) & 0x0F));
//             *dst_ptr++ = (uint8_t)(pB & 0xFF);
//         }
//     }
// }
#endif

// extern "C" void osd_blit_chunk(int chunk) { //16-bit color bars
//     if (chunk < 0 || chunk >= NUM_DMA_BUFFERS) return;

//     uint8_t *dst = dma_buf[chunk];
//     if (!dst) return;

//     // Native RGB565 values
//     uint16_t raw_color;
//     switch (chunk) {
//         case 0: raw_color = 0xF800; break; // Red
//         case 1: raw_color = 0x07E0; break; // Green
//         case 2: raw_color = 0x001F; break; // Blue
//         default: raw_color = 0xFFFF; break; // White
//     }

//     // Byte-swap for ST7789 Big-Endian SPI (MSB first)
//     uint16_t spi_color = (raw_color >> 8) | (raw_color << 8);

//     uint16_t *dst16 = (uint16_t *)dst;
//     int total_pixels = 60 * 256; // 15,360 pixels per chunk

//     for (int i = 0; i < total_pixels; i++) {
//         dst16[i] = spi_color;
//     }
// }
extern "C" void queue_spi_dma_chunk(int chunk_idx) {
    if (spi_handle == NULL || chunk_idx < 0 || chunk_idx > 3) return;

    uint8_t *buf = dma_buf[chunk_idx];
    if (!buf) return;

    spi_transaction_t *t = &trans[chunk_idx];
    memset(t, 0, sizeof(spi_transaction_t));

    t->flags = 0;
    t->length = NES_CHUNK_SIZE * 8;
    t->tx_buffer = buf;

    //gpio_set_level((gpio_num_t)HW_TFT_DC, 1);

    // esp_err_t ret = spi_device_queue_trans(spi_handle, t, portMAX_DELAY);
    // if (ret == ESP_OK) {
    //     trans_in_flight[chunk_idx] = true;
    // }
    esp_err_t ret = spi_device_queue_trans(spi_handle, t, portMAX_DELAY);
    if (ret != ESP_OK) {
        printf("[FRAME %lu ERR] Queue Trans Failed on Chunk %d: 0x%X\n", 
               frame_count, chunk_idx, ret);
    } else {
        in_flight_count++;
    }

}
#endif

  void osd_getsamples(int16_t *buffer, int count) {
    if (count <= 0 || buffer == NULL) return;

    // Process volume scaling and clamping
    for (int i = 0; i < count; i++) {
      int32_t sample = (buffer[i] * master_volume) >> 7;
      if (sample > 32767) sample = 32767;
      else if (sample < -32768) sample = -32768;
      buffer[i] = (int16_t)sample;
    }

    size_t bytes_written = 0;
    // Blocking write: This turns the I2S hardware DAC into the master clock governor
    i2s_write(I2S_NUM_0, (const char *)buffer, count * sizeof(int16_t), &bytes_written, portMAX_DELAY);

  }


extern "C" void osd_flush_sound() {
  int samples_needed = AUDIO_SAMPLE_RATE / 60;
  if (samples_needed < 1) samples_needed = 1;

  if (emulator_audio_callback) {
    emulator_audio_callback(mono_buffer, samples_needed);
  }

  osd_getsamples(mono_buffer, samples_needed);
}

extern "C" void vid_flush() {
  static unsigned long last_display_update = 0;
  static bool tried_frame_buffer_alloc = false;
  static uint16_t line_buffer[NES_SCREEN_WIDTH];

// Memory allocation check (runs once)
  if (!tried_frame_buffer_alloc && !frame_buffer) {
    tried_frame_buffer_alloc = true;
  
    // Force allocation in internal DMA-capable SRAM instead of external PSRAM
    #if USE12BIT
    frame_buffer = (uint8_t *)heap_caps_malloc(
        (NES_SCREEN_WIDTH * NES_SCREEN_HEIGHT * 3) / 2 * sizeof(uint8_t), 
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA
    );
    #else
    frame_buffer = (uint16_t *)heap_caps_malloc(
        NES_SCREEN_WIDTH * NES_SCREEN_HEIGHT * sizeof(uint16_t), 
        MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA
    );
    #endif

    if (frame_buffer) {
      if (esp_ptr_internal(frame_buffer)) {
        Serial.println("SUCCESS: Framebuffer is in FAST INTERNAL SRAM!");
      } else {
        Serial.println("WARNING: Framebuffer allocated in SLOW PSRAM!");
      }
    }
    if (!frame_buffer) {
      // Fallback to general internal heap
      frame_buffer = (uint16_t *)malloc(NES_SCREEN_WIDTH * NES_SCREEN_HEIGHT * sizeof(uint16_t));
    }

    if (!frame_buffer) {
      low_mem_video_mode = true;
      Serial.println("Low-memory video mode enabled (line-by-line rendering)");
    }
  }
  #if !PINGPONG_BUFFERS_ENABLED
    // Convert current game bitmap to 16-bit pre-swapped frame buffer
    if (frame_buffer) {
      #if ROLLING_CHUNKS
        // #if FIVE_CHUNKS_3ON_2OFF
        //   phase = (phase + 1) % 5;
        // #else
          phase = (phase + 1) % 4;
        //#endif

          osd_blit(game_bitmap,phase);
      #else
        osd_blit(game_bitmap,alternateChunk);
      #endif
    }
  #endif //pingpong buffers

  unsigned long now = micros();
  if (now - last_display_update > 16666) {
    int x_offset = (DISPLAY_WIDTH - NES_SCREEN_WIDTH) / 2 + HW_NES_XOFFSET;
    unsigned long t1 = micros();
    
    if (frame_buffer) {
      // Offset source pointer past the top 8 scanlines (8 * 256 pixels)
      //const uint8_t *src_buffer = ((const uint8_t *)frame_buffer) + (OVER_SCAN_BORDER * NES_BYTES_PER_LINE);
#if USE_12BIT
      const uint8_t *src_buffer = ((const uint8_t *)frame_buffer) + (OVER_SCAN_BORDER * NES_BYTES_PER_LINE);
      #if ROLLING_CHUNKS
      tft.pushImage12bpp(x_offset, OVER_SCAN_BORDER + HW_NES_YOFFSET, NES_SCREEN_WIDTH,NES_SCREEN_HEIGHT - (2 * OVER_SCAN_BORDER), (uint8_t *)src_buffer,true,phase);
      #else
      // Render 224 lines starting 8 pixels down
      tft.pushImage12bpp(x_offset, HW_NES_YOFFSET + OVER_SCAN_BORDER, NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT - (2 * OVER_SCAN_BORDER), (uint8_t *)src_buffer, true, alternateChunk);      
      #endif
#else
      const uint16_t *src_buffer = frame_buffer + (OVER_SCAN_BORDER * NES_SCREEN_WIDTH);
      #if ROLLING_CHUNKS
      tft.pushImage(x_offset, OVER_SCAN_BORDER + HW_NES_YOFFSET, NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT - (2 * OVER_SCAN_BORDER), src_buffer,true,phase);
      #else
      tft.pushImage(x_offset, OVER_SCAN_BORDER + HW_NES_YOFFSET, NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT - (2 * OVER_SCAN_BORDER), src_buffer, true,alternateChunk);
      #endif
#endif

    } else if (low_mem_video_mode && game_bitmap && game_bitmap->line && game_bitmap->line[0]) {
      static bool lowmem_logged = false;
      if (!lowmem_logged) {
        Serial.println("Display mode: low-memory line render (FPS will be lower)");
        lowmem_logged = true;
      }
    }
    alternateChunk ^= 1; // Alternate chunk phase (0 or 1)
    //field_parity ^= 1; //controlled by nes.c

    unsigned long push_t = micros() - t1;
    last_display_update = now;
    
    #if DEBUG
    if (millis() - last_print > 3000) {
      Serial.printf("push=%luus emul_fps=%d\n", push_t, current_fps);
      last_print = millis();
    }
    #endif
  }

  int testReset = nes_get_ingame_gamepad_state();
  if (testReset == IN_GAME_MENU_COMBO ) {
    //Serial.println("Reset!****************************");
    Serial.printf("Reset Combo?: %d\n" ,testReset );
    osd_stopsound();
    vTaskDelay(pdMS_TO_TICKS(50)); // Allow I2S buffer to clear
    esp_restart();                 // System soft-reset
  }
  frame_count++;
  if (millis() - last_fps_update >= 1000) {
    current_fps = frame_count;
    frame_count = 0;
    last_fps_update = millis();
  }
}

extern "C" int vid_init(int width, int height, viddriver_t *osd_driver) {
  if (!game_bitmap) game_bitmap = bmp_create(NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT, 0); 
  frame_buffer = NULL;
  low_mem_video_mode = false;
  video_ready = (game_bitmap && game_bitmap->data);
  Serial.printf("vid_init heap snapshot: heap=%u spiram=%u\n", esp_get_free_heap_size(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  Serial.printf("vid_init: bitmap %p, frame_buffer %p, ready %d, deferred_fb_alloc=1\n", game_bitmap, frame_buffer, video_ready);
  return video_ready ? 0 : -1;
}

extern "C" int osd_rom_open(const char *path) {
  if (rom_stream_file) {
    rom_stream_file.close();
  }

  Serial.printf("[ROM] Streaming open: %s\n", path ? path : "(null)");
  #if USE_SD_MMC
    rom_stream_file = SD_MMC.open(path, FILE_READ);
  #else
    rom_stream_file = SD.open(path, FILE_READ);
  #endif
  if (!rom_stream_file) {
    Serial.println("[ROM] Streaming open failed");
    return -1;
  }
  return 0;
}

extern "C" int osd_rom_read(void *dst, int len) {
  if (!rom_stream_file || !dst || len <= 0) {
    return -1;
  }
  int n = rom_stream_file.read((uint8_t *)dst, len);
  return n;
}

extern "C" void osd_rom_close(void) {
  if (rom_stream_file) {
    rom_stream_file.close();
  }
}

extern "C" void vid_shutdown() {
  video_ready = false;
}

extern "C" int vid_setmode(int width, int height) {
  return 0;
}

extern "C" void vid_setpalette(rgb_t *pal) {
  #if USE_12BIT
    init_palette_444(pal);
  #else
    osd_setpalette(pal);
  #endif
}

extern "C" bitmap_t *vid_getbuffer() {
  if (!game_bitmap) game_bitmap = bmp_create(NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT, 0);
  video_ready = (game_bitmap && game_bitmap->data);
  return game_bitmap;
}

extern "C" void osd_getvideoinfo(vidinfo_t *info) {
  info->default_width = NES_SCREEN_WIDTH;
  info->default_height = NES_SCREEN_HEIGHT;
  info->driver = 0;
}

extern "C" void osd_togglefullscreen(int code) {}

extern "C" char *osd_newextension(char *string, char *ext) {
  return string;
}

extern "C" void osd_fullname(char *fullname, const char *shortname) {
  strcpy(fullname, shortname);
}

extern "C" int osd_main(int argc, char *argv[]) {
  runtime_sound_enabled = false;
  for (int i = 1; i < argc; i++) {
    if (argv[i] && strcmp(argv[i], "-sound") == 0) {
      runtime_sound_enabled = true;
    }
    if (argv[i] && strcmp(argv[i], "-nosound") == 0) {
      runtime_sound_enabled = false;
    }
  }

  char *rom_name = "rom";
  if (argc > 0) rom_name = argv[argc - 1];
  return main_loop(rom_name, system_nes);
}

extern "C" int nofrendo_log_init(void) {
  return 0;
}

extern "C" void nofrendo_log_shutdown(void) {}

extern "C" int nofrendo_log_print(const char *s) {
  if (s) {
    Serial.print(s);
  }
  return 0;
}

extern "C" int nofrendo_log_printf(const char *format, ...) {
  va_list args;
  va_start(args, format);
  int written = Serial.vprintf(format, args);
  va_end(args);
  return written;
}

extern "C" void nofrendo_log_assert(int expr, int line, const char *file, char *msg) {
  if (!expr) {
    Serial.printf("ASSERT FAILED: %s:%d %s\n", file ? file : "?", line, msg ? msg : "");
  }
}
