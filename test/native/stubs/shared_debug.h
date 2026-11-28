#pragma once

#ifndef FLASHMEM
#define FLASHMEM
#endif

#ifndef Serial_println
#define Serial_println(...) do { } while (0)
#define Serial_printf(...) do { } while (0)
#define Serial_print(...) do { } while (0)
#endif

#ifndef Debug_printf
#define Debug_printf(...) do { } while (0)
#define Debug_println(...) do { } while (0)
#define Debug_print(...) do { } while (0)
#endif

#ifndef Warn_printf
#define Warn_printf(...) Serial_printf(__VA_ARGS__)
#endif

#ifndef Warn_println
#define Warn_println(...) Warn_printf(__VA_ARGS__)
#endif

#ifndef Warn_print
#define Warn_print(...) Warn_printf(__VA_ARGS__)
#endif
