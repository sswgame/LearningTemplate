/**
 * @file CompressionCodecKind.h
 * @brief 압축 코덱의 식별자입니다. 코덱을 고르기만 하는 쪽(아카이브의 기본 인자 등)이 코덱 인터페이스(`ICompressionCodec.h`) 없이 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @enum CompressionCodecKind
     * @brief 지원하는 압축 코덱의 식별자입니다.
     * @details 스트림 헤더(`CompressionStream`) · 팩 헤더(`PackHeader::_compressionType`) · 네트워크 봉투 · 로컬 슬롯 봉투가 이 값을 그대로 디스크 · 와이어에 쓴다.
     *          그래서 값을 열거자마다 적고, 새 코덱은 `Custom` 앞 빈 값에 덧붙인다. 유니티도 압축 종류 하나(`CompressionType`)를 번들 · 빌드가 같이 쓴다.
     *          데이터(PackConfig `_codec`)는 이름으로 읽는다(`ENUM()`).
     */
    ENUM()
    enum class CompressionCodecKind : uint8
    {
        None   = 0,  ///< 무압축(그대로 복사)
        RLE    = 1,  ///< 빠른 바이트 단위 RLE
        LZ4    = 2,  ///< LZ4. 해제가 가장 빠르다(로딩 시간이 곧 해제 시간인 곳)
        Zstd   = 3,  ///< Zstandard. 결과가 가장 작다(배포물)
        Zlib   = 4,  ///< Deflate. 팩의 기본 코덱이다(`PackConfig`)
        Custom = 255 ///< 사용자 정의 코덱
    };

    /**
     * @brief 디스크 · 와이어 바이트와 `CompressionCodecKind` 를 오가는 정본입니다. 쓰는 쪽은 `toByte`, 읽는 쪽은 `tryFromByte` 하나로 판정한다.
     * @details 읽은 바이트를 열거로 그냥 캐스팅하면 열거자 밖 값(5 · 254)이 코덱 조회까지 흘러간다. 판정을 한 곳에 두어 열거자를 더하면 -Wswitch 가 여기만 가리킨다.
     */
    struct CompressionCodecKindInfo
    {
        static constexpr uint8 toByte( CompressionCodecKind kind ) { return static_cast<uint8>( kind ); }

        /** @brief @p value 가 열거자 하나면 @p outKind 에 담고 true, 아니면 false 입니다(코덱이 등록됐는지는 보지 않는다). */
        [[nodiscard]] static constexpr bool tryFromByte( uint8 value, CompressionCodecKind& outKind )
        {
            const CompressionCodecKind kind = static_cast<CompressionCodecKind>( value );
            switch ( kind )
            {
                case CompressionCodecKind::None:
                case CompressionCodecKind::RLE:
                case CompressionCodecKind::LZ4:
                case CompressionCodecKind::Zstd:
                case CompressionCodecKind::Zlib:
                case CompressionCodecKind::Custom:
                {
                    outKind = kind;
                    return true;
                }
            }
            return false;
        }
    };
} // namespace sw
