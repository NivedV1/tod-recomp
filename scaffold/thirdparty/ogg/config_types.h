#pragma once

// The bundled libogg 1.1.2 headers expect a generated config_types.h that is
// absent from TOD_tools. These fixed-width definitions match the upstream
// generated header on a 32-bit little-endian Linux target and avoid pulling in
// host libogg headers, which may be a different version.
#include <stdint.h>

typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
