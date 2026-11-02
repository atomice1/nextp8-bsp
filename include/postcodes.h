/* POST codes for nextp8-bsp
 *
 * This header defines POST code constants for both ROM and RAM builds.
 *
 * ROM builds use POST codes starting at 4.
 * RAM builds use POST codes starting at POSTCODE_LOADER_MAX + 1.
 */

#ifndef POSTCODES_H
#define POSTCODES_H

/* POSTCODE_LOADER_MAX: Maximum POST code value used in nextp8-loader */
#define POSTCODE_LOADER_MAX              24

#ifdef ROM
#define POSTCODE_START                   6
#define POSTCODE_HARDWARE_INIT_HOOK      7
#define POSTCODE_MEMORY_INIT             8
#define POSTCODE_SOFTWARE_INIT_HOOK      9
#define POSTCODE_INIT_LIBRARY            10
#define POSTCODE_MAIN_ENTRY              11
#define POSTCODE_MAIN                    12
#define POSTCODE_EXIT                    64
#define POSTCODE_AFTER_EXIT              65
#define POSTCODE_WARM_RESET              66
#else
#define POSTCODE_START                   25
#define POSTCODE_HARDWARE_INIT_HOOK      26
#define POSTCODE_MEMORY_INIT             27
#define POSTCODE_SOFTWARE_INIT_HOOK      28
#define POSTCODE_INIT_LIBRARY            29
#define POSTCODE_MAIN_ENTRY              30
#define POSTCODE_MAIN                    31
#define POSTCODE_EXIT                    64
#define POSTCODE_AFTER_EXIT              65
#define POSTCODE_WARM_RESET              66

#ifndef __ASSEMBLER__
_Static_assert(POSTCODE_START == POSTCODE_LOADER_MAX + 1,
               "RAM POSTCODE_START must come immediately after the highest loader POST code");
#endif

#endif

#endif
