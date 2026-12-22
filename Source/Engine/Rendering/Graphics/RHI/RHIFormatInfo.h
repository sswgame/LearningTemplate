/**
 * @file RHIFormatInfo.h
 * @brief RHIFormat 하나의 사실(블록 · 렌더 가능 · 깊이 · 실수 · sRGB 짝)을 적은 공통 표입니다. 백엔드 표도 같은 `makeKeyedEnumTable` 로 적습니다.
 * @details 형식 하나를 더할 때 공통 지식은 이 표 한 줄이고, 백엔드는 자기 표 한 줄씩이다(GL · Vulkan · DXGI). 표는 줄마다 열거자를 적는 `makeKeyedEnumTable` 이라
 *          빠뜨림과 칸 밀림이 컴파일 오류다. 언리얼 `GPixelFormats`(형식마다 블록 · 바이트 · 플랫폼 형식 한 줄)와 같은 모양이다(기억).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"

namespace sw
{
    /**
     * @struct RHIFormatBlockInfo
     * @brief 포맷의 저장 단위입니다. 비압축은 1x1 블록에 픽셀 바이트이고, BC 는 4x4 블록에 8바이트 또는 16바이트입니다.
     */
    struct RHIFormatBlockInfo
    {
        uint32 _blockWidth{ 1 };
        uint32 _blockHeight{ 1 };
        uint32 _blockBytes{ 0 }; ///< 0이면 업로드와 읽기 대상이 아니다(깊이, Unknown).
    };
} // namespace sw

namespace sw
{
    /**
     * @brief RHIFormat 하나의 공통 사실입니다. `RHIFormatInfoTable` 이 유일한 원본입니다.
     * @details 포맷 값으로 묻는 조회 · 판정(블록 · 렌더 가능 · 깊이 · 실수)도 이 형식의 정적 함수다. 언리얼 `GPixelFormats` 조회 · `IsBlockCompressedFormat` 자리다.
     *          표가 이 형식 뒤에 있어 몸통은 표 뒤에 둔다.
     */
    struct RHIFormatInfo
    {
        RHIFormatBlockInfo _block;
        uint8              _channelCount;                         ///< 저장 채널 수(깊이 · 스텐실도 센다). Unknown 은 0 이다
        uint8              _bRenderable : 1;                      ///< 렌더 타깃 · 깊이 첨부로 만들 수 있다. 다섯 백엔드가 모두 보장하는 포맷만이다(블록 압축 · Unknown 은 안 된다. R32G32B32_FLOAT 는 D3D11 · D3D12 · Vulkan 모두 선택 사항이라 뺀다)
        uint8              _bDepth      : 1;                      ///< 깊이 포맷이다
        uint8              _bFloatTexel : 1;                      ///< 텍셀이 비압축 실수다(NaN 검사가 훑을 수 있다)
        uint8              _bSRGB       : 1;                      ///< 샘플러가 sRGB 에서 선형으로 풀어 읽는다. 렌더 타깃으로 만들지 않는다(출력 sRGB 인코딩은 쓰지 않는다)
        RHIFormat          _colorSpacePair{ RHIFormat::Unknown }; ///< 같은 바이트의 다른 색 공간 형식(선형 ↔ sRGB). 짝이 없으면 Unknown 이다

        /** @brief 포맷의 블록 정보를 반환합니다. 다섯 백엔드가 밉 크기와 행 바이트를 같은 규칙으로 계산하게 하는 유일한 원본입니다. */
        [[nodiscard]] static constexpr RHIFormatBlockInfo getBlockInfo( RHIFormat format );

        /** @brief 블록 압축 포맷인지 확인합니다. */
        [[nodiscard]] static constexpr bool isBlockCompressed( RHIFormat format );

        /** @brief 렌더 타깃(컬러 첨부) 또는 깊이 첨부로 만들 수 있는 포맷인지 확인합니다. 다섯 백엔드가 모두 보장하는 포맷만 true 입니다. */
        [[nodiscard]] static constexpr bool isRenderable( RHIFormat format );

        /** @brief 깊이 포맷인지 확인합니다. */
        [[nodiscard]] static constexpr bool isDepth( RHIFormat format );

        /** @brief 텍셀이 비압축 실수인 포맷인지 확인합니다. */
        [[nodiscard]] static constexpr bool isFloatTexel( RHIFormat format );

        /** @brief 비압축 컬러 포맷의 픽셀당 바이트를 반환합니다. 압축, 깊이, Unknown 은 0 입니다. */
        [[nodiscard]] static constexpr uint32 getBytesPerPixel( RHIFormat format );

        /** @brief 저장 채널 수입니다(블록 압축도 풀린 텍셀의 채널 수). Unknown 은 0 입니다. */
        [[nodiscard]] static constexpr uint32 getChannelCount( RHIFormat format );

        /** @brief 샘플러가 sRGB 에서 선형으로 풀어 읽는 형식인지 확인합니다. */
        [[nodiscard]] static constexpr bool isSRGB( RHIFormat format );

        /** @brief @p format 과 바이트가 같은 선형 형식입니다. sRGB 가 아니면 그대로입니다. 블록 인코더 · 바이트 배치 판정이 씁니다. */
        [[nodiscard]] static constexpr RHIFormat toLinear( RHIFormat format );

        /**
         * @brief @p format 과 바이트가 같은 sRGB 형식입니다. 이미 sRGB 면 그대로이고, sRGB 짝이 없는 형식(BC4 · BC5 · BC6H · EAC · R8 · 실수 · 깊이)은 `nullopt` 입니다.
         * @details 짝이 없을 때 선형 형식으로 대신하지 않는다. 부른 쪽이 거절한다(임포트 규칙 읽기 · 쿠킹 변형).
         */
        [[nodiscard]] static optional<RHIFormat> toSRGB( RHIFormat format );

        /**
         * @brief 백엔드 형식 표 @p table 에서 네이티브 값 @p nativeValue 의 RHIFormat 을 찾습니다(역매핑). 없으면 `nullopt` 입니다.
         * @details 정방향 표 하나를 거꾸로 훑는다. 역방향 표를 따로 두면 형식을 더할 때 한쪽만 고친다. `Unknown` 행은 찾지 않는다(첨부 없음).
         */
        template <typename TRow, typename TNative>
        [[nodiscard]] static optional<RHIFormat> findOfNative( const EnumArray<RHIFormat, TRow>& table, TNative TRow::* pNativeField, TNative nativeValue );

        /**
         * @brief 백엔드 형식 표 @p table 이 sRGB 형식마다 선형 짝과 다른 네이티브 값을 적었는지 확인합니다. 선형 짝이 없는 백엔드(@p noneValue)는 sRGB 도 없어야 합니다.
         * @details 백엔드 표마다 static_assert 로 부른다. sRGB 줄에 선형 값을 적으면(샘플러가 풀지 않고 읽는다) 컴파일이 멈춘다.
         */
        template <typename TRow, typename TNative>
        [[nodiscard]] static constexpr bool isEverySRGBRowDistinct( const EnumArray<RHIFormat, TRow>& table, TNative TRow::* pNativeField, TNative noneValue );

        /**
         * @brief 표면이 줄 수 있는 형식 @p listAvailable 에서 스왑체인 형식을 고릅니다. 요청 → BGRA8 → RGBA8 → 표면의 첫 형식 순이고, 고를 것이 없으면 `nullopt`(생성 실패)입니다.
         * @details 고른 값이 곧 `getBackBufferFormat` 이 보고하는 값이다. 선호 형식이 없을 때 표면의 첫 형식을 쓰면서 RGBA8 이라고 보고하면 안 된다(R-8).
         *          @p listAvailable 은 백엔드가 RHIFormat 으로 역매핑한 것만 담는다(대응이 없는 표면 형식은 고를 수 없다). 언리얼 `FVulkanSwapChain` 과 같은 순서다.
         */
        [[nodiscard]] static optional<RHIFormat> pickSwapChainFormat( RHIFormat requested, span<const RHIFormat> listAvailable );
    };
} // namespace sw

namespace sw
{
    /** @brief 형식 공통 표입니다. 값 번호가 곧 행 번호입니다(`RHIFormat` 은 기존 번호를 바꾸지 않는다). */
    struct RHIFormatInfoTable
    {
        // 칸: 블록, 채널 수, 렌더 가능, 깊이, 실수, sRGB, 색 공간 짝(적지 않으면 Unknown).
        static constexpr auto kArrRow = makeKeyedEnumTable<RHIFormat, RHIFormatInfo>( {
            {       RHIFormat::R8G8B8A8_UNORM,    { { 1, 1, 4 }, 4, 1, 0, 0, 0, RHIFormat::R8G8B8A8_UNORM_SRGB }},
            {       RHIFormat::B8G8R8A8_UNORM,    { { 1, 1, 4 }, 4, 1, 0, 0, 0, RHIFormat::B8G8R8A8_UNORM_SRGB }},
            {   RHIFormat::R16G16B16A16_FLOAT,                                    { { 1, 1, 8 }, 4, 1, 0, 1, 0 }},
            {    RHIFormat::D24_UNORM_S8_UINT,                                    { { 1, 1, 0 }, 2, 1, 1, 0, 0 }},
            {      RHIFormat::R32G32B32_FLOAT,                                   { { 1, 1, 12 }, 3, 0, 0, 1, 0 }},
            {         RHIFormat::R32G32_FLOAT,                                    { { 1, 1, 8 }, 2, 1, 0, 1, 0 }},
            {            RHIFormat::R32_FLOAT,                                    { { 1, 1, 4 }, 1, 1, 0, 1, 0 }},
            {              RHIFormat::Unknown,                                    { { 1, 1, 0 }, 0, 0, 0, 0, 0 }},
            {            RHIFormat::BC1_UNORM,         { { 4, 4, 8 }, 4, 0, 0, 0, 0, RHIFormat::BC1_UNORM_SRGB }},
            {            RHIFormat::BC2_UNORM,        { { 4, 4, 16 }, 4, 0, 0, 0, 0, RHIFormat::BC2_UNORM_SRGB }},
            {            RHIFormat::BC3_UNORM,        { { 4, 4, 16 }, 4, 0, 0, 0, 0, RHIFormat::BC3_UNORM_SRGB }},
            {            RHIFormat::BC4_UNORM,                                    { { 4, 4, 8 }, 1, 0, 0, 0, 0 }},
            {            RHIFormat::BC5_UNORM,                                   { { 4, 4, 16 }, 2, 0, 0, 0, 0 }},
            {            RHIFormat::BC7_UNORM,        { { 4, 4, 16 }, 4, 0, 0, 0, 0, RHIFormat::BC7_UNORM_SRGB }},
            {            RHIFormat::BC6H_UF16,                                   { { 4, 4, 16 }, 3, 0, 0, 0, 0 }},
            {             RHIFormat::R8_UNORM,                                    { { 1, 1, 1 }, 1, 1, 0, 0, 0 }},
            {         RHIFormat::R16G16_SNORM,                                    { { 1, 1, 4 }, 2, 1, 0, 0, 0 }},
            {       RHIFormat::ASTC_4x4_UNORM,   { { 4, 4, 16 }, 4, 0, 0, 0, 0, RHIFormat::ASTC_4x4_UNORM_SRGB }},
            {     RHIFormat::ETC2_RGBA8_UNORM, { { 4, 4, 16 }, 4, 0, 0, 0, 0, RHIFormat::ETC2_RGBA8_UNORM_SRGB }},
            {        RHIFormat::EAC_R11_UNORM,                                    { { 4, 4, 8 }, 1, 0, 0, 0, 0 }},
            {       RHIFormat::EAC_RG11_UNORM,                                   { { 4, 4, 16 }, 2, 0, 0, 0, 0 }},
            {   RHIFormat::R32G32B32A32_FLOAT,                                   { { 1, 1, 16 }, 4, 0, 0, 1, 0 }},
            {         RHIFormat::R16G16_FLOAT,                                    { { 1, 1, 4 }, 2, 1, 0, 1, 0 }},
            {    RHIFormat::R10G10B10A2_UNORM,                                    { { 1, 1, 4 }, 4, 1, 0, 0, 0 }},
            {  RHIFormat::R8G8B8A8_UNORM_SRGB,         { { 1, 1, 4 }, 4, 0, 0, 0, 1, RHIFormat::R8G8B8A8_UNORM }},
            {  RHIFormat::B8G8R8A8_UNORM_SRGB,         { { 1, 1, 4 }, 4, 0, 0, 0, 1, RHIFormat::B8G8R8A8_UNORM }},
            {       RHIFormat::BC1_UNORM_SRGB,              { { 4, 4, 8 }, 4, 0, 0, 0, 1, RHIFormat::BC1_UNORM }},
            {       RHIFormat::BC2_UNORM_SRGB,             { { 4, 4, 16 }, 4, 0, 0, 0, 1, RHIFormat::BC2_UNORM }},
            {       RHIFormat::BC3_UNORM_SRGB,             { { 4, 4, 16 }, 4, 0, 0, 0, 1, RHIFormat::BC3_UNORM }},
            {       RHIFormat::BC7_UNORM_SRGB,             { { 4, 4, 16 }, 4, 0, 0, 0, 1, RHIFormat::BC7_UNORM }},
            {  RHIFormat::ASTC_4x4_UNORM_SRGB,        { { 4, 4, 16 }, 4, 0, 0, 0, 1, RHIFormat::ASTC_4x4_UNORM }},
            {RHIFormat::ETC2_RGBA8_UNORM_SRGB,      { { 4, 4, 16 }, 4, 0, 0, 0, 1, RHIFormat::ETC2_RGBA8_UNORM }},
        } );

        /** @brief 짝이 있는 줄은 서로를 가리키고, 한쪽만 sRGB 이며, 블록이 같은지입니다. */
        static constexpr bool isEveryColorSpacePairMirrored()
        {
            for ( const RHIFormat format : EnumRange<RHIFormat>{} )
            {
                const RHIFormatInfo& row = kArrRow[format];
                if ( row._colorSpacePair == RHIFormat::Unknown )
                {
                    if ( row._bSRGB != 0 )
                        return false; // sRGB 형식에는 선형 짝이 늘 있다
                    continue;
                }
                const RHIFormatInfo& pair            = kArrRow[row._colorSpacePair];
                const bool           bSameBlock      = row._block._blockWidth == pair._block._blockWidth && row._block._blockHeight == pair._block._blockHeight && row._block._blockBytes == pair._block._blockBytes;
                const bool           bPairMismatch   = pair._colorSpacePair != format || row._bSRGB == pair._bSRGB || bSameBlock == false;
                const bool           bRenderableSRGB = row._bSRGB != 0 && row._bRenderable != 0;
                if ( bPairMismatch || bRenderableSRGB )
                    return false;
            }
            return true;
        }

        /** @brief 포맷의 행입니다. 범위 밖 값이면 `Unknown` 행입니다. */
        static constexpr const RHIFormatInfo& find( RHIFormat format )
        {
            return format < RHIFormat::Count ? kArrRow[format] : kArrRow[RHIFormat::Unknown];
        }
    };
    static_assert( RHIFormatInfoTable::isEveryColorSpacePairMirrored(), "RHIFormatInfoTable: a color space pair must point back, differ only in sRGB, share the block and leave the sRGB side non-renderable" );
} // namespace sw

namespace sw
{
    constexpr RHIFormatBlockInfo RHIFormatInfo::getBlockInfo( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._block;
    }

    constexpr bool RHIFormatInfo::isBlockCompressed( RHIFormat format )
    {
        return getBlockInfo( format )._blockWidth > 1;
    }

    constexpr bool RHIFormatInfo::isRenderable( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._bRenderable != 0;
    }

    constexpr bool RHIFormatInfo::isDepth( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._bDepth != 0;
    }

    constexpr bool RHIFormatInfo::isFloatTexel( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._bFloatTexel != 0;
    }

    constexpr uint32 RHIFormatInfo::getBytesPerPixel( RHIFormat format )
    {
        const RHIFormatBlockInfo info = getBlockInfo( format );
        return info._blockWidth == 1 ? info._blockBytes : 0;
    }

    constexpr uint32 RHIFormatInfo::getChannelCount( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._channelCount;
    }

    constexpr bool RHIFormatInfo::isSRGB( RHIFormat format )
    {
        return RHIFormatInfoTable::find( format )._bSRGB != 0;
    }

    constexpr RHIFormat RHIFormatInfo::toLinear( RHIFormat format )
    {
        return isSRGB( format ) ? RHIFormatInfoTable::find( format )._colorSpacePair : format;
    }

    inline optional<RHIFormat> RHIFormatInfo::toSRGB( RHIFormat format )
    {
        if ( isSRGB( format ) )
            return format;
        const RHIFormat pair = RHIFormatInfoTable::find( format )._colorSpacePair;
        if ( pair == RHIFormat::Unknown )
            return nullopt;
        return pair;
    }

    template <typename TRow, typename TNative>
    optional<RHIFormat> RHIFormatInfo::findOfNative( const EnumArray<RHIFormat, TRow>& table, TNative TRow::* pNativeField, TNative nativeValue )
    {
        for ( const RHIFormat format : EnumRange<RHIFormat>{} )
        {
            if ( format != RHIFormat::Unknown && table[format].*pNativeField == nativeValue )
                return format;
        }
        return nullopt;
    }

    template <typename TRow, typename TNative>
    constexpr bool RHIFormatInfo::isEverySRGBRowDistinct( const EnumArray<RHIFormat, TRow>& table, TNative TRow::* pNativeField, TNative noneValue )
    {
        for ( const RHIFormat format : EnumRange<RHIFormat>{} )
        {
            if ( isSRGB( format ) == false )
                continue;
            const TNative srgb   = table[format].*pNativeField;
            const TNative linear = table[toLinear( format )].*pNativeField;
            if ( linear == noneValue ? srgb != noneValue : ( srgb == noneValue || srgb == linear ) )
                return false;
        }
        return true;
    }

    inline optional<RHIFormat> RHIFormatInfo::pickSwapChainFormat( RHIFormat requested, span<const RHIFormat> listAvailable )
    {
        const RHIFormat arrPreferred[] = { requested, RHIFormat::B8G8R8A8_UNORM, RHIFormat::R8G8B8A8_UNORM };
        for ( const RHIFormat preferred : arrPreferred )
        {
            if ( VectorUtil::contains( listAvailable, preferred ) )
                return preferred;
        }
        const RHIFormat* pColor = VectorUtil::findIf( listAvailable, []( const RHIFormat available )
        { return isRenderable( available ) && isDepth( available ) == false; } );
        return pColor != nullptr ? optional<RHIFormat>{ *pColor } : nullopt;
    }
} // namespace sw
