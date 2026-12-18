#include <stddef.h>
#include <stdint.h>
typedef struct maple_device maple_device_t;
#define MAPLE_FUNC_CONTROLLER 0x01000000
static inline maple_device_t *maple_enum_type(int n, uint32_t f) { (void)n, (void)f; return NULL; }
static inline void *maple_dev_status(maple_device_t *d) { return d; }
