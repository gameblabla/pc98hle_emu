#ifndef PC98_CGROM_H
#define PC98_CGROM_H
#include "types.h"

/* PC-98 character-generator ROM data access.  The port state (code, line and
   left/right selector) is owned by PC98; this module supplies the selected
   glyph byte and a small writable-gaiji overlay. */
u8 pc98_cgrom_read_byte(u16 code, u8 line, u8 right_half);
void pc98_cgrom_write_byte(u16 code, u8 line, u8 right_half, u8 value);
void pc98_cgrom_shutdown(void);

#endif
