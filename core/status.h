/* Status and error codes. One enumeration is used for the boot status kept
 * in metadata, for log lines, and for protocol NACK reasons. */
#ifndef STATUS_H
#define STATUS_H

typedef enum {
    /* boot */
    ST_OK = 0x00,
    ST_OK_TRIAL,
    ST_ROLLED_BACK,
    ST_NO_VALID_IMAGE,
    ST_WDT_RESET,
    /* image */
    ST_BAD_MAGIC = 0x10,
    ST_BAD_HEADER_CRC,
    ST_BAD_SIZE,
    ST_BAD_LOAD_ADDR,
    ST_BAD_IMAGE_CRC,
    ST_BAD_VECTORS,
    ST_BAD_SIGNATURE,
    ST_BAD_IMAGE_HASH,
    /* update */
    ST_VERSION_REJECTED = 0x20,
    ST_BAD_SEQUENCE,
    ST_BAD_OFFSET,
    ST_BAD_FRAME_CRC,
    ST_TIMEOUT,
    ST_NOT_STARTED,
    /* flash */
    ST_FLASH_ERASE_FAILED = 0x30,
    ST_FLASH_WRITE_FAILED,
    ST_META_CORRUPT,
} status_t;

static inline const char *status_name(status_t s)
{
    switch (s) {
    case ST_OK:                 return "OK";
    case ST_OK_TRIAL:           return "OK_TRIAL";
    case ST_ROLLED_BACK:        return "ROLLED_BACK";
    case ST_NO_VALID_IMAGE:     return "NO_VALID_IMAGE";
    case ST_WDT_RESET:          return "WDT_RESET";
    case ST_BAD_MAGIC:          return "BAD_MAGIC";
    case ST_BAD_HEADER_CRC:     return "BAD_HEADER_CRC";
    case ST_BAD_SIZE:           return "BAD_SIZE";
    case ST_BAD_LOAD_ADDR:      return "BAD_LOAD_ADDR";
    case ST_BAD_IMAGE_CRC:      return "BAD_IMAGE_CRC";
    case ST_BAD_VECTORS:        return "BAD_VECTORS";
    case ST_BAD_SIGNATURE:      return "BAD_SIGNATURE";
    case ST_BAD_IMAGE_HASH:     return "BAD_IMAGE_HASH";
    case ST_VERSION_REJECTED:   return "VERSION_REJECTED";
    case ST_BAD_SEQUENCE:       return "BAD_SEQUENCE";
    case ST_BAD_OFFSET:         return "BAD_OFFSET";
    case ST_BAD_FRAME_CRC:      return "BAD_FRAME_CRC";
    case ST_TIMEOUT:            return "TIMEOUT";
    case ST_NOT_STARTED:        return "NOT_STARTED";
    case ST_FLASH_ERASE_FAILED: return "FLASH_ERASE_FAILED";
    case ST_FLASH_WRITE_FAILED: return "FLASH_WRITE_FAILED";
    case ST_META_CORRUPT:       return "META_CORRUPT";
    }
    return "UNKNOWN";
}

#endif
