#ifndef GTE_H
#define GTE_H

#include <stdint.h>
#include <stdbool.h>


namespace gametank {

typedef enum {
    GTE_SYSTEM_UNKNOWN,
    GTE_SYSTEM_GAMETANK
} gte_system_type_t;

typedef struct {
    const char* filename;
    const char* nextfilename;
    gte_system_type_t type;
    gte_system_type_t nexttype;
    int refresh_rate;
    bool quit;
} gte_t;

// Global instance or passed pointer
extern gte_t gametank_console;
extern uint16_t *frame_buffer;
extern const int GT_WIDTH;
extern const int GT_HEIGHT;

int gametank_main(void);
}
#endif
