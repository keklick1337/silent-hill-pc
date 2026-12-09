/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Mbed TLS options of the multiplayer build (cmake/coop_net.cmake), on top of its default configuration:
 * libdatachannel's DTLS transport names the DTLS-SRTP extension even when it is built without media. */
#define MBEDTLS_SSL_DTLS_SRTP
