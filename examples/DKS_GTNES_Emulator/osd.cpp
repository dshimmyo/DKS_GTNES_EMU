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
#include "src/gametank/gametank_gte.h"

extern "C" {
#include "src/nofrendo/noftypes.h"
#include "src/nofrendo/bitmap.h"
#include "osd.h"
#include "src/nofrendo/nofrendo.h"
#include "src/nofrendo/nesinput.h"
#include "src/nofrendo/event.h"
#include "src/nofrendo/nofconfig.h"
}
 
#define AUDIO_GAIN 100  
#define TARGET_FRAME_MICROS 16666   
 
ActiveSystem targetSystem = SYSTEM_NES;
extern volatile bool gt_frame_in_flight;
extern volatile bool mv_frame_in_flight;

volatile bool atari_frame_in_flight = false;
uint16_t atari_shared_palette[256];
static uint8_t *atari_staging_buf = nullptr;

extern volatile bool emergencyRestart;

int master_volume = 100;
static File rom_stream_file;
volatile bool sound_ready = false;

extern TFTDriver tft;
extern "C" int get_gamepad_state();
extern int hw_controller_state;
static unsigned long last_print = 0;

spi_device_handle_t spi_handle = NULL;

// Double-buffered frame memory allocated in heap/PSRAM
extern uint16_t* fb_front = nullptr;
extern uint16_t* fb_back = nullptr;

QueueHandle_t hardwareQueue = NULL;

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

bool isMicrovisionRom(File &f) {
    if (!f || f.isDirectory()) return false;

    const char *name = f.name();
    size_t len = strlen(name);
    bool is_mv  = (len >= 3 && strcasecmp(name + len - 3, ".mv") == 0);
    bool is_bin = (len >= 4 && strcasecmp(name + len - 4, ".bin") == 0);
    if (!is_mv && !is_bin) return false;

    size_t sz = f.size();
    if (sz != 1024 && sz != 2048) return false;

    // For 2048-byte .bin files, exclude 2K Atari 2600 ROMs via 6502 reset vector
    if (is_bin && sz == 2048) {
        uint8_t tail[4];
        f.seek(0x7FC);
        if (f.read(tail, 4) != 4) return false;

        uint16_t reset_vec = (uint16_t)tail[0] | ((uint16_t)tail[1] << 8);
        if ((reset_vec & 0x1000) != 0) {
            uint16_t entry = reset_vec & 0x07FF;
            if (entry <= 0x7FA) {
                uint8_t op[2];
                f.seek(entry);
                if (f.read(op, 2) == 2) {
                    bool is_6502_init = (op[0] == 0x78 && op[1] == 0xD8) || // SEI; CLD
                                        (op[0] == 0xD8 && op[1] == 0x78);   // CLD; SEI
                    if (is_6502_init) {
                        f.seek(0);
                        return false;
                    }
                }
            }
        }
        f.seek(0);
    }

    return true;
}

// extern "C" bool vid_preload_rom(const char *path);
extern "C" int osd_rom_open(const char *path);
extern "C" int osd_rom_read(void *dst, int len);
extern "C" void osd_rom_close(void);
 // Global variables to expose to nesinput.c
extern "C" {
    uint8_t osd_paddle_adc = 128;//2048; // Default center
    uint8_t g_paddle_requested = 0;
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

      if ((name.endsWith(".a26") || name.endsWith(".A26") || name.endsWith(".NES") || name.endsWith(".nes") || name.endsWith(".gtr") || name.endsWith(".bin")) && (!name.startsWith("._"))) {//file-name filter
          strncpy(game_list.names[game_list.count], name.c_str(), 31);
          
          if (name.endsWith(".gtr")) {
            Serial.printf("[MENU] Found GameTank ROM: %s\n", name.c_str());
            game_list.names[game_list.count][31] = '\0';
            game_list.count++;
          }
          else if (isMicrovisionRom(entry))//(name.endsWith(".bin")) 
          {
            Serial.printf("[MENU] Found MicroVision ROM: %s\n", name.c_str());
            game_list.names[game_list.count][31] = '\0';
            game_list.count++;
          } 
          else if (name.endsWith(".a26") || name.endsWith(".A26")){
            Serial.printf("[MENU] Found Atari 2600 ROM: %s\n", name.c_str());
            game_list.names[game_list.count][31] = '\0';
            game_list.count++;
          }
          else if (name.endsWith(".nes") || name.endsWith(".NES")){
            Serial.printf("[MENU] Found NES ROM: %s\n", name.c_str());
            game_list.names[game_list.count][31] = '\0';
            game_list.count++;
          }
        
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
    tft.drawFilledRect(x_offset, y_pos - 5, DISPLAY_WIDTH, 35, bg);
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
    int test = get_gamepad_state();
    int hw = hw_controller_state;//testing 
    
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
        g_paddle_requested = 0;
        return game_list.selected;
      }      
      if (hw & HW_MASK_B) {
        tft.fillScreen(0x0000);  
        delay(300);
        Serial.println("[MENU] Paddle Control Requested");
        g_paddle_requested = 1;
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
    return game_path;
  }
  return "/smb.nes";  // Default fallback
}

// Private module-scoped variables
StreamBufferHandle_t audioStreamBuffer = NULL;
static TaskHandle_t audioTaskHandle = NULL;

// Background I2S DMA worker pinned to Core 0
static void audio_task_core0(void *pvParameters) {
  uint8_t pcmBuffer[2048];
  size_t bytes_written = 0;

  for (;;) {
    if (targetSystem == SYSTEM_GAMETANK) {
      if (gametank::soundcard != nullptr) {
        int sampleCount = sizeof(pcmBuffer) / sizeof(int16_t);
        gametank::soundcard->generateAudioBuffer((int16_t*)pcmBuffer, sampleCount);
        #if GAMETANK_AUDIO
        i2s_write(I2S_NUM_0, pcmBuffer, sizeof(pcmBuffer), &bytes_written, portMAX_DELAY);
        #endif

        // Sleep 4ms so HardwareWorker can finish SPI transfers and IDLE0 resets task_wdt
        vTaskDelay(pdMS_TO_TICKS(4));
      } else {
        vTaskDelay(pdMS_TO_TICKS(10));
      }
    } 

#if !MVEM_PIEZO_SIMULATE
    else if (targetSystem == SYSTEM_MICROVISION) {
        static uint32_t cyclePos = 0;
        int16_t *out = (int16_t *)pcmBuffer;
        const int chunkSamples = 64; // ~2.9 ms per chunk at 22050 Hz

        int hz = mv_piezo_hz;
        int16_t amp = (int16_t)((4000 * master_volume / 2) / 100);
        uint32_t half_rate = AUDIO_SAMPLE_RATE / 2;

        for (int i = 0; i < chunkSamples; i++) {
            int16_t sample = 0;
            if (hz > 0) {
                sample = (cyclePos > half_rate) ? -amp : amp;
                cyclePos = (cyclePos + (uint32_t)hz) % AUDIO_SAMPLE_RATE;
            } else {
                cyclePos = 0;
            }
            out[i] = sample;
        }

        i2s_write(I2S_NUM_0, out, chunkSamples * sizeof(int16_t), &bytes_written, portMAX_DELAY);
    }
#endif

    else {
      // NES Mode: Original StreamBuffer consumer loop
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
}

extern "C" int osd_gametank_init_sound(void) { //bypasses hardware worker task, also used for microvision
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

// Allocate ring buffer and spawn Core 0 consumer task
if (audioStreamBuffer == NULL) {
    audioStreamBuffer = xStreamBufferCreate(AUDIO_BUF_BYTES, 32);
    xTaskCreatePinnedToCore(
      audio_task_core0,
      "AudioCore0",
      4096,
      NULL,
      2, // Below HardwareWorker (pri=3) and above IDLE0 (pri=0)
      &audioTaskHandle,
      0 // Core 0
    );
  }

  Serial.println("I2S audio initialized successfully");

  return 0;
}

extern "C" int osd_init_sound(void) {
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

  // Prime up to 2 frames (~33ms) of silence while keeping the ring <= 50% full
  size_t frame_bytes = (AUDIO_SAMPLE_RATE / 60) * sizeof(int16_t);
  size_t max_prime_bytes = (DMA_BUFFER_COUNT * DMA_BUFFER_LENGTH * sizeof(int16_t)) / 2;
  size_t prime_frames = max_prime_bytes / frame_bytes;
  if (prime_frames > 2) prime_frames = 2;

  if (prime_frames > 0) {
    uint8_t *silence = (uint8_t *)calloc(1, frame_bytes);
    if (silence) {
      size_t written = 0;
      for (size_t i = 0; i < prime_frames; i++) {
        i2s_write(I2S_NUM_0, silence, frame_bytes, &written, portMAX_DELAY);
      }
      free(silence);
    }
  }

  sound_ready = true;
  Serial.println("I2S audio initialized successfully");
  return 0;
}
extern "C" void osd_getsoundinfo(sndinfo_t *info) {
  info->sample_rate = AUDIO_SAMPLE_RATE;
  info->bps = 16;
}

extern "C" void osd_setsound(void (*playfunc)(void *buffer, int length)) {
  emulator_audio_callback =  playfunc;// runtime_sound_enabled ? playfunc : NULL;
}

extern "C" void osd_stopsound(void) {
  // if (!runtime_sound_enabled) return;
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

extern "C" void osd_init_fast_adc() {
    if (adc1_handle != NULL) return;

    adc_oneshot_unit_init_cfg_t init_config = {};
    init_config.unit_id = ADC_UNIT_1;
    init_config.ulp_mode = ADC_ULP_MODE_DISABLE;

    esp_err_t err1 = adc_oneshot_new_unit(&init_config, &adc1_handle);

    adc_oneshot_chan_cfg_t config = {};
    config.atten = ADC_ATTEN_DB_12;
    config.bitwidth = ADC_BITWIDTH_12;

    esp_err_t err2 = adc1_handle ? adc_oneshot_config_channel(adc1_handle, PADDLE_ADC_CHAN, &config) : ESP_ERR_INVALID_STATE;
    Serial.printf("[OSD] ADC init: err1=0x%x err2=0x%x handle=%p\n", err1, err2, adc1_handle);
}

inline uint16_t fast_adc_read_raw() {
    int raw_val = 0;
    // Bypasses Arduino layer locks and pin re-configurations
    adc_oneshot_read(adc1_handle, PADDLE_ADC_CHAN, &raw_val);
    return (uint16_t)raw_val;
}

extern "C" uint8_t read_internal_adc_vaus() { //over-sampled
  if (!adc1_handle) return 128;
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

  #if PADDLE_HYSTERESIS
    // // Apply 1-LSB Hysteresis deadband to eliminate edge jitter
    // static uint16_t last_stable = 0;
    // ***KEEP HYSTERESIS!***
    static uint8_t last_stable = 0;
    uint8_t diff = current_8bit - last_stable;
    // // Only update if movement exceeds 1 LSB step
    if (diff > 1 || diff < -1) {//16
        last_stable = current_8bit;
    }

    return last_stable; //hysteresis
    //return current_8bit;//oversampling
  //return (uint8_t) (fast_adc_read_raw()>>4);//raw
  #else
    return current_8bit;//oversampling
  #endif
}

extern "C" void osd_getinput(void) { //called by nes emulator
//reads cached controller data and manually polls vaus and populates osd_paddle_adc
//seems hacky and confusing
  int hw = hw_controller_state; //gets polled by the hardware_worker_task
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
      if ((osd_paddle_adc - prevPaddle > 1 || osd_paddle_adc - prevPaddle < -1)) {
          printf("[OSD] ADC: %d\n", osd_paddle_adc);
      }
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
  
  // osd_init_fast_adc();

  if (osd_init_sound() != 0) { 
    Serial.println("[OSD] Sound Init FAILED"); 
  }

  //init_hardware_pipeline(); //move to setup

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

#if USE_12BIT

// Packs two 12-bit 0x0RGB palette entries into 3 sequential SPI bytes
static inline void pack_2pixels_rgb444(uint8_t *dst, uint16_t pA, uint16_t pB) {
    dst[0] = (pA >> 4) & 0xFF;                         // R_A (4b) | G_A (4b)
    dst[1] = ((pA & 0x0F) << 4) | ((pB >> 8) & 0x0F);  // B_A (4b) | R_B (4b)
    dst[2] = pB & 0xFF;                                // G_B (4b) | B_B (4b)
}
#endif

#define NESSCREENWIDTH_12BIT (int)(NES_SCREEN_WIDTH * 3 / 2)

//normal mode 
  void osd_blit(bitmap_t *bmp) {
    if (!bmp || !frame_buffer) return;

    for (int chunk = 0; chunk < 4; chunk += 2) {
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

#if USE_12BIT
  #define NES_BYTES_PER_LINE 384 // 256 pixels * 1.5 bytes
#else
  #define NES_BYTES_PER_LINE 512 // 256 pixels * 2.0 bytes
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
#if DEBUG
    uint32_t t0 = micros();
#endif
    // Blocking write: This turns the I2S hardware DAC into the master clock governor
    i2s_write(I2S_NUM_0, (const char *)buffer, count * sizeof(int16_t), &bytes_written, portMAX_DELAY);

#if DEBUG
    uint32_t block_us = micros() - t0;

    static uint32_t last_log = 0;
    static uint32_t min_block = UINT32_MAX;
    if (block_us < min_block) min_block = block_us;
    if (millis() - last_log >= 1000) {
      Serial.printf("[AUDIO] block_us=%lu min_block_us=%lu\n", block_us, min_block);
      min_block = UINT32_MAX;
      last_log = millis();
    }
#endif
  }


extern "C" void osd_flush_sound() {
  int samples_needed = AUDIO_SAMPLE_RATE / 60;
  if (samples_needed < 1) samples_needed = 1;

  if (emulator_audio_callback) {
    emulator_audio_callback(mono_buffer, samples_needed);
  }

  osd_getsamples(mono_buffer, samples_needed);
}

// Called by Nofrendo on Core 1 (Producer)
void vid_flush() {
    if (hardwareQueue == NULL || !frame_buffer) return;

    osd_blit(game_bitmap);

    int x_offset = (DISPLAY_WIDTH - NES_SCREEN_WIDTH) / 2 + HW_NES_XOFFSET;
    FramePayload payload;
    payload.x = x_offset;
    payload.y = HW_NES_YOFFSET + OVER_SCAN_BORDER;
    payload.width = NES_SCREEN_WIDTH;
    payload.height = NES_SCREEN_HEIGHT - (2 * OVER_SCAN_BORDER);

    #if USE_12BIT
    payload.buffer = ((const uint8_t*)frame_buffer) + (OVER_SCAN_BORDER * NES_BYTES_PER_LINE);
    payload.is_12bit = true;
    #else
    payload.buffer = ((const uint16_t*)frame_buffer) + (OVER_SCAN_BORDER * NES_SCREEN_WIDTH);
    payload.is_12bit = false;
    #endif

    xQueueOverwrite(hardwareQueue, &payload);
}

static uint8_t lcd_charge[256] = {0};
static uint16_t mv_lcd_buf[256];

void refreshMicroVisionLCD(int dst_x, int dst_y, int scale) {
    for (int i = 0; i < 256; i++) {
        if (mv_raw[i]) {
            // Fast rise when segment is energized
            int c = lcd_charge[i] + 180;
            lcd_charge[i] = (c > 255) ? 255 : c;
        } else {
            // Smooth exponential fade when segment turns off
            lcd_charge[i] = (lcd_charge[i] * 140) >> 8;//was 210) >> 8;//try 165, 140
        }

        // Map charge (0..255) to brightness scale (256 = 0xBDF7 background, 16 = dark ink)
        uint16_t brightness = 256 - ((lcd_charge[i] * 240) >> 8);
        mv_lcd_buf[i] = scaleRGB565ForDMA(0xBDF7, brightness, i & 15, i >> 4);
    }

    tft.pushImageMicroVisionScaled(dst_x, dst_y, 16, 16, mv_lcd_buf, scale);
}

void osd_atari_vid_flush(const uint8_t *indexed_frame, int width, int height, const uint16_t *palette16)
{
    if (atari_frame_in_flight || !indexed_frame || !palette16 || !hardwareQueue) return;

    // if (!atari_staging_buf) {
    //     atari_staging_buf = (uint8_t *)heap_caps_malloc(160 * 240, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    //     if (!atari_staging_buf) return;
    // }
    if (!atari_staging_buf) {
        atari_staging_buf = (uint8_t *)heap_caps_malloc(160 * 240, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!atari_staging_buf) return;
    }

    int dst_y = 0;
    if (height > 240) {
        int crop_top = (height - 240) / 2;
        indexed_frame += crop_top * width;
        height = 240;
    } else {
        dst_y = (240 - height) / 2;
    }

    memcpy(atari_staging_buf, indexed_frame, width * height);
    memcpy(atari_shared_palette, palette16, sizeof(atari_shared_palette));

    FramePayload payload = {};
    payload.buffer = atari_staging_buf;
    payload.x = 0;
    payload.y = dst_y;
    payload.width = width;
    payload.height = height;

    atari_frame_in_flight = true;
    if (xQueueSend(hardwareQueue, &payload, 0) != pdTRUE) {
        atari_frame_in_flight = false;
    }
}


static bool resetComboHeld = false;
static uint32_t resetComboStartMs = 0;

void hardware_worker_task(void* pvParameters) {
  FramePayload payload;
  uint8_t pcmBuffer[512];
  size_t bytes_written = 0;
  uint32_t disp_frames = 0;

  while (1) {
      // In NES mode, block until a frame arrives.
      // In GameTank mode, poll non-blocking so we can service audio continuously.
      int hw_input = get_gamepad_state();//while emulators are running, this should be the only time this runs
      // use hw_controller_state to get gamepad inputs and it will cross over to the emulation task
      // Block until a frame arrives (wakes immediately on xQueueSend, or every 16 ms to poll input)
          if (xQueueReceive(hardwareQueue, &payload, pdMS_TO_TICKS(16)) == pdTRUE) {
            if (payload.buffer) {
              unsigned long t1 = micros();

              if (targetSystem == SYSTEM_GAMETANK) {
                tft.pushImageGameTank2x(
                    payload.x,
                    payload.y,
                    payload.width,
                    payload.height,
                    (uint16_t*)payload.buffer,
                    true
                );
                gt_frame_in_flight = false;
              } 
              else if (targetSystem == SYSTEM_ATARI2600) {
                tft.pushImageAtari2xIndexed(
                    payload.x,
                    payload.y,
                    payload.width,
                    payload.height,
                    (const uint8_t *)payload.buffer,
                    atari_shared_palette
                );
                atari_frame_in_flight = false;
              }          
              
              else if (targetSystem == SYSTEM_MICROVISION) {
                  static bool logged_first_mv_frame = false;
                  if (!logged_first_mv_frame) {
                      Serial.printf("[OSD] Drawing MV frame: %dx%d at (%d,%d)\n",
                                    payload.width, payload.height, payload.x, payload.y);
                      logged_first_mv_frame = true;
                  }
#if BLOCK_BUSTER_240
                  // tft.pushImageMicroVisionScaled(
                  //     72,//(320-176)>>1,//(320 - (16*11))>>1,//payload.x,
                  //     32,//(240-176)>>1,//,payload.y,
                  //     payload.width,
                  //     payload.height,
                  //     (const uint16_t *)payload.buffer,
                  //     11
                  // );
                  refreshMicroVisionLCD(72,32,11);
#else
                  tft.pushImageMicroVisionScaled(
                      payload.x,
                      payload.y,
                      payload.width,
                      payload.height,
                      (const uint16_t *)payload.buffer
                  );
                  refreshMicroVisionLCD(payload.x,payload.y,11);

#endif
                  mv_frame_in_flight = false;
              }
              else if (payload.is_12bit) {
                tft.pushImage12bpp(
                    payload.x,
                    payload.y,
                    payload.width,
                    payload.height,
                    (uint8_t*)payload.buffer,
                    true
                );
              } else {
                tft.pushImage(
                    payload.x,
                    payload.y,
                    payload.width,
                    payload.height,
                    (const uint16_t*)payload.buffer,
                    true
                );
              }

              unsigned long push_t = micros() - t1;
              disp_frames++;

              #if DEBUG
              unsigned long elapsed_ms = millis() - last_print;
              if (elapsed_ms > 3000) {
                  uint32_t disp_fps = (disp_frames * 1000) / elapsed_ms;
                  Serial.printf("push=%luus emul_fps=%d disp_fps=%lu\n", push_t, current_fps, disp_fps);
                  disp_frames = 0;
                  last_print = millis();
              }
              #endif
          }
        }

        if (hw_controller_state == IN_GAME_MENU_COMBO) {
          if (!resetComboHeld) {
            resetComboHeld = true;
            resetComboStartMs = millis();
          } else if (millis() - resetComboStartMs >= 1000) {
            Serial.printf("Reset Combo?: %d\n", hw_controller_state);
            emergencyRestart=true;
            osd_stopsound();
            tft.fillScreen(TFT_BLACK);
            vTaskDelay(pdMS_TO_TICKS(50)); // Allow I2S buffer to clear
            esp_restart();                 // System soft-reset
          }
        } else {
          resetComboHeld = false;
        }

  }
}

extern "C" void init_hardware_pipeline() {
    // osd_init_fast_adc();
    if (hardwareQueue == NULL) {
        hardwareQueue = xQueueCreate(1, sizeof(FramePayload));
    }

    static TaskHandle_t hardwareTaskHandle = NULL;
    if (hardwareTaskHandle == NULL) {
        xTaskCreatePinnedToCore(
            hardware_worker_task,
            "HardwareWorker",
            6144, // 6KB stack to accommodate pcmBuffer[512] + ACP/SPI call frames
            NULL,
            3,
            &hardwareTaskHandle,
            0 // Core 0
        );
    }
}


extern "C" int vid_init(int width, int height, viddriver_t *osd_driver) {
  if (!game_bitmap) game_bitmap = bmp_create(NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT, 0);

  if (!frame_buffer) {
    #if USE_12BIT
    frame_buffer = (uint16_t *)heap_caps_malloc(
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
    } else {
      frame_buffer = (uint16_t *)malloc(NES_SCREEN_WIDTH * NES_SCREEN_HEIGHT * sizeof(uint16_t));
    }
  }

  low_mem_video_mode = (frame_buffer == NULL);
  video_ready = (game_bitmap && game_bitmap->data);
  Serial.printf("vid_init heap snapshot: heap=%u spiram=%u\n", esp_get_free_heap_size(), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  Serial.printf("vid_init: bitmap %p, frame_buffer %p, ready %d\n", game_bitmap, frame_buffer, video_ready);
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
  // runtime_sound_enabled = false;
  // for (int i = 1; i < argc; i++) {
  //   if (argv[i] && strcmp(argv[i], "-sound") == 0) {
  //     runtime_sound_enabled = true;
  //   }
  //   if (argv[i] && strcmp(argv[i], "-nosound") == 0) {
  //     runtime_sound_enabled = false;
  //   }
  // }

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
