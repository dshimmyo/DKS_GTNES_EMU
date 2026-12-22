#ifndef _OSD_H_
#define _OSD_H_

#include <limits.h>
#ifndef PATH_MAX
#define PATH_MAX 512
#endif  

#ifdef __GNUC__
#define __PACKED__ __attribute__((packed))

#ifdef __DJGPP__
#define PATH_SEP '\\'
#else  
#define PATH_SEP '/'
#endif  

#elif defined(WIN32)
#define __PACKED__
#define PATH_SEP '\\'
#else  
#define __PACKED__
#define PATH_SEP ':'
#endif  

#if !defined(WIN32) && !defined(__DJGPP__)
#define stricmp strcasecmp
#endif  

#include <freertos/FreeRTOS.h>

 
extern void *mem_alloc(int size, bool prefer_fast_memory);
 
extern void osd_setsound(void (*playfunc)(void *buffer, int size));

#ifndef NSF_PLAYER
#include "src/nofrendo/noftypes.h"
#include "src/nofrendo/vid_drv.h"

typedef struct vidinfo_s
{
   int default_width, default_height;
   viddriver_t *driver;
} vidinfo_t;

typedef struct sndinfo_s
{
   int sample_rate;
   int bps;
} sndinfo_t;
 
typedef enum {
    SYSTEM_NES,
    SYSTEM_GAMETANK,
    SYSTEM_MICROVISION,
    SYSTEM_ATARI2600
} ActiveSystem;

// Declare extern using the defined type
extern ActiveSystem targetSystem;

extern void osd_getvideoinfo(vidinfo_t *info);
extern void osd_getsoundinfo(sndinfo_t *info);
#ifdef __cplusplus
extern "C" {
#endif

extern int osd_init_sound(void);
extern int osd_gametank_init_sound(void);
extern void osd_init_fast_adc(void);
extern void init_hardware_pipeline();

extern int osd_sram_load(const char *rom_path, void *dst, int len);
extern int osd_sram_save(const char *rom_path, const void *src, int len);
extern void osd_finish_save_exit(void);
extern volatile bool nes_save_exit_requested;

//extern void osd_atari_vid_flush(const uint8_t *indexed_frame, int width, int height, const uint16_t *palette16);
extern void osd_atari_vid_flush(const uint8_t *indexed_frame,
                                    const uint8_t *prev_indexed_frame,
                                    int width, int height,
                                    const uint16_t *palette16);
#ifdef __cplusplus
}
#endif

extern int osd_init(void);
extern void osd_shutdown(void);
extern int osd_main(int argc, char *argv[]);

extern int osd_installtimer(int frequency, void *func, int funcsize,
                            void *counter, int countersize);
 
extern void osd_getinput(void);
extern void osd_getmouse(int *x, int *y, int *button);
 
extern void osd_fullname(char *fullname, const char *shortname);
extern char *osd_newextension(char *string, char *ext);
 
extern int osd_makesnapname(char *filename, int len);

extern void osd_blit_chunk(int chunk_index);
//extern void queue_spi_dma_chunk(uint8_t *buf, size_t len);
extern void queue_spi_dma_chunk(int chunk_idx);
extern void wait_for_dma_buffer_complete(int buf_idx);
extern void osd_start_frame(void);
extern void osd_finish_frame(void);
extern void osd_init_dma_buffers(void);
extern void osd_mark_frame_ready(void);
// Structure passed from Core 1 to Core 0 via queue
struct FramePayload {
    const void* buffer;
    int16_t x;
    int16_t y;
    int16_t width;
    int16_t height;
    bool is_12bit;
    const void* prev_buffer;
};

// Double-buffered frame memory allocated in heap/PSRAM
extern uint16_t* fb_front;
extern uint16_t* fb_back;

extern QueueHandle_t hardwareQueue;
extern volatile bool sound_ready;
extern volatile int mv_piezo_hz;

#endif  

#endif
