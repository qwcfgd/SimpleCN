#ifndef ROM_MARKER_H
#define ROM_MARKER_H
#include <stdint.h>
#include <string.h>
#include "DownloadProductConfig.h"

#define ROM_MARKER_BYTES 64u
#define ROM_MARKER_PROJECT_BYTES 8u
#define ROM_MARKER_FOREIGN_PROJECT 2
#define ROM_MARKER_APP_OFFSET 0xc00u
#define ROM_MARKER_DRIVER 1u
#define ROM_MARKER_APP 2u
#define ROM_MARKER_BOOT 3u
#define ROM_MARKER_CAL 4u

typedef struct {
    uint8_t project[8], version[8], date[8];
    uint32_t kind, imageBytes, bodyCrc;
} RomMarker;

static inline uint32_t RomMarker_Crc32(const uint8_t *data, uint32_t bytes)
{
    uint32_t crc = UINT32_C(0xffffffff);
    while (bytes--) {
        crc ^= *data++;
        for (int bit=0; bit<8; ++bit)
            crc = (crc>>1)^((crc&1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return crc ^ UINT32_C(0xffffffff);
}

static inline uint32_t RomMarker_Read32(const uint8_t *p)
{
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}

static inline int RomMarker_Hex(uint8_t ch)
{
    if (ch>='0' && ch<='9') return (int)(ch-'0');
    if (ch>='A' && ch<='F') return (int)(ch-'A'+10u);
    return -1;
}

static inline uint32_t RomMarker_Kind(const uint8_t type[8])
{
    static const uint8_t types[4][8]={
        {'D','R','I','V','E','R',255u,255u},
        {'A','P','P',255u,255u,255u,255u,255u},
        {'B','O','O','T',255u,255u,255u,255u},
        {'C','A','L',255u,255u,255u,255u,255u}
    };
    for (uint32_t i=0u; i<4u; ++i)
        if (memcmp(type,types[i],8u)==0) return i+1u;
    return 0u;
}

static inline int RomMarker_Decode(const uint8_t raw[64], RomMarker *out)
{
    if (!raw || !out) return 1;
    if (memcmp(raw,ROM_MARKER_PROJECT_KEYWORD,ROM_MARKER_PROJECT_BYTES)!=0 &&
        memcmp(raw,ROM_MARKER_BMS_PROJECT,ROM_MARKER_PROJECT_BYTES)!=0)
        return ROM_MARKER_FOREIGN_PROJECT;
    if (RomMarker_Crc32(raw,60u)!=RomMarker_Read32(raw+60u)) return 1;
    const uint32_t kind=RomMarker_Kind(raw+8u);
    if (!kind) return 1;
    uint32_t length=0;
    for (int i=32; i<40; ++i) {
        const int digit=RomMarker_Hex(raw[i]);
        if (digit<0) return 1;
        length=(length<<4)|(uint32_t)digit;
    }
    for (int i=40; i<56; ++i) if (raw[i]!=0u) return 1;
    if (length<ROM_MARKER_BYTES) return 1;
    memcpy(out->project,raw,8u);
    memcpy(out->version,raw+16,8u);
    memcpy(out->date,raw+24,8u);
    out->kind=kind;
    out->imageBytes=length;
    out->bodyCrc=RomMarker_Read32(raw+56u);
    return 0;
}

static inline int RomMarker_Match(const RomMarker *a, const RomMarker *b)
{
    return a && b && memcmp(a->project,b->project,8u)==0 &&
        memcmp(a->version,b->version,4u)==0;
}
#endif
