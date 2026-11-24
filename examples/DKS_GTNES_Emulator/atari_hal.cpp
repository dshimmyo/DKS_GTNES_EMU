 
#include "atari_hal.h"
#include <Arduino.h>
#include <SD.h>

#include "src/stella/emucore/Console.h"
#include "src/stella/emucore/Cart.h"
#include "src/stella/emucore/Props.h"
#include "src/stella/emucore/MD5.h"
#include "src/stella/emucore/Sound.h"
#include "src/stella/emucore/TIA.h"
#include "src/stella/emucore/Switches.h"
#include "src/stella/emucore/PropsSet.h"
#include "src/stella/emucore/Paddles.h"
#include "src/stella/emucore/Version.h"
#include "src/stella/emucore/Stubs.h"
#include "hw_config.h"
#include "osd.h"
#include "tft_driver.h"

// --- Host globals from your main sketch ---
extern StreamBufferHandle_t audioStreamBuffer;
extern volatile int master_volume;
extern const char *rom_file;
extern volatile bool emergencyRestart;
extern "C" int hw_controller_state;
extern "C" uint8_t read_internal_adc_vaus();
extern "C" TFTDriver tft;
extern volatile bool atari_frame_in_flight;
extern uint16_t atari_shared_palette[256];
// static uint8_t *atariFrameBuf = nullptr; // Allocated 160 * 240 bytes in PSRAM
extern QueueHandle_t hardwareQueue;
extern volatile uint32_t g_tia_render_cycles;

extern "C" {
void*   rfopen(const char *path, const char *mode) { (void)path; (void)mode; return nullptr; }
int     rfclose(void *stream) { (void)stream; return 0; }
int64_t rfseek(void *stream, int64_t offset, int origin) { (void)stream; (void)offset; (void)origin; return -1; }
int64_t rfread(void *stream, void *s, uint64_t len) { (void)stream; (void)s; (void)len; return 0; }
}

// Replace or implement this wrapper to push a 320-pixel-wide byte-swapped RGB565
// buffer of `height` lines centered vertically at y = (240 - height) / 2.
extern void pushAtariFrameToDisplay(const uint16_t *rgb565_320w, int height);

// --- Core Stella objects ---
static Console   *console   = nullptr;
static Cartridge *cartridge = nullptr;
static Settings  *settings  = nullptr;
static OSystem  *osystem     = nullptr;

static Controller::Type left_controller_type  = Controller::Joystick;
static Controller::Type right_controller_type = Controller::Joystick;
static bool swap_paddles = false;

// Cached 256-entry byte-swapped RGB565 palette for SPI DMA
static const uint32_t *currentPalette32 = nullptr;
static uint16_t currentPalette16[256]   = {0};

// One 320-pixel-wide output framebuffer (320 * 256 * 2 = 160 KB; allocated in PSRAM/heap)
#define ATARI_MAX_LINES 256
//static uint16_t *rgb565Frame = nullptr;

// TIA audio runs at 31,400 Hz stereo; buffers hold 1 frame (~524-688 stereo pairs)
#define TIA_SAMPLE_RATE 31400u
#define MAX_TIA_SAMPLES 1024
static int16_t tiaStereoBuf[MAX_TIA_SAMPLES * 2];
static int16_t monoOutBuf[MAX_TIA_SAMPLES];

// One-pole ~20 Hz DC-blocking filter state (removes TIA unipolar volume thump)
#define DC_BLOCK_R 65274 // 0.996 in Q16
static int32_t dc_block_x_prev = 0;
static int32_t dc_block_y_prev = 0;
//#define CHECK_LOCK(tag) ::Serial.printf("[LOCK %s] *0x3fccef94 = 0x%08lx\n", tag, *(volatile uint32_t *)0x3fccef94)

static void dc_block_reset()
{
    dc_block_x_prev = 0;
    dc_block_y_prev = 0;
}

static void convert_palette_swapped(const uint32_t *palette32, uint16_t *palette16)
{
    for (int i = 0; i < 256; i++) {
        uint32_t c32 = palette32[i];
        uint16_t c16 = ((c32 & 0xF80000) >> 8) |
                       ((c32 & 0x00FC00) >> 5) |
                       ((c32 & 0x0000F8) >> 3);
        palette16[i] = (c16 >> 8) | (c16 << 8); // Byte-swapped for ESP32 SPI DMA
    }
}

static void init_controllers()
{
    osd_init_fast_adc();

    left_controller_type  = console->controller(Controller::Left).type();
    right_controller_type = console->controller(Controller::Right).type();
    swap_paddles = (console->properties().get(Controller_SwapPaddles) == "YES");

    if (left_controller_type == Controller::Paddles ||
        right_controller_type == Controller::Paddles) {
        Paddles::setDigitalSensitivity(50);
    }
}

static void update_input()
{
    Event &ev = osystem->eventHandler().event();

    int hw_buttons = hw_controller_state;
    uint8_t raw8bitPaddle = ::read_internal_adc_vaus();//poll early? try to avoid picking up noise on the adc

    bool btn_up     = hw_buttons & NES_UP;
    bool btn_down   = hw_buttons & NES_DOWN;
    bool btn_left   = hw_buttons & NES_LEFT;
    bool btn_right  = hw_buttons & NES_RIGHT;
    bool btn_fire   = hw_buttons & (NES_A | NES_B);
    bool btn_select = hw_buttons & NES_SELECT; // SELECT -> 2600 Game Select
    bool btn_reset  = hw_buttons & NES_START;  // START  -> 2600 Game Reset
    //int  paddle_adc = ((int) raw8bitPaddle) << 4;//-1;    // Set to 0..4095 when analog paddle is active, or -1 if unused
    int  paddle_adc = (int)raw8bitPaddle;       // 0..255 when analog paddle is active, or -1 if unused

    // Console switches
    ev.set(Event::ConsoleSelect, btn_select ? 1 : 0);
    ev.set(Event::ConsoleReset,  btn_reset  ? 1 : 0);

    if (left_controller_type == Controller::Paddles) {
        ev.set(swap_paddles ? Event::PaddleOneFire : Event::PaddleZeroFire, btn_fire ? 1 : 0);

        if (paddle_adc >= 0) {
            // Direct absolute Stelladaptor axis (-32767..32767) when analog pot is read
            int32_t sa_val = ((int32_t)paddle_adc * 65534L) / 255L - 32767L;
            if (sa_val >  32767) sa_val =  32767;
            if (sa_val < -32767) sa_val = -32767;
            ev.set(swap_paddles ? Event::SALeftAxis1Value : Event::SALeftAxis0Value, sa_val);
        } else {
            // Digital D-pad fallback when no analog paddle is active
            ev.set(swap_paddles ? Event::PaddleOneDecrease : Event::PaddleZeroDecrease, btn_left  ? 1 : 0);
            ev.set(swap_paddles ? Event::PaddleOneIncrease : Event::PaddleZeroIncrease, btn_right ? 1 : 0);
        }
    } else {
        // Standard Atari 2600 Joystick (Left Port)
        ev.set(Event::JoystickZeroUp,    btn_up    ? 1 : 0);
        ev.set(Event::JoystickZeroDown,  btn_down  ? 1 : 0);
        ev.set(Event::JoystickZeroLeft,  btn_left  ? 1 : 0);
        ev.set(Event::JoystickZeroRight, btn_right ? 1 : 0);
        ev.set(Event::JoystickZeroFire,  btn_fire  ? 1 : 0);
    }

    console->controller(Controller::Left).update();
    console->controller(Controller::Right).update();
    console->switches().update();
}

void pushAtariFrameToDisplay(const uint16_t *frame, int height)
{
    if (!frame || height <= 0) return;

    const int screen_w = 320;
    const int screen_h = 240;
    int dst_y = 0;

    if (height > screen_h) {
        // Crop top/bottom equally if a PAL ROM outputs > 240 lines
        int crop_top = (height - screen_h) / 2;
        frame += crop_top * screen_w;
        height = screen_h;
    } else {
        // Center 210-line NTSC vertically (dst_y = 15)
        dst_y = (screen_h - height) / 2;
    }

    // Replace with the exact DMA push call your NES/GameTank core uses for pre-swapped RGB565
    tft.pushImage(0, dst_y, screen_w, height, frame);
}

// static void render_video_2x()
// {
//     if (atari_frame_in_flight || !atariFrameBuf) return;
//     // static bool logged_first_send = false;
//     // BaseType_t sent = xQueueSend(hardwareQueue, &payload, 0);
//     // if (!logged_first_send) {
//     //     Serial.printf("[ATARI] 6. First frame queued: sent=%d w=%d h=%d y=%d\n",
//     //                 (int)sent, payload.width, payload.height, payload.y);
//     //     logged_first_send = true;
//     // }
//     // if (sent != pdTRUE) {
//     //     atari_frame_in_flight = false;
//     // }

//     TIA &tia = console->tia();
//     const int width = tia.width(); // 160
//     int height = tia.height();     // 210 (NTSC) or 256 (PAL)

//     const uint32_t *palette32 = console->getPalette(0);
//     if (palette32 != currentPalette32) {
//         currentPalette32 = palette32;
//         convert_palette_swapped(palette32, atari_shared_palette);
//     }

//     const uint8_t *src = tia.currentFrameBuffer();
//     int dst_y = 0;

//     if (height > 240) {
//         int crop_top = (height - 240) / 2;
//         src += crop_top * width;
//         height = 240;
//     } else {
//         dst_y = (240 - height) / 2; // 15 for 210-line NTSC
//     }

//     memcpy(atariFrameBuf, src, width * height);

//     FramePayload payload = {};
//     payload.buffer = atariFrameBuf;
//     payload.x = 0;
//     payload.y = dst_y;
//     payload.width = width;
//     payload.height = height;

//     atari_frame_in_flight = true;
//     if (xQueueSend(hardwareQueue, &payload, 0) != pdTRUE) {
//         atari_frame_in_flight = false;
//     }
// }

static void render_video_2x()
{
    TIA &tia = console->tia();
    const uint32_t *palette32 = console->getPalette(0);
    if (palette32 != currentPalette32) {
        currentPalette32 = palette32;
        convert_palette_swapped(palette32, currentPalette16);
    }

    ::osd_atari_vid_flush(tia.currentFrameBuffer(), tia.width(), tia.height(), currentPalette16);
}

static void process_audio_frame()
{
    if (!audioStreamBuffer) return;
    uint32_t fps_num = console->getFramerateNum();
    uint32_t fps_den = console->getFramerateDen();
    if (fps_num == 0) fps_num = 1498u; // NTSC default (59.92 Hz)
    if (fps_den == 0) fps_den = 25u;

    uint32_t tia_samples = (TIA_SAMPLE_RATE * fps_den) / fps_num;
    if (tia_samples > MAX_TIA_SAMPLES) tia_samples = MAX_TIA_SAMPLES;

    // Generate 31,400 Hz interleaved stereo PCM from TIA
    osystem->sound().processFragment(tiaStereoBuf, tia_samples);

    // Resample 31,400 Hz stereo -> AUDIO_SAMPLE_RATE mono, apply DC-block + master_volume
    uint32_t out_samples = ((uint32_t)AUDIO_SAMPLE_RATE * fps_den) / fps_num;
    if (out_samples > MAX_TIA_SAMPLES) out_samples = MAX_TIA_SAMPLES;
    if (out_samples == 0) return;

    int32_t x_prev = dc_block_x_prev;
    int32_t y_prev = dc_block_y_prev;
    const int32_t vol = master_volume;

    for (uint32_t i = 0; i < out_samples; i++) {
        uint32_t src_idx = (i * tia_samples) / out_samples;
        int32_t mono = ((int32_t)tiaStereoBuf[src_idx * 2] +
                        (int32_t)tiaStereoBuf[src_idx * 2 + 1]) >> 1;

        int32_t y = (int32_t)(mono - x_prev + (((int64_t)DC_BLOCK_R * y_prev) >> 16));
        x_prev = mono;
        y_prev = y;

        y = (y * vol) / 100;
        if (y >  32767) y =  32767;
        if (y < -32768) y = -32768;
        monoOutBuf[i] = (int16_t)y;
    }

    dc_block_x_prev = x_prev;
    dc_block_y_prev = y_prev;

    // Paces Core 1 to ~60 FPS via audioStreamBuffer backpressure
    xStreamBufferSend(audioStreamBuffer, monoOutBuf, out_samples * sizeof(int16_t), portMAX_DELAY);
}

static void cleanup_atari()
{
    if (console) {
        delete console;
        console   = nullptr;
        cartridge = nullptr;
    } else if (cartridge) {
        delete cartridge;
        cartridge = nullptr;
    }
    if (settings) {
        delete settings;
        settings = nullptr;
    }
    // if (rgb565Frame) {
    //     free(rgb565Frame);
    //     rgb565Frame = nullptr;
    // }
    currentPalette32 = nullptr;
}

namespace atari2600 {

AtariConsole atari_console;

void atari2600_main()
{
    //CHECK_LOCK("1_entry");
    ::Serial.printf("[ATARI] 1. Loading %s\n", atari_console.filename);
    if (!atari_console.filename || atari_console.filename[0] == '\0') {
        Serial.println("[ATARI] No ROM filename set");
        emergencyRestart = true;
        return;
    }

    File f = SD.open(atari_console.filename, FILE_READ);
    if (!f) {
        ::Serial.printf("[ATARI] Failed to open %s\n", atari_console.filename);
        emergencyRestart = true;
        return;
    }

    size_t rom_size = f.size();
    uint8_t *rom_data = (uint8_t *)heap_caps_malloc(rom_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rom_data || f.read(rom_data, rom_size) != rom_size) {
        f.close();
        if (rom_data) heap_caps_free(rom_data);
        ::Serial.println("[ATARI] Failed to read ROM into PSRAM");
        emergencyRestart = true;
        return;
    }
    f.close();
    //CHECK_LOCK("2_sd_read");
    // if (!rgb565Frame) {
    //     rgb565Frame = (uint16_t *)heap_caps_malloc(
    //         320 * ATARI_MAX_LINES * sizeof(uint16_t),
    //         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    //     );
    // }
    // if (!atariFrameBuf) {
    //     atariFrameBuf = (uint8_t *)heap_caps_malloc(160 * 240, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // }
    // ::Serial.printf("[ATARI] 2. atariFrameBuf=%p\n", atariFrameBuf);
    
    osystem = new OSystem();
    settings = new Settings(osystem);
    settings->setValue("romloadcount", false);
    settings->setValue("palette", "standard");

    std::string cartMD5 = MD5(rom_data, (uint32_t)rom_size);
    Properties props;
    osystem->propSet().getMD5(cartMD5, props);

    std::string cartPath = atari_console.filename;
    std::string cartType = props.get(Cartridge_Type);
    std::string cartId   = "";

    cartridge = Cartridge::create(rom_data, (uint32_t)rom_size, cartMD5,
                                  cartType, cartId, *osystem, *settings, cartPath);
    heap_caps_free(rom_data);

    if (!cartridge) {
        ::Serial.println("[ATARI] Cartridge::create failed");
        cleanup_atari();
        emergencyRestart = true;
        return;
    }
    //CHECK_LOCK("3_cart_create");
    ::Serial.printf("[ATARI] 3. cartridge=%p\n", cartridge);

    console = new Console(osystem, cartridge, props);
    cartridge = nullptr; // Owned and deleted by Console::~Console()
    osystem->myConsole = console;
    //CHECK_LOCK("4_console_new");
    ::Serial.println("[ATARI] 4. Console constructed");

    if (osd_gametank_init_sound() != 0) Serial.println("[OSD] Sound Init FAILED");
    //CHECK_LOCK("5_i2s_init");
    ::tft.gametank_set_16bit_mode();
    ::tft.init_gametank_dma_buffers();
    //CHECK_LOCK("6_tft_dma");
    ::Serial.printf("[ATARI] free DMA SRAM after TFT init: %u bytes\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));

    console->initializeVideo();
    console->initializeAudio();
    //CHECK_LOCK("7_vid_aud_init");
    // ::tft.gametank_set_16bit_mode();
    // ::tft.init_gametank_dma_buffers();
    // console->initializeVideo();
    // console->initializeAudio();
    // if (osd_gametank_init_sound() != 0) Serial.println("[OSD] Sound Init FAILED"); 

    dc_block_reset();
    heap_caps_check_integrity_all(true);
    init_controllers();
    //CHECK_LOCK("8_ctrl_init");
    ::Serial.printf("[ATARI] Running %s (%dx%d)\n",
                  atari_console.filename, console->tia().width(), console->tia().height());
    ::Serial.printf("[ATARI] 5. Init done, entering loop (%dx%d)\n",
                  console->tia().width(), console->tia().height());

    uint32_t frame_count = 0;
    uint32_t acc_tia = 0, acc_vid = 0, acc_aud = 0;

    while (!emergencyRestart) {
        update_input();

        uint32_t t0 = micros();
        console->tia().update();
        uint32_t t1 = micros();
        render_video_2x();
        uint32_t t2 = micros();
        process_audio_frame();
        uint32_t t3 = micros();

        acc_tia += (t1 - t0);
        acc_vid += (t2 - t1);
        acc_aud += (t3 - t2);

        if (++frame_count >= 60) {
            uint32_t tia_us    = acc_tia / 60u;
            uint32_t render_us = (g_tia_render_cycles / 240u) / 60u;
            uint32_t cpu_us    = (tia_us > render_us) ? (tia_us - render_us) : 0;

            ::Serial.printf("[ATARI] us/frame: TIA=%lu (CPU=%lu RENDER=%lu) VID=%lu AUD=%lu\n",
                            tia_us, cpu_us, render_us, acc_vid / 60u, acc_aud / 60u);

            frame_count = 0;
            acc_tia = acc_vid = acc_aud = 0;
            g_tia_render_cycles = 0;
        }
    }

    cleanup_atari();
}

} // namespace atari2600