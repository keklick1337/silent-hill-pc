/* Forced into usrsctp on MinGW (cmake/coop_net.cmake): usrsctp takes min and max from <windows.h> there, which
 * libdatachannel's NOMINMAX takes away. */
#ifndef min
#define min(a, b) (((a) > (b)) ? (b) : (a))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
