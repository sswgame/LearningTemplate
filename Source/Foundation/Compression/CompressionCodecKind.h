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
        None   = 0,   ///< 무압축(그대로 복사)
        RLE    = 1,   ///< 빠른 바이트 단위 RLE
        LZ4    = 2,   ///< LZ4. 해제가 가장 빠르다(로딩 시간이 곧 해제 시간인 곳)
        Zstd   = 3,   ///< Zstandard. 결과가 가장 작다(배포물)
        Zlib   = 4,   ///< Deflate. 팩의 기본 코덱이다(`PackConfig`)
        Custom = 255, ///< 사용자 정의 코덱
    };

    /**
     * @brief 디스크 · 와이어 바이트와 `CompressionCodecKind` 를 오가는 정본입니다. 쓰는 쪽은 `toByte`, 읽는 쪽은 `tryFromByte` 하나로 판정한다.
     * @details 읽은 바이트를 열거로 그냥 캐스팅하면 열거자 밖 값(5 · 254)이 코덱 조회까지 흘러간다. 판정을 한 곳에 두어 열거자를 더하면 -Wswitch 가 여기만 가리킨다.
     */
    struct CompressionCodecKindInfo
    {
        static constexpr int32 kMaxLZ4Level  = 12; ///< LZ4 HC 의 가장 높은 레벨(`LZ4HC_CLEVEL_MAX`, 코덱 TU 가 `static_assert` 로 맞춘다)
        static constexpr int32 kMaxZstdLevel = 22; ///< `ZSTD_maxCLevel()`(함수라 `CompressionCodecInfo::registerAll` 이 Debug 단언으로 맞춘다)
        static constexpr int32 kMaxZlibLevel = 9;  ///< `Z_BEST_COMPRESSION`. 10 이상은 `deflateInit` 이 `Z_STREAM_ERROR` 로 거절한다

        static constexpr uint8 toByte( CompressionCodecKind kind ) { return static_cast<uint8>( kind ); }

        /**
         * @brief @p level 이 @p kind 코덱에 넘길 수 있는 압축 레벨인지 봅니다. 0 은 모든 코덱의 "기본" 이고 음수는 받지 않습니다.
         * @details 레벨을 쓰지 않는 코덱(None · RLE)은 0 만 받고, 사용자 코덱(Custom)은 코덱이 스스로 거절하므로 막지 않는다. 설정 검사(`PackCompressionSettings::validate`)와
         *          팩 쓰기 입구(`PackStreamWriter::open`)가 이 판정 하나를 쓴다. 쿠킹이 한참 돈 뒤 블록 압축에서 지지 않게 하려는 것이다.
         */
        [[nodiscard]] static constexpr bool isLevelSupported( CompressionCodecKind kind, int32 level )
        {
            if ( level < 0 )
                return false;
            switch ( kind )
            {
                case CompressionCodecKind::None:
                case CompressionCodecKind::RLE:
                    return level == 0;
                case CompressionCodecKind::LZ4:
                    return level <= kMaxLZ4Level;
                case CompressionCodecKind::Zstd:
                    return level <= kMaxZstdLevel;
                case CompressionCodecKind::Zlib:
                    return level <= kMaxZlibLevel;
                case CompressionCodecKind::Custom:
                    return true;
            }
            return false;
        }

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
