// Select ESP32S3 Dev Module in the Tools menu.
// Enable OPI PSRAM (critical for your N16R8 board memory mapping).
// Set USB CDC On Boot to Enabled so you get serial output for debugging.
// use usb otg port, usb cdc on boot enabled, usb mode hardware cdc and jtag, upload mode uart0
#include <Arduino.h>
#include <SPI.h>
#include "hw_config.h"

#if USE_SD_MMC
#include "SD_MMC.h"
#else
#include "SD.h"
#endif

#include <FS.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include "tft_driver.h"
#include "osd.h"
#include "gametank_gte.h"
#include "mvem_main.h"
#include "Block_Buster.h"

// Stringification helper macros
#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

TFTDriver tft;
static bool emergencyRestart = false;

extern void setup_controller();
extern "C" int nofrendo_main(int argc, char* argv[]);
// extern "C" bool vid_preload_rom(const char* path);
extern "C" int show_menu();
extern "C" const char* get_selected_game();
const char* rom_file = "";

void emulator_task(void *pvParameters) {
  ActiveSystem system = *static_cast<ActiveSystem*>(pvParameters);
  // Initialize specific hardware/buffers based on active system
    if (system == SYSTEM_NES) {
        // NES initialization
        char *argv[] = {
        (char*)"nes",
        (char*)"-sound",
        (char*)"-volume", (char*)STR(AUDIO_VOLUME),
        (char*)"-sample", (char*)STR(AUDIO_SAMPLE_RATE),
        (char*)rom_file
      };
      nofrendo_main(7, argv);//nofrendo loop
    } else if (system == SYSTEM_GAMETANK) {
      gametank::gametank_main();
    } else if (system == SYSTEM_MICROVISION) {
      microvision::microvision_main();
    }
  // If nofrendo_main ever exits, clean up the FreeRTOS task
  emergencyRestart = true;
  vTaskDelete(NULL);
}


void setup() {
  Serial.begin(115200);
  // Force backlight/power OFF immediately
  pinMode(TFT_BLK_PIN, OUTPUT);
  digitalWrite(TFT_BLK_PIN, HIGH);
  delay(100); 
  Serial.println("\n\n====================================");
  Serial.println("Starting DKS Emulator Setup");
  Serial.println("====================================\n");
 
  setup_controller();
  Serial.println("[1/4] Controller initialized.");
 
  Serial.println("[2/4] Mounting SD card...");
 
#if !USE_SD_MMC
  Serial.println("[2/4] Mounting SD card via SPI...");

  static SPIClass spiHS(SPI2_HOST);

  // Force CS pin HIGH so card stays deselected during clock init
  pinMode(SD_CS, OUTPUT);
  digitalWrite(SD_CS, HIGH);

  // Pass -1 for CS so SD.h has exclusive software control of GPIO 42
  spiHS.begin(SD_SCK, SD_MISO, SD_MOSI, -1);

  // Send 80 dummy clocks (10 bytes of 0xFF) to shift card into SPI mode
  spiHS.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  for (uint8_t i = 0; i < 10; i++) {
    spiHS.transfer(0xFF);
  }
  spiHS.endTransaction();

  // Mount SPI at 4 MHz for breadboard signal integrity
  if (!SD.begin(SD_CS, spiHS, 4000000)) {
    Serial.println("     SD Mount failed - ROM won't be accessible");
  } else {
    Serial.println("     ✓ SD Card mounted via SPI"); 
    File root = SD.open("/");
    if (root) {
      Serial.println("     Files on SD:");
      File file = root.openNextFile();
      while (file && file.name()[0] != 0) {
        String name = file.name();
        if (!file.isDirectory() && !name.startsWith(".")) Serial.printf("       - %s (%d bytes)\n", file.name(), file.size());
        file = root.openNextFile();
      }
      root.close();
    }
  }
#else
  Serial.println("[2/4] Mounting SD card via SDMMC (1-bit mode)...");

  SD_MMC.setPins(SD_SCK, SD_MOSI, SD_MISO);

  if (!SD_MMC.begin("/sdcard", true)) {
    Serial.println("     SD Mount failed - ROM won't be accessible");
  } else {
    Serial.println("     ✓ SD Card mounted via SDMMC!");
    File root = SD_MMC.open("/");
    if (root) {
      Serial.println("     Files on SD:");
      File file = root.openNextFile();
      while (file && file.name()[0] != 0) {
        String name = file.name();
        if (!file.isDirectory() && !name.startsWith(".")) Serial.printf("       - %s (%d bytes)\n", file.name(), file.size());
        file = root.openNextFile();
      }
      root.close();
    }
  }
#endif

  delay(200);
 
  Serial.println("[3/4] Initializing TFT display...");
  delay(100);

  tft.init();
  delay(100);
  tft.fillScreen(tft.color565(0, 0, 0));
  delay(100);
  Serial.printf("     ✓ TFT ready: %dx%d\n", DISPLAY_WIDTH, DISPLAY_HEIGHT);

  Serial.println("[4/4] ROM Loading Configuration");
 
  delay(100);
  Serial.printf("     Free heap: %u bytes\n", esp_get_free_heap_size());
  Serial.printf("     Free SPIRAM: %u bytes\n", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  Serial.printf("     Total SPIRAM: %u bytes\n", heap_caps_get_total_size(MALLOC_CAP_SPIRAM));

  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0) {
    Serial.println("     WARNING: PSRAM not initialized.");
    Serial.println("     Set correct board/PSRAM mode in Arduino IDE (Tools menu).");
  }
 
  Serial.println("\n====================================");
  Serial.println("Setup complete - Showing menu");
  Serial.println("====================================\n");
  delay(100);
  Serial.flush();
  int selected = show_menu();
  if (selected < 0) {
    Serial.println("No game selected!");
    return;
  }

  rom_file = get_selected_game();

  if (((String) rom_file).endsWith(".gtr")) {
    Serial.println("GameTank Game Selected!");
    gametank::gametank_console.filename = rom_file;
    gametank::gametank_console.nextfilename = rom_file;
    gametank::gametank_console.nexttype = gametank::GTE_SYSTEM_GAMETANK;
    targetSystem = SYSTEM_GAMETANK;
  } else if (((String) rom_file).endsWith(".bin")) {
    Serial.println("MicroVision Game Selected!");
    microvision::microvision_console.filename = rom_file;
    microvision::microvision_console.nextfilename = rom_file;
    microvision::microvision_console.nexttype = microvision::MVEM_SYSTEM_MICROVISION;
    targetSystem = SYSTEM_MICROVISION;
  }
  else
  {
    targetSystem = SYSTEM_NES;
  }

  init_hardware_pipeline();
  // if (targetSystem == SYSTEM_MICROVISION){
  //     String name = rom_file;

  //   if (name.equals("Block_Buster.bin")){
  //     //display the overlay now or pass the array through the struct
  //     //const uint16_t Block_Buster[76800] PROGMEM = {
      
  //     // #define BLOCK_BUSTER_WIDTH 320
  //     // #define BLOCK_BUSTER_HEIGHT 240

  //     // Example usage:
  //     // tft.drawRGBBitmap(x, y, Block_Buster, BLOCK_BUSTER_WIDTH, BLOCK_BUSTER_HEIGHT);
  //     static uint16_t line[320];
  //     for (int y = 0; y < 240; y++) {
  //       int row = y * 320;
  //       for (int x = 0; x < 320; x++) {
  //         uint16_t c = pgm_read_word(&Block_Buster[row + x]);
  //         //c = swap_rb_565(c);
  //         line[x] = scale_color_565(c, 1);
  //       }
  //       tft.pushImageBarebones(x_offset, y, 320, 1, line, true);
  //     }
  // }

  Serial.printf("Starting game: %s\n", rom_file);

  xTaskCreatePinnedToCore(
    emulator_task,     // Function wrapper
    "EmulatorTask",    // Task name
    16384,             // Stack size (16KB)
    &targetSystem,     // Task parameters
    5,                 // Priority (higher than standard Arduino loopTask priority 1)
    NULL,              // Task handle
    1                  // Core 1 (app core)
  );

  TaskStatus_t tasks[20];
  UBaseType_t count = uxTaskGetSystemState(tasks, 20, NULL);
  for (UBaseType_t i = 0; i < count; i++) {
      Serial.printf("Task: %s pri=%d core=%d state=%d\n",
                    tasks[i].pcTaskName, tasks[i].uxCurrentPriority,
                    tasks[i].xCoreID, tasks[i].eCurrentState);
  }

}

void loop() { 
  //delay(1000);
  // Leave loop empty so Core 0 handles system background tasks
    static bool printed = false;
    if (!printed) {
        Serial.println("loop() is running on core " + String(xPortGetCoreID()));
        printed = true;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (emergencyRestart){
      esp_restart();                 // System soft-reset
    }
}
