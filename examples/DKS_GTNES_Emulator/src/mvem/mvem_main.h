#ifndef MVEM_MAIN_H
#define MVEM_MAIN_H

namespace microvision {
  typedef enum {
      MVEM_SYSTEM_UNKNOWN,
      MVEM_SYSTEM_MICROVISION
  } mvem_system_type_t;

  typedef struct {
    const char* filename;
    const char* nextfilename;
    mvem_system_type_t type;
    mvem_system_type_t nexttype;
    int refresh_rate;
    bool quit;
  } mvem_t;

  // Global instance or passed pointer
  extern mvem_t microvision_console;
  extern uint16_t *frame_buffer;
  extern const int MV_WIDTH;
  extern const int MV_HEIGHT;
  //extern AudioCoprocessor *soundcard;

  extern "C" int microvision_main(void);

}
#endif