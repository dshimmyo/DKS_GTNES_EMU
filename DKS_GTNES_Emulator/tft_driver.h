#ifndef TFT_DRIVER_H
#define TFT_DRIVER_H

#include <Arduino.h>
#include <SPI.h>
#include "hw_config.h"
#include <esp32-hal-spi.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "soc/gpio_struct.h"

#define TFT_SWRESET   0x01
#define TFT_SLPOUT    0x11
#define TFT_COLMOD    0x3A
#define TFT_MADCTL    0x36
#define TFT_CASET     0x2A
#define TFT_RASET     0x2B
#define TFT_RAMWR     0x2C
#define TFT_DISPON    0x29
#define TFT_DISPOFF   0x28
#define TFT_INVON     0x21
#define TFT_INVOFF    0x20
 
#define DISPLAY_WIDTH  HW_TFT_DISPLAY_WIDTH //320//280
#define DISPLAY_HEIGHT HW_TFT_DISPLAY_HEIGHT //240
 
#define ST7789_COL_OFFSET 0//20
 
#define TFT_BLACK   0x0000
#define TFT_WHITE   0xFFFF
#define TFT_RED     0xF800
#define TFT_GREEN   0x07E0
#define TFT_BLUE    0x001F

#define CS_LOW()  WRITE_PERI_REG(GPIO_OUT_W1TC_REG, (1UL << TFT_CS))
#define CS_HIGH() WRITE_PERI_REG(GPIO_OUT_W1TS_REG, (1UL << TFT_CS))
#define DC_LOW()  WRITE_PERI_REG(GPIO_OUT_W1TC_REG, (1UL << TFT_DC))
#define DC_HIGH() WRITE_PERI_REG(GPIO_OUT_W1TS_REG, (1UL << TFT_DC))

static const uint8_t font_5x7[] PROGMEM = {
    0x00, 0x00, 0x00, 0x00, 0x00, // 0x20 ' '
    0x00, 0x00, 0x5F, 0x00, 0x00, // 0x21 '!'
    0x00, 0x07, 0x00, 0x07, 0x00, // 0x22 '"'
    0x14, 0x7F, 0x14, 0x7F, 0x14, // 0x23 '#'
    0x24, 0x2A, 0x7F, 0x2A, 0x12, // 0x24 '$'
    0x23, 0x13, 0x08, 0x64, 0x62, // 0x25 '%'
    0x36, 0x49, 0x55, 0x22, 0x50, // 0x26 '&'
    0x00, 0x05, 0x03, 0x00, 0x00, // 0x27 '''
    0x00, 0x1C, 0x22, 0x41, 0x00, // 0x28 '('
    0x00, 0x41, 0x22, 0x1C, 0x00, // 0x29 ')'
    0x14, 0x08, 0x3E, 0x08, 0x14, // 0x2A '*'
    0x08, 0x08, 0x3E, 0x08, 0x08, // 0x2B '+'
    0x00, 0x50, 0x30, 0x00, 0x00, // 0x2C ','
    0x08, 0x08, 0x08, 0x08, 0x08, // 0x2D '-'
    0x00, 0x60, 0x60, 0x00, 0x00, // 0x2E '.'
    0x20, 0x10, 0x08, 0x04, 0x02, // 0x2F '/'
    0x3E, 0x51, 0x49, 0x45, 0x3E, // 0x30 '0'
    0x00, 0x42, 0x7F, 0x40, 0x00, // 0x31 '1'
    0x42, 0x61, 0x51, 0x49, 0x46, // 0x32 '2'
    0x21, 0x41, 0x45, 0x4B, 0x31, // 0x33 '3'
    0x18, 0x14, 0x12, 0x7F, 0x10, // 0x34 '4'
    0x27, 0x45, 0x45, 0x45, 0x39, // 0x35 '5'
    0x3C, 0x4A, 0x49, 0x49, 0x30, // 0x36 '6'
    0x01, 0x71, 0x09, 0x05, 0x03, // 0x37 '7'
    0x36, 0x49, 0x49, 0x49, 0x36, // 0x38 '8'
    0x06, 0x49, 0x49, 0x29, 0x1E, // 0x39 '9'
    0x00, 0x36, 0x36, 0x00, 0x00, // 0x3A ':'
    0x00, 0x56, 0x36, 0x00, 0x00, // 0x3B ';'
    0x08, 0x14, 0x22, 0x41, 0x00, // 0x3C '<'
    0x14, 0x14, 0x14, 0x14, 0x14, // 0x3D '='
    0x00, 0x41, 0x22, 0x14, 0x08, // 0x3E '>'
    0x02, 0x01, 0x51, 0x09, 0x06, // 0x3F '?'
    0x32, 0x49, 0x79, 0x41, 0x3E, // 0x40 '@'
    0x7E, 0x11, 0x11, 0x11, 0x7E, // 0x41 'A'
    0x7F, 0x49, 0x49, 0x49, 0x36, // 0x42 'B'
    0x3E, 0x41, 0x41, 0x41, 0x22, // 0x43 'C'
    0x7F, 0x41, 0x41, 0x22, 0x1C, // 0x44 'D'
    0x7F, 0x49, 0x49, 0x49, 0x41, // 0x45 'E'
    0x7F, 0x09, 0x09, 0x09, 0x01, // 0x46 'F'
    0x3E, 0x41, 0x49, 0x49, 0x7A, // 0x47 'G'
    0x7F, 0x08, 0x08, 0x08, 0x7F, // 0x48 'H'
    0x00, 0x41, 0x7F, 0x41, 0x00, // 0x49 'I'
    0x20, 0x40, 0x41, 0x3F, 0x01, // 0x4A 'J'
    0x7F, 0x08, 0x14, 0x22, 0x41, // 0x4B 'K'
    0x7F, 0x40, 0x40, 0x40, 0x40, // 0x4C 'L'
    0x7F, 0x02, 0x0C, 0x02, 0x7F, // 0x4D 'M'
    0x7F, 0x04, 0x08, 0x10, 0x7F, // 0x4E 'N'
    0x3E, 0x41, 0x41, 0x41, 0x3E, // 0x4F 'O'
    0x7F, 0x09, 0x09, 0x09, 0x06, // 0x50 'P'
    0x3E, 0x41, 0x51, 0x21, 0x5E, // 0x51 'Q'
    0x7F, 0x09, 0x19, 0x29, 0x46, // 0x52 'R'
    0x46, 0x49, 0x49, 0x49, 0x31, // 0x53 'S'
    0x01, 0x01, 0x7F, 0x01, 0x01, // 0x54 'T'
    0x3F, 0x40, 0x40, 0x40, 0x3F, // 0x55 'U'
    0x1F, 0x20, 0x40, 0x20, 0x1F, // 0x56 'V'
    0x7F, 0x20, 0x18, 0x20, 0x7F, // 0x57 'W'
    0x63, 0x14, 0x08, 0x14, 0x63, // 0x58 'X'
    0x03, 0x04, 0x78, 0x04, 0x03, // 0x59 'Y'
    0x61, 0x51, 0x49, 0x45, 0x43, // 0x5A 'Z'
    0x00, 0x7F, 0x41, 0x41, 0x00, // 0x5B '['
    0x02, 0x04, 0x08, 0x10, 0x20, // 0x5C '\'
    0x00, 0x41, 0x41, 0x7F, 0x00, // 0x5D ']'
    0x04, 0x02, 0x01, 0x02, 0x04, // 0x5E '^'
    0x40, 0x40, 0x40, 0x40, 0x40, // 0x5F '_'
    0x00, 0x01, 0x02, 0x04, 0x00, // 0x60 '`'
    0x20, 0x54, 0x54, 0x54, 0x78, // 0x61 'a'
    0x7F, 0x48, 0x44, 0x44, 0x38, // 0x62 'b'
    0x38, 0x44, 0x44, 0x44, 0x20, // 0x63 'c'
    0x38, 0x44, 0x44, 0x48, 0x7F, // 0x64 'd'
    0x38, 0x54, 0x54, 0x54, 0x18, // 0x65 'e'
    0x08, 0x7E, 0x09, 0x01, 0x02, // 0x66 'f'
    0x0C, 0x52, 0x52, 0x52, 0x3E, // 0x67 'g'
    0x7F, 0x08, 0x04, 0x04, 0x78, // 0x68 'h'
    0x00, 0x44, 0x7D, 0x40, 0x00, // 0x69 'i'
    0x20, 0x40, 0x44, 0x3D, 0x00, // 0x6A 'j'
    0x7F, 0x10, 0x28, 0x44, 0x00, // 0x6B 'k'
    0x00, 0x41, 0x7F, 0x40, 0x00, // 0x6C 'l'
    0x7C, 0x04, 0x18, 0x04, 0x78, // 0x6D 'm'
    0x7C, 0x08, 0x04, 0x04, 0x78, // 0x6E 'n'
    0x38, 0x44, 0x44, 0x44, 0x38, // 0x6F 'o'
    0x7C, 0x14, 0x14, 0x14, 0x08, // 0x70 'p'
    0x08, 0x14, 0x14, 0x18, 0x7C, // 0x71 'q'
    0x7C, 0x08, 0x04, 0x04, 0x08, // 0x72 'r'
    0x48, 0x54, 0x54, 0x54, 0x20, // 0x73 's'
    0x04, 0x3F, 0x44, 0x40, 0x20, // 0x74 't'
    0x3C, 0x40, 0x40, 0x20, 0x7C, // 0x75 'u'
    0x1C, 0x20, 0x40, 0x20, 0x1C, // 0x76 'v'
    0x3C, 0x40, 0x30, 0x40, 0x3C, // 0x77 'w'
    0x44, 0x28, 0x10, 0x28, 0x44, // 0x78 'x'
    0x0C, 0x50, 0x50, 0x50, 0x3C, // 0x79 'y'
    0x44, 0x64, 0x54, 0x4C, 0x44, // 0x7A 'z'
    0x00, 0x08, 0x36, 0x41, 0x00, // 0x7B '{'
    0x00, 0x00, 0x7F, 0x00, 0x00, // 0x7C '|'
    0x00, 0x41, 0x36, 0x08, 0x00, // 0x7D '}'
    0x10, 0x08, 0x08, 0x10, 0x08, // 0x7E '~'
    0x00, 0x00, 0x00, 0x00, 0x00  // 0x7F DEL
};

extern spi_device_handle_t spi_handle; // Declared here, instantiated in tft_driver.cpp or main sketch
extern uint8_t mv_raw[256]; //for microvision data

// Takes a native RGB565 pixel and screen coordinates (x, y), returning a
// byte-swapped RGB565 pixel ready for the SPI/DMA framebuffer.
// scale: 0 = pure black, 256 = full original brightness.
static inline uint16_t scaleRGB565ForDMA(uint16_t rgb565, uint16_t scale, int x, int y) {
    static const uint8_t bayer2x2[2][2] = {
        {  64, 192 },
        { 255, 128 }
    };
    const uint32_t dither = bayer2x2[y & 1][x & 1];

    uint32_t r = (((rgb565 >> 11) & 0x1F) * scale + dither) >> 8;
    uint32_t g = (((rgb565 >> 5)  & 0x3F) * scale + dither) >> 8;
    uint32_t b = (( rgb565        & 0x1F) * scale + dither) >> 8;

    uint16_t packed = (uint16_t)((r << 11) | (g << 5) | b);
    return __builtin_bswap16(packed);
}

class TFTDriver {
private:
    //spi_transaction_t trans = {};
    spi_transaction_t trans[2] = {}; 
    static constexpr int TFT_DC = HW_TFT_DC;//8;//15;
    static constexpr int TFT_RST = HW_TFT_RST;// 9;
    static constexpr int TFT_CS = HW_TFT_CS;//10;
    static constexpr int TFT_SCK = HW_TFT_SCK;//12;
    static constexpr int TFT_MOSI = HW_TFT_MOSI;//11;
    static constexpr int TFT_MISO = -1;
   // --- Core Primitives ---

    void tft_send_cmd(uint8_t cmd) {
        DC_LOW();
        spi_transaction_t t = {};
        t.length = 8;
        t.tx_buffer = &cmd;
        spi_device_polling_transmit(spi_handle, &t);
    }

    void tft_send_data(const uint8_t *data, size_t len) {
        if (!data || len == 0) return;
        DC_HIGH();
        spi_transaction_t t = {};
        t.flags = 0; // Explicitly disable SPI_TRANS_USE_TXDATA
        t.length = len * 8; // Length in bits
        t.tx_buffer = data;
        spi_device_polling_transmit(spi_handle, &t);
    }

    // --- CS-Toggling Helper Wrappers ---

    void spi_write_cmd(uint8_t cmd) {
        CS_LOW();
        tft_send_cmd(cmd);
        CS_HIGH();
    }

    void spi_write_byte(uint8_t data) {
        CS_LOW();
        tft_send_data(&data, 1);
        CS_HIGH();
    }

    void spi_write_word(uint16_t data) {
        uint16_t swapped = __builtin_bswap16(data);
        CS_LOW();
        tft_send_data((const uint8_t *)&swapped, 2);
        CS_HIGH();
    }
    // High-speed combined address set routine (Keeps CS LOW throughout)
    inline void setAddrWindow(int x, int y, int w, int h) {
        uint16_t x_start = __builtin_bswap16(x + ST7789_COL_OFFSET);
        uint16_t x_end   = __builtin_bswap16(x + w - 1 + ST7789_COL_OFFSET);
        uint16_t y_start = __builtin_bswap16(y);
        uint16_t y_end   = __builtin_bswap16(y + h - 1);

        // CASET
        spi_write_cmd(TFT_CASET);
        CS_LOW(); DC_HIGH();
        spi_transaction_t t1 = {};
        t1.length = 32;
        uint32_t cols = ((uint32_t)x_start) | (((uint32_t)x_end) << 16);
        t1.tx_buffer = &cols;
        spi_device_polling_transmit(spi_handle, &t1);

        // RASET
        spi_write_cmd(TFT_RASET);
        CS_LOW(); DC_HIGH();
        spi_transaction_t t2 = {};
        t2.length = 32;
        uint32_t rows = ((uint32_t)y_start) | (((uint32_t)y_end) << 16);
        t2.tx_buffer = &rows;
        spi_device_polling_transmit(spi_handle, &t2);

        // RAMWR
        spi_write_cmd(TFT_RAMWR);
    }
  public:
    //spi_device_handle_t spi_handle = NULL;
    TFTDriver() {}

    // Pre-transfer callback that automatically sets DC high for pixel data
    static void IRAM_ATTR lcd_spi_pre_transfer_callback(spi_transaction_t *t) {
        // Assert DC pin HIGH for data transmission
        //gpio_set_level(GPIO_NUM_3, 1); 
        //gpio_set_level((gpio_num_t)HW_TFT_DC, 1);
        #if HW_TFT_DC < 32
            GPIO.out_w1ts = (1UL << HW_TFT_DC);
        #else
            GPIO.out1_w1ts.val = (1UL << (HW_TFT_DC - 32));
        #endif
    }

    void init() {
        pinMode(TFT_DC, OUTPUT);
        pinMode(TFT_RST, OUTPUT);
        pinMode(TFT_CS, OUTPUT);
        
        CS_HIGH();//digitalWrite(TFT_CS, HIGH);
        DC_HIGH();//digitalWrite(TFT_DC, HIGH);
         
        SPI.begin(TFT_SCK, TFT_MISO, TFT_MOSI, TFT_CS);
        SPI.setFrequency(CLOCK_SPEEDZ);
        SPI.setDataMode(SPI_MODE0);
        SPI.setBitOrder(MSBFIRST);
        
        digitalWrite(TFT_RST, HIGH);
        delay(30);
        digitalWrite(TFT_RST, LOW);
        delay(30);
        digitalWrite(TFT_RST, HIGH);
        delay(30);

        // Configure the SPI Bus with Auto DMA Channel Allocation
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = HW_TFT_MOSI;
        buscfg.miso_io_num = -1;
        buscfg.sclk_io_num = HW_TFT_SCK;
        buscfg.quadwp_io_num = -1;
        buscfg.quadhd_io_num = -1;
#if USE_12BIT
        buscfg.max_transfer_sz = 65536; // Allows chunk transfers up to 64KB
#else
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * 2;
#endif
        spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);

        // Configure the ST7789 SPI Device
        spi_device_interface_config_t devcfg = {};
        devcfg.clock_speed_hz = CLOCK_SPEEDZ; // 80 MHz
        devcfg.mode = 0;
        //devcfg.spics_io_num = -1;          // CS managed via high-speed GPIO macros
        devcfg.queue_size = 8;//2
        devcfg.flags = SPI_DEVICE_HALFDUPLEX;//fix annoying error in menu
        
        //devcfg.pre_cb = lcd_spi_pre_transfer_callback;
        // Tell the SPI driver to manage the CS pin automatically per transaction
        devcfg.spics_io_num = (gpio_num_t) HW_TFT_CS;//GPIO_NUM_10;

        //spi_bus_add_device(SPI2_HOST, &devcfg, &spi_handle);
        esp_err_t ret = spi_bus_add_device(SPI2_HOST, &devcfg, &spi_handle);
        printf("SPI Handle Initialized: %p\n", (void*)spi_handle);

        spi_write_cmd(TFT_SWRESET);
        delay(30);
        
        spi_write_cmd(TFT_SLPOUT);
        delay(50);
        
        spi_write_cmd(TFT_COLMOD);
        #if USE_12BIT
            // 0x03 = 12-bit/pixel (RGB444)
            // (Default was 0x55 for 16-bit/pixel RGB565)
            spi_write_byte(0x03);
        #else
            spi_write_byte(0x55);
        #endif

        delay(5);
        
        spi_write_cmd(TFT_MADCTL);
        spi_write_byte(MADCTL_ORIENTATION);  // 0x60 Landscape: rotate 90°
        delay(5);
        
        spi_write_cmd(TFT_CASET);
        spi_write_cmd(TFT_RASET);
        delay(5);

        fillScreen(TFT_BLACK);
        delay(20);
        
        spi_write_cmd(TFT_DISPON);
        delay(50);
        if (IS_GMT028 ) {//override
             spi_write_cmd(TFT_INVOFF); //2.8 screen no backlight, need invert
        } else {
            if (HW_TFT_INVERT) spi_write_cmd(TFT_INVON);
            else spi_write_cmd(TFT_INVOFF); // 
        }
        delay(10);

        clearFullPhysicalScreen(0x0000);
    }
    
    void fillScreen(uint16_t color) {
        clearFullPhysicalScreen(color);
    }

#if USE_12BIT
void clearFullPhysicalScreen(uint16_t color565) {
    // Convert incoming RGB565 color to 12-bit 0x0RGB format
    uint16_t r4 = ((color565 >> 11) & 0x1F) >> 1; // 5-bit -> 4-bit Red
    uint16_t g4 = ((color565 >> 5)  & 0x3F) >> 2; // 6-bit -> 4-bit Green
    uint16_t b4 = (color565 & 0x1F) >> 1;        // 5-bit -> 4-bit Blue
    uint16_t color444 = (r4 << 8) | (g4 << 4) | b4;

    // Set hardware address window across entire physical panel
    setAddrWindow(HW_TFT_DISPLAY_XOFFSET, HW_TFT_DISPLAY_YOFFSET, DISPLAY_WIDTH, DISPLAY_HEIGHT);

    // Prepare 384-byte tile (256 pixels packed at 12bpp / 1.5 bytes per pixel)
    static uint8_t tile[384];

    uint8_t b0 = (color444 >> 4) & 0xFF;                             // R (4b) | G (4b)
    uint8_t b1 = ((color444 & 0x0F) << 4) | ((color444 >> 8) & 0x0F);    // B (4b) | R (4b)
    uint8_t b2 = color444 & 0xFF;                                    // G (4b) | B (4b)

    for (int i = 0; i < 384; i += 3) {
        tile[i]     = b0;
        tile[i + 1] = b1;
        tile[i + 2] = b2;
    }

    DC_HIGH();

    // 4. Stream pixel payload in 384-byte chunks
    uint32_t total_pixels = DISPLAY_WIDTH * DISPLAY_HEIGHT;
    spi_transaction_t t = {};
    t.tx_buffer = tile;

    for (uint32_t i = 0; i < total_pixels; i += 256) {
        uint32_t chunk_pixels = (total_pixels - i > 256) ? 256 : (total_pixels - i);
        uint32_t chunk_bytes = (chunk_pixels * 3) / 2; // 1.5 bytes per pixel

        t.length = chunk_bytes * 8; // Length in bits
        spi_device_polling_transmit(spi_handle, &t);
    }
}
#else
    
 void clearFullPhysicalScreen(uint16_t color) {
    // Set the window over the entire physical panel (0 to DISPLAY_WIDTH / DISPLAY_HEIGHT)
    // Let setAddrWindow handle ST7789_COL_OFFSET internally!
    setAddrWindow(HW_TFT_DISPLAY_XOFFSET, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT);

    // Prepare pixel payload
    static uint16_t tile[256];
    uint16_t swapped = __builtin_bswap16(color);
    for (int i = 0; i < 256; i++) tile[i] = swapped;

    // Set DC HIGH for pixel data
    DC_HIGH();

    // Stream full screen color chunks via polling transmit
    uint32_t total_pixels = DISPLAY_WIDTH * DISPLAY_HEIGHT;
    spi_transaction_t t = {};
    t.tx_buffer = tile;

    for (uint32_t i = 0; i < total_pixels; i += 256) {
        uint32_t chunk_pixels = (total_pixels - i > 256) ? 256 : (total_pixels - i);
        t.length = chunk_pixels * 16; // Length in bits
        spi_device_polling_transmit(spi_handle, &t);
    }
}
#endif

    inline static uint16_t *dma_buf[2] = { NULL, NULL };

    void init_dma_buffers(void) {
        size_t chunk_bytes = 256 * LINES_PER_CHUNK * sizeof(uint16_t);
        if (!dma_buf[0]) dma_buf[0] = (uint16_t *)heap_caps_malloc(chunk_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!dma_buf[1]) dma_buf[1] = (uint16_t *)heap_caps_malloc(chunk_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }

    void pushImage(int x, int y, int w, int h, const uint16_t *data, bool preswapped = true,uint8_t phase=0) {
        if (!data || w <= 0 || h <= 0) return;

        static bool trans_in_flight = false;
        uint32_t bytes_per_line = w * sizeof(uint16_t);
        int buf_idx = 0;

        // Drain the previous frame's final chunk ONLY before issuing new window commands
        if (trans_in_flight) {
            spi_transaction_t *rtrans;
            spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
            trans_in_flight = false;
        }

        // Set display window once for the full frame, slightly faster
        setAddrWindow(x, y, w, h);
        DC_HIGH();

        for (int line = 0; line < h; line += LINES_PER_CHUNK) {
            int current_lines = min((int)LINES_PER_CHUNK, h - line);
            uint32_t chunk_bytes = current_lines * bytes_per_line;
            const uint8_t *src_ptr = (const uint8_t *)data + (line * bytes_per_line);

            if (trans_in_flight) {
                spi_transaction_t *rtrans;
                spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
                trans_in_flight = false;
            }

            memset(&trans[buf_idx], 0, sizeof(spi_transaction_t));
            trans[buf_idx].length = chunk_bytes * 8;
            trans[buf_idx].tx_buffer = src_ptr;

            if (spi_device_queue_trans(spi_handle, &trans[buf_idx], portMAX_DELAY) == ESP_OK) {
                trans_in_flight = true;
            }

            buf_idx ^= 1;
        }

        // Note: No trailing drain here. Returns immediately to nes.c to start frame N+1 emulation.
    }   

    void pushImageSync(int x, int y, int w, int h, const uint16_t *data) {
        if (!data || w <= 0 || h <= 0) return;

        uint32_t bytes_per_line = (uint32_t)w * sizeof(uint16_t);
        setAddrWindow(x, y, w, h);

        CS_LOW();
        DC_HIGH();

        for (int line = 0; line < h; line += LINES_PER_CHUNK) {
            int current_lines = min((int)LINES_PER_CHUNK, h - line);
            uint32_t chunk_bytes = (uint32_t)current_lines * bytes_per_line;
            const uint8_t *src_ptr = (const uint8_t *)data + ((uint32_t)line * bytes_per_line);

            spi_transaction_t t = {};
            t.flags = 0;
            t.length = chunk_bytes * 8;
            t.tx_buffer = src_ptr;
            spi_device_polling_transmit(spi_handle, &t);
        }

        CS_HIGH();
    }

    void pushImageBarebones(int x, int y, int w, int h, const uint16_t *data, bool preswapped = true, bool placeholder=true) {

        uint32_t bytes_per_line = w * sizeof(uint16_t);//w << 1;
        setAddrWindow(x, y , w, h);

        for (int line = 0; line < h; line += 60 << 1) {
            int current_lines = min((int)60, h - line);
            uint32_t chunk_bytes = current_lines * bytes_per_line;

            CS_LOW();
            DC_HIGH();

            spi_transaction_t t = {};
            t.length = chunk_bytes * 8;
            t.tx_buffer = data;
            spi_device_polling_transmit(spi_handle, &t);

            CS_HIGH(); // De-assert CS after each distinct chunk window
        }
    }
    
    void pushImage12bpp(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *data, bool a=true, bool b=true) {
        if (!data) return;

        setAddrWindow(x, y, w, h);

        // Stride per row: 192px = 288 bytes; 256px = 384 bytes
        size_t line_bytes = (w * 3) / 2;
        const uint16_t chunk_lines = LINES_PER_CHUNK;

        DC_HIGH();

        for (uint16_t current_line = 0; current_line < h; current_line += chunk_lines) {
            uint16_t lines_in_chunk = (h - current_line < chunk_lines) ? (h - current_line) : chunk_lines;
            size_t current_chunk_bytes = line_bytes * lines_in_chunk;

            spi_transaction_t t = {};
            t.flags = 0;                        // Explicitly 0: DO NOT set SPI_TRANS_USE_TXDATA
            t.length = current_chunk_bytes * 8; // Length in bits
            t.tx_buffer = data + (current_line * line_bytes);

            spi_device_polling_transmit(spi_handle, &t);
        }
    }

    void gametank_set_16bit_mode() {
        // Command 0x3A (COLMOD: Pixel Format Set)
        uint8_t cmd = 0x3A;
        uint8_t data = 0x55; // 0x55 = 16-bit RGB565 (0x03 is 12-bit)

        CS_LOW();
        
        // Send Command (DC LOW)
        DC_LOW(); 
        spi_transaction_t t_cmd = {};
        t_cmd.length = 8;
        t_cmd.tx_buffer = &cmd;
        spi_device_polling_transmit(spi_handle, &t_cmd);

        // Send Data (DC HIGH)
        DC_HIGH();
        spi_transaction_t t_data = {};
        t_data.length = 8;
        t_data.tx_buffer = &data;
        spi_device_polling_transmit(spi_handle, &t_data);

        CS_HIGH();
    }

    void init_gametank_dma_buffers(void) {
        // 256 pixels wide * LINES_PER_CHUNK * 2 bytes per pixel
        size_t chunk_bytes = 256 * LINES_PER_CHUNK * sizeof(uint16_t);
        
        if (!dma_buf[0]) {
            dma_buf[0] = (uint16_t *)heap_caps_malloc(chunk_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        }
        if (!dma_buf[1]) {
            dma_buf[1] = (uint16_t *)heap_caps_malloc(chunk_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        }
    }


    void pushImageGameTank2x(int dst_x, int dst_y, int src_w, int src_h, const uint16_t *src, bool a=true, bool b=true) {
        // Point directly to the TFT class's pre-existing internal DMA ping-pong buffers
        // (must be at least 256 * 60 * 2 = 30,720 bytes each)
        uint16_t *ping_pong[2] = { (uint16_t *)dma_buf[0], (uint16_t *)dma_buf[1] };
        if (!src || !ping_pong[0] || !ping_pong[1] || src_w <= 0 || src_h <= 0) return;

        const int dst_w = src_w * 2;                             // 256
        const int dst_h = src_h * 2;                             // 240
        const int dst_lines_per_chunk = LINES_PER_CHUNK;         // 60
        const int src_lines_per_chunk = dst_lines_per_chunk / 2; // 30
        const size_t dst_row_bytes = dst_w * sizeof(uint16_t);   // 512 bytes

        bool trans_in_flight = false;
        int buf_idx = 0;

        setAddrWindow(dst_x, dst_y, dst_w, dst_h);
        DC_HIGH();

        for (int src_line = 0; src_line < src_h; src_line += src_lines_per_chunk) {
            int cur_src_lines = min(src_lines_per_chunk, src_h - src_line);
            int cur_dst_lines = cur_src_lines * 2;
            uint32_t chunk_bytes = cur_dst_lines * dst_row_bytes;

            // Build chunk N in ping_pong[buf_idx] while chunk N-1 clocks out from ping_pong[buf_idx ^ 1]
            uint16_t *chunk_ptr = ping_pong[buf_idx];
            for (int sy = 0; sy < cur_src_lines; sy++) {
                const uint16_t *s_row = src + (src_line + sy) * src_w;
                uint16_t *d_row0 = chunk_ptr + (sy * 2) * dst_w;
                uint32_t *d_row0_32 = (uint32_t *)d_row0;

                for (int sx = 0; sx < src_w; sx++) {
                    uint16_t px = s_row[sx];
                    d_row0_32[sx] = ((uint32_t)px << 16) | px;
                }

                memcpy(d_row0 + dst_w, d_row0, dst_row_bytes);
            }

            // Wait for chunk N-1 to finish before queuing chunk N
            if (trans_in_flight) {
                spi_transaction_t *rtrans;
                spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
                trans_in_flight = false;
            }

            memset(&trans[buf_idx], 0, sizeof(spi_transaction_t));
            trans[buf_idx].length = chunk_bytes * 8;
            trans[buf_idx].tx_buffer = chunk_ptr;

            if (spi_device_queue_trans(spi_handle, &trans[buf_idx], portMAX_DELAY) == ESP_OK) {
                trans_in_flight = true;
            }

            buf_idx ^= 1;
        }

        // Drain the final chunk so gt_frame_in_flight is only cleared after SPI finishes
        if (trans_in_flight) {
            spi_transaction_t *rtrans;
            spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
        }
    }

    void pushImageMicroVisionScaled(int dst_x, int dst_y, int src_w, int src_h, const uint16_t *src, int scale=15, bool a = true, bool b = true) {
        // Point directly to the TFT class's pre-existing internal DMA ping-pong buffers
        // (up to 30,720 bytes per buffer)
        uint16_t *ping_pong[2] = { (uint16_t *)dma_buf[0], (uint16_t *)dma_buf[1] };
        if (!src || !ping_pong[0] || !ping_pong[1] || src_w <= 0 || src_h <= 0 || scale <= 0) return;

        const int border = (scale >= 3) ? 1 : 0; // 1px cell margin -> 2px gap between neighbors (disabled below 3x)
        const int active = scale - (border * 2);
        const uint16_t gap_color = __builtin_bswap16(0xBDF7); // Matches off-pixel LCD background

        const int dst_w = src_w * scale;
        const int dst_h = src_h * scale;
        const size_t dst_row_bytes = dst_w * sizeof(uint16_t);

        // Guard against a single scaled source row-band exceeding the 30,720-byte DMA buffer
        const size_t max_chunk_bytes = 240 * LINES_PER_CHUNK * sizeof(uint16_t); // 28,800 bytes at 60 lines
        if ((size_t)scale * dst_row_bytes > 30720) return;

        const int max_dst_lines = max_chunk_bytes / dst_row_bytes;
        const int src_lines_per_chunk = max(1, max_dst_lines / scale);

        bool trans_in_flight = false;
        int buf_idx = 0;

        setAddrWindow(dst_x, dst_y, dst_w, dst_h);
        DC_HIGH();

        for (int src_line = 0; src_line < src_h; src_line += src_lines_per_chunk) {
            int cur_src_lines = min(src_lines_per_chunk, src_h - src_line);
            int cur_dst_lines = cur_src_lines * scale;
            uint32_t chunk_bytes = cur_dst_lines * dst_row_bytes;

            // Build chunk N in ping_pong[buf_idx] while chunk N-1 clocks out from ping_pong[buf_idx ^ 1]
            uint16_t *chunk_ptr = ping_pong[buf_idx];
            for (int sy = 0; sy < cur_src_lines; sy++) {
                const uint16_t *s_row = src + (src_line + sy) * src_w;
                uint16_t *cell_top = chunk_ptr + (sy * scale) * dst_w;

                if (border > 0) {
                    // Row 0: full horizontal gap line across the top of the cell row
                    for (int dx = 0; dx < dst_w; dx++) {
                        cell_top[dx] = gap_color;
                    }

                    // Row 1: build one active segment row ([1px gap, active px pixel, 1px gap] x src_w)
                    uint16_t *active_row = cell_top + dst_w;
                    uint16_t *dst_px = active_row;
                    for (int sx = 0; sx < src_w; sx++) {
                        uint16_t px = s_row[sx];
                        *dst_px++ = gap_color;
                        for (int rx = 0; rx < active; rx++) {
                            *dst_px++ = px;
                        }
                        *dst_px++ = gap_color;
                    }

                    // Rows 2..(scale - 2): duplicate the active segment row vertically
                    for (int ry = 2; ry < scale - border; ry++) {
                        memcpy(cell_top + ry * dst_w, active_row, dst_row_bytes);
                    }

                    // Row (scale - 1): copy the top gap line to form the bottom gap of the cell row
                    memcpy(cell_top + (scale - 1) * dst_w, cell_top, dst_row_bytes);
    #if MICROVISION_DROPSHADOW
                    // 10px primary penumbra (top & right bezel edges)
                    static const uint16_t shadow_lut[10] = {
                        120, 142, 163, 182, 199, 214, 227, 238, 246, 252
                    };
                    // 5px lighter ambient occlusion (left & bottom bezel edges)
                    static const uint16_t ambient_lut[5] = {
                        188, 212, 232, 245, 253
                    };
                    const int left_end = (dst_w > 5) ? 5 : dst_w;
                    const int right_start = (dst_w > 10) ? (dst_w - 10) : 0;
                    const int bottom_start = (dst_h > 5) ? (dst_h - 5) : 0;

                    for (int ry = 0; ry < scale; ry++) {
                        const int global_y = (src_line + sy) * scale + ry;
                        uint16_t *row_ptr = cell_top + ry * dst_w;

                        uint16_t y_scale = 256;
                        if (global_y < 10) {
                            y_scale = shadow_lut[global_y];
                        }
                        if (global_y >= bottom_start) {
                            const int dist_bottom = dst_h - 1 - global_y;
                            y_scale = (uint16_t)((y_scale * ambient_lut[dist_bottom]) >> 8);
                        }

                        if (y_scale < 256) {
                            for (int dx = 0; dx < dst_w; dx++) {
                                uint16_t s = y_scale;
                                if (dx < left_end) {
                                    s = (uint16_t)((s * ambient_lut[dx]) >> 8);
                                }
                                if (dx >= right_start) {
                                    const int dist_right = dst_w - 1 - dx;
                                    s = (uint16_t)((s * shadow_lut[dist_right]) >> 8);
                                }
                                uint16_t native_px = __builtin_bswap16(row_ptr[dx]);
                                row_ptr[dx] = scaleRGB565ForDMA(native_px, s, dx, global_y);
                            }
                        } else {
                            for (int dx = 0; dx < left_end; dx++) {
                                uint16_t native_px = __builtin_bswap16(row_ptr[dx]);
                                row_ptr[dx] = scaleRGB565ForDMA(native_px, ambient_lut[dx], dx, global_y);
                            }
                            for (int dx = right_start; dx < dst_w; dx++) {
                                const int dist_right = dst_w - 1 - dx;
                                uint16_t native_px = __builtin_bswap16(row_ptr[dx]);
                                row_ptr[dx] = scaleRGB565ForDMA(native_px, shadow_lut[dist_right], dx, global_y);
                            }
                        }
                    }
    #endif
                } 
                else {
                    // No cell border for 1x or 2x scales
                    uint16_t *dst_px = cell_top;
                    for (int sx = 0; sx < src_w; sx++) {
                        uint16_t px = s_row[sx];
                        for (int rx = 0; rx < scale; rx++) {
                            *dst_px++ = px;
                        }
                    }
                    for (int ry = 1; ry < scale; ry++) {
                        memcpy(cell_top + ry * dst_w, cell_top, dst_row_bytes);
                    }
                }
            }

            // Wait for chunk N-1 to finish before queuing chunk N
            if (trans_in_flight) {
                spi_transaction_t *rtrans;
                spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
                trans_in_flight = false;
            }

            memset(&trans[buf_idx], 0, sizeof(spi_transaction_t));
            trans[buf_idx].length = chunk_bytes * 8;
            trans[buf_idx].tx_buffer = chunk_ptr;

            if (spi_device_queue_trans(spi_handle, &trans[buf_idx], portMAX_DELAY) == ESP_OK) {
                trans_in_flight = true;
            }

            buf_idx ^= 1;
        }

        // Drain the final chunk so mv_frame_in_flight is only cleared after SPI finishes
        if (trans_in_flight) {
            spi_transaction_t *rtrans;
            spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
        }
    }

    
void pushImageAtari2xIndexed(int dst_x, int dst_y, int src_w, int src_h,
                                 const uint8_t *src, const uint8_t *prev_src,
                                 const uint16_t *palette16) {
        uint16_t *ping_pong[2] = { (uint16_t *)dma_buf[0], (uint16_t *)dma_buf[1] };
        if (!src || !palette16 || !ping_pong[0] || !ping_pong[1] || src_w <= 0 || src_h <= 0) return;

        uint16_t native_pal[256];
        if (prev_src) {
            for (int i = 0; i < 256; i++) {
                native_pal[i] = __builtin_bswap16(palette16[i]);
            }
        }

        const int dst_w = src_w * 2; // 320
        const size_t dst_row_bytes = dst_w * sizeof(uint16_t); // 640 bytes
        const size_t max_chunk_bytes = 240 * LINES_PER_CHUNK * sizeof(uint16_t);
        const int lines_per_chunk = max(1, (int)(max_chunk_bytes / dst_row_bytes));

        bool trans_in_flight = false;
        int buf_idx = 0;

        setAddrWindow(dst_x, dst_y, dst_w, src_h);
        DC_HIGH();

        for (int y = 0; y < src_h; y += lines_per_chunk) {
            int cur_lines = min(lines_per_chunk, src_h - y);
            uint32_t chunk_bytes = cur_lines * dst_row_bytes;
            uint16_t *chunk_ptr = ping_pong[buf_idx];

            for (int sy = 0; sy < cur_lines; sy++) {
                const uint8_t *s_row = src + (y + sy) * src_w;
                const uint8_t *p_row = prev_src ? (prev_src + (y + sy) * src_w) : nullptr;
                uint32_t *dst32 = (uint32_t *)(chunk_ptr + sy * dst_w);

                for (int sx = 0; sx < src_w; sx++) {
                    uint8_t cur_idx = s_row[sx];
                    uint32_t c;
                    if (!p_row || cur_idx == p_row[sx]) {
                        c = palette16[cur_idx];
                    } else {
                        uint16_t c_curr = native_pal[cur_idx];
                        uint16_t c_prev = native_pal[p_row[sx]];
                        // 75/25 phosphor decay (for 50/50 use: ((c_curr & 0xF7DE) >> 1) + ((c_prev & 0xF7DE) >> 1))
                        //uint16_t blended = c_curr - ((c_curr & 0xF7DE) >> 1) + ((c_prev & 0xF7DE) >> 1);//50/50
                        uint16_t blended = c_curr - ((c_curr & 0xE79C) >> 2) + ((c_prev & 0xE79C) >> 2);//75/25
                        c = __builtin_bswap16(blended);
                    }
                    dst32[sx] = c | (c << 16);
                }
            }

            if (trans_in_flight) {
                spi_transaction_t *rtrans;
                spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
                trans_in_flight = false;
            }

            memset(&trans[buf_idx], 0, sizeof(spi_transaction_t));
            trans[buf_idx].length = chunk_bytes * 8;
            trans[buf_idx].tx_buffer = chunk_ptr;

            if (spi_device_queue_trans(spi_handle, &trans[buf_idx], portMAX_DELAY) == ESP_OK) {
                trans_in_flight = true;
            }

            buf_idx ^= 1;
        }

        if (trans_in_flight) {
            spi_transaction_t *rtrans;
            spi_device_get_trans_result(spi_handle, &rtrans, portMAX_DELAY);
        }
    }

    void drawFilledRect_12bit(int x, int y, int w, int h, uint16_t color) {
        if (w <= 0 || h <= 0) return;

        int x0 = max(0, x);
        int y0 = max(0, y);
        int x1 = min(DISPLAY_WIDTH - 1, x + w - 1);
        int y1 = min(DISPLAY_HEIGHT - 1, y + h - 1);

        if (x1 < x0 || y1 < y0) return;

        int clipped_w = x1 - x0 + 1;
        int clipped_h = y1 - y0 + 1;

        setAddrWindow(x0, y0, clipped_w, clipped_h);

        // Convert RGB565 to 12-bit 0x0RGB format
        uint16_t r4 = ((color >> 11) & 0x1F) >> 1; // 5-bit -> 4-bit Red
        uint16_t g4 = ((color >> 5)  & 0x3F) >> 2; // 6-bit -> 4-bit Green
        uint16_t b4 = (color & 0x1F) >> 1;        // 5-bit -> 4-bit Blue
        uint16_t color444 = (r4 << 8) | (g4 << 4) | b4;

        // Pack 256 pixels into 384 bytes (1.5 bytes per pixel)
        static uint8_t block[384];

        uint8_t b0 = (color444 >> 4) & 0xFF;                             // R1 (4b) | G1 (4b)
        uint8_t b1 = ((color444 & 0x0F) << 4) | ((color444 >> 8) & 0x0F);    // B1 (4b) | R2 (4b)
        uint8_t b2 = color444 & 0xFF;                                    // G2 (4b) | B2 (4b)

        for (int i = 0; i < 384; i += 3) {
            block[i]     = b0;
            block[i + 1] = b1;
            block[i + 2] = b2;
        }

        CS_LOW();
        DC_HIGH();

        uint32_t total_pixels = (uint32_t)clipped_w * clipped_h;

        for (uint32_t i = 0; i < total_pixels; i += 256) {
            uint32_t chunk_pixels = (total_pixels - i > 256) ? 256 : (total_pixels - i);
            uint32_t chunk_bytes = (chunk_pixels * 3) / 2; // 12bpp byte sizing

            spi_transaction_t t = {};
            t.flags = 0;
            t.tx_buffer = block;
            t.length = chunk_bytes * 8; // Length in bits

            spi_device_polling_transmit(spi_handle, &t);
        }

        CS_HIGH();
    }

    void drawFilledRect(int x, int y, int w, int h, uint16_t color) {
        #if USE_12BIT
            drawFilledRect_12bit(x,y,w,h,color);
        #else
        if (w <= 0 || h <= 0) return;

        int x0 = max(0, x);
        int y0 = max(0, y);
        int x1 = min(DISPLAY_WIDTH - 1, x + w - 1);
        int y1 = min(DISPLAY_HEIGHT - 1, y + h - 1);

        if (x1 < x0 || y1 < y0) return;

        int clipped_w = x1 - x0 + 1;
        int clipped_h = y1 - y0 + 1;

        setAddrWindow(x0, y0, clipped_w, clipped_h);

        uint32_t total_pixels = (uint32_t)clipped_w * clipped_h;
        uint16_t swapped = __builtin_bswap16(color);

        static uint16_t block[256];
        for (int i = 0; i < 256; i++) block[i] = swapped;

        CS_LOW();
        DC_HIGH();

        spi_transaction_t t = {};
        t.tx_buffer = block;

        for (uint32_t i = 0; i < total_pixels; i += 256) {
            uint32_t chunk_pixels = (total_pixels - i > 256) ? 256 : (total_pixels - i);
            t.length = chunk_pixels * 16;
            spi_device_polling_transmit(spi_handle, &t);
        }

        CS_HIGH();
        #endif
    }
    void drawRGBBitmap(int x, int y, const uint16_t *bitmap, int w, int h) {
        if (!bitmap || w <= 0 || h <= 0) return;

        int x0 = max(0, x);
        int y0 = max(0, y);
        int x1 = min(DISPLAY_WIDTH - 1, x + w - 1);
        int y1 = min(DISPLAY_HEIGHT - 1, y + h - 1);

        if (x1 < x0 || y1 < y0) return;

        int clipped_w = x1 - x0 + 1;
        int clipped_h = y1 - y0 + 1;
        int src_x_offset = x0 - x;
        int src_y_offset = y0 - y;

        setAddrWindow(x0, y0, clipped_w, clipped_h);

        DMA_ATTR static uint16_t chunk[256];
        int chunk_idx = 0;

        CS_LOW();
        DC_HIGH();

        spi_transaction_t t = {};
        t.tx_buffer = chunk;

        for (int row = 0; row < clipped_h; row++) {
            const uint16_t *src_row = bitmap + (src_y_offset + row) * w + src_x_offset;
            for (int col = 0; col < clipped_w; col++) {
                // Remove __builtin_bswap16() if your converter already exported big-endian RGB565
                chunk[chunk_idx++] = __builtin_bswap16(src_row[col]);

                if (chunk_idx == 256) {
                    t.length = 256 * 16;
                    spi_device_polling_transmit(spi_handle, &t);
                    chunk_idx = 0;
                }
            }
        }

        if (chunk_idx > 0) {
            t.length = chunk_idx * 16;
            spi_device_polling_transmit(spi_handle, &t);
        }

        CS_HIGH();
    }

void drawChar(int x, int y, char c, uint16_t fg565, uint16_t bg565, int scale = 1) {
    if (scale < 1) scale = 1;

    // Fix index lookup typo
    uint8_t idx = (c >= 0x20 && c <= 0x7F) ? static_cast<uint8_t>(c - 0x20) : static_cast<uint8_t>('?' - 0x20);
    const uint8_t *glyph = &font_5x7[idx * 5];

    int char_w = 5 * scale;
    int char_h = 7 * scale;

    // Screen bounds check
    if (x >= DISPLAY_WIDTH || y >= DISPLAY_HEIGHT || (x + char_w) <= 0 || (y + char_h) <= 0) return;

    #if USE_12BIT
    // Convert RGB565 to 12-bit 0x0RGB format once
    auto to12bit = [](uint16_t color) -> uint16_t {
        uint16_t r4 = ((color >> 11) & 0x1F) >> 1;
        uint16_t g4 = ((color >> 5)  & 0x3F) >> 2;
        uint16_t b4 = (color & 0x1F) >> 1;
        return (r4 << 8) | (g4 << 4) | b4;
    };

    uint16_t fg12 = to12bit(fg565);
    uint16_t bg12 = to12bit(bg565);

    // Set hardware window for the entire character bounding box
    setAddrWindow(x, y, char_w, char_h);

    // Render character matrix into a packed 12bpp buffer
    // Total pixels = char_w * char_h; Buffer size = ceil(total_pixels * 1.5)
    int total_pixels = char_w * char_h;
    size_t buf_bytes = (total_pixels * 3 + 1) / 2;
    uint8_t *buf = (uint8_t *)alloca(buf_bytes);

    int pixel_count = 0;
    int buf_idx = 0;
    uint16_t pending_color = 0;
    bool has_pending = false;

    for (int cy = 0; cy < 7; cy++) {
        for (int sy = 0; sy < scale; sy++) {
            for (int cx = 0; cx < 5; cx++) {
                uint8_t line = pgm_read_byte(&glyph[cx]);
                uint16_t color = (line & (1 << cy)) ? fg12 : bg12;

                for (int sx = 0; sx < scale; sx++) {
                    if (!has_pending) {
                        pending_color = color;
                        has_pending = true;
                    } else {
                        // Pack 2 pixels into 3 bytes
                        buf[buf_idx++] = (pending_color >> 4) & 0xFF;
                        buf[buf_idx++] = ((pending_color & 0x0F) << 4) | ((color >> 8) & 0x0F);
                        buf[buf_idx++] = color & 0xFF;
                        has_pending = false;
                    }
                }
            }
        }
    }

    // Flush remaining odd pixel if character has odd total pixel count
    if (has_pending) {
        buf[buf_idx++] = (pending_color >> 4) & 0xFF;
        buf[buf_idx++] = (pending_color & 0x0F) << 4;
    }

    // 4. Stream character buffer in a single transaction
    CS_LOW();
    DC_HIGH();

    spi_transaction_t t = {};
    t.flags = 0;
    t.length = buf_idx * 8;
    t.tx_buffer = buf;
    spi_device_polling_transmit(spi_handle, &t);

    CS_HIGH();

        // Legacy 16-bit fallback
    #else
        if (x < 0 || y < 0 || (x + char_w) > DISPLAY_WIDTH || (y + char_h) > DISPLAY_HEIGHT) return;

        uint16_t fg_swapped = __builtin_bswap16(fg565);
        uint16_t bg_swapped = __builtin_bswap16(bg565);
        DMA_ATTR static uint16_t buf[256];

        setAddrWindow(x, y, char_w, char_h);
        CS_LOW();
        DC_HIGH();

        int buf_idx = 0;
        spi_transaction_t t = {};
        t.tx_buffer = buf;

        for (int cy = 0; cy < 7; cy++) {
            for (int sy = 0; sy < scale; sy++) {
                for (int cx = 0; cx < 5; cx++) {
                    uint8_t line = pgm_read_byte(&glyph[cx]);
                    uint16_t px = (line & (1 << cy)) ? fg_swapped : bg_swapped;
                    for (int sx = 0; sx < scale; sx++) {
                        buf[buf_idx++] = px;
                        if (buf_idx == 256) {
                            t.length = 256 * 16;
                            spi_device_polling_transmit(spi_handle, &t);
                            buf_idx = 0;
                        }
                    }
                }
            }
        }

        if (buf_idx > 0) {
            t.length = buf_idx * 16;
            spi_device_polling_transmit(spi_handle, &t);
        }

        CS_HIGH();
    #endif
    }
    
    void drawNumber(int x, int y, int num, uint16_t fg, uint16_t bg, int scale = 1) {
        if (num < 0) num = 0;
        char buf[10];
        sprintf(buf, "%d", num);
         
        int px = x;
        for (int i = 0; buf[i] != '\0'; i++) {
            drawChar(px, y, buf[i], fg, bg, scale);
            px += (5 + 1) * scale; 
        }
    }
     
    void drawString(int x, int y, const char *str, uint16_t fg, uint16_t bg, int scale = 1) {
        int px = x;
        for (int i = 0; str[i] != '\0'; i++) {
            drawChar(px, y, str[i], fg, bg, scale);
            px += (5 + 1) * scale;  
            }
    }

    static uint16_t color565(uint8_t r, uint8_t g, uint8_t b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    }
   };
#endif
