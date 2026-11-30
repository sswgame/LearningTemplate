/**
 * @file Checksum.h
 * @brief 깨짐 검사(팩 블록 · PNG 청크 · 리플레이 · 저장 봉투)의 체크섬입니다. CRC32(IEEE 802.3) 하나입니다.
 * @details PNG · 팩 형식이 CRC32 를 요구해 알고리즘을 고를 일이 없다. 변조 방지는 보안 쪽(`INetSecurityProvider` 의 SHA-256)이 맡는다.
 *          언리얼 `FCrc` 자리다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief CRC32(IEEE 802.3, 다항식 0xEDB88320) 바이트 표입니다. `Checksum::crc32` 가 쓰고, 표는 컴파일 타임에 한 번 만든다. */
    struct CRC32Table
    {
        static constexpr uint32 kPolynomial  = 0xEDB88320u; ///< IEEE 802.3 다항식(비트를 뒤집은 꼴)
        static constexpr uint32 kEntryCount  = 256;         ///< 바이트 값마다 한 칸
        static constexpr uint32 kBitsPerByte = 8;

        uint32 _arr[kEntryCount]{};

        static constexpr CRC32Table make() noexcept
        {
            CRC32Table table{};
            for ( uint32 index = 0; index < kEntryCount; ++index )
            {
                uint32 crc = index;
                for ( uint32 bitIndex = 0; bitIndex < kBitsPerByte; ++bitIndex )
                {
                    crc = ( crc & 1u ) != 0 ? ( ( crc >> 1 ) ^ kPolynomial ) : ( crc >> 1 );
                }
                table._arr[index] = crc;
            }
            return table;
        }
    };

    /**
     * @struct Checksum
     * @brief 바이트열의 체크섬입니다(전부 static).
     */
    struct Checksum
    {
        /** @brief 임의의 바이너리 버퍼에 대한 IEEE 802.3 CRC32 체크섬입니다. 빈 입력은 0 입니다. */
        [[nodiscard]] static constexpr uint32 crc32( const void* pData, const size_t length ) noexcept
        {
            if ( pData == nullptr || length == 0 )
                return 0;
            const uint8* pBytes = static_cast<const uint8*>( pData );
            uint32       crc    = 0xFFFFFFFFu;
            for ( size_t byteIndex = 0; byteIndex < length; ++byteIndex )
            {
                crc = ( crc >> 8 ) ^ kCRC32Table._arr[( crc ^ pBytes[byteIndex] ) & 0xFFu];
            }
            return ~crc;
        }

    private:
        static constexpr CRC32Table kCRC32Table = CRC32Table::make();
    };
} // namespace sw
