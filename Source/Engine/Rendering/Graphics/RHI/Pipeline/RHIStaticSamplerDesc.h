/**
 * @file RHIStaticSamplerDesc.h
 * @brief 정적 샘플러 세트(binding_slots.hlsli 4 의 SW_SAMPLER_*)를 백엔드와 무관하게 서술한 표입니다.
 * @details 표가 백엔드 넷(D3D11 · D3D12 · Vulkan · WebGPU)에 SW_SAMPLER_* 순서로 따로 있으면 한 곳만 줄 순서 · 값이 어긋나도 컴파일된다.
 *          표는 `StaticSampler` 열거자를 키로 여기 하나만 두고, 백엔드는 서술을 자기 API 값으로 바꾸기만 한다
 *          (언리얼 `FSamplerStateInitializerRHI` 를 백엔드가 네이티브 서술로 바꾸는 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 샘플러 필터입니다. 축소 · 확대 · 밉에 같은 필터를 쓴다(이방성은 선형 밉). */
    ENUM()
    enum class RHISamplerFilter : uint8
    {
        Point,
        Linear,
        Anisotropic,
        Count,
    };

    /** @brief 세 축(U · V · W)에 같이 쓰는 주소 모드입니다. */
    ENUM()
    enum class RHISamplerAddress : uint8
    {
        Wrap,
        Clamp,
        Mirror,
        Border, ///< 테두리 색은 투명 검정. WebGPU 에는 테두리 주소가 없어 끝 고정으로 바꾼다
        Count,
    };

    /**
     * @struct RHIStaticSamplerDesc
     * @brief 정적 샘플러 칸 하나의 서술입니다. LOD 범위는 밉 전체, 밉 바이어스는 0 이다.
     */
    struct RHIStaticSamplerDesc
    {
        RHISamplerFilter  _filter;
        RHISamplerAddress _address;
        uint8             _maxAnisotropy; ///< 이방성 필터가 아니면 1
        uint8             _bCompare : 1;  ///< 깊이 비교(LessEqual) 샘플러. 그림자 비교 칸(SW_SAMPLER_SHADOW_CMP) 하나뿐이다

        /** @brief 칸 @p samplerIndex(0..`shaderslot::kStaticSamplerCount`-1, 마지막 칸은 비교 샘플러)의 서술입니다. */
        [[nodiscard]] static constexpr const RHIStaticSamplerDesc& get( uint32 samplerIndex );
    };

    /** @brief 정적 샘플러 배열 칸(비교 샘플러 앞)의 서술입니다. 열거자 값이 셰이더 번호다(`StaticSampler` 의 static_assert). */
    inline constexpr auto kArrStaticSamplerDesc = EnumArray<StaticSampler, RHIStaticSamplerDesc>::makeKeyed( {
        {  StaticSampler::LinearWrap,      { RHISamplerFilter::Linear, RHISamplerAddress::Wrap, 1, 0 }},
        { StaticSampler::LinearClamp,     { RHISamplerFilter::Linear, RHISamplerAddress::Clamp, 1, 0 }},
        {   StaticSampler::PointWrap,       { RHISamplerFilter::Point, RHISamplerAddress::Wrap, 1, 0 }},
        {  StaticSampler::PointClamp,      { RHISamplerFilter::Point, RHISamplerAddress::Clamp, 1, 0 }},
        {StaticSampler::LinearMirror,    { RHISamplerFilter::Linear, RHISamplerAddress::Mirror, 1, 0 }},
        {   StaticSampler::AnisoWrap, { RHISamplerFilter::Anisotropic, RHISamplerAddress::Wrap, 8, 0 }},
        { StaticSampler::PointBorder,     { RHISamplerFilter::Point, RHISamplerAddress::Border, 1, 0 }},
    } );
    /** @brief 그림자 비교 샘플러(s7, SW_SAMPLER_SHADOW_CMP)의 서술입니다. 에뮬 백엔드(DX11 · WebGPU)는 깊이를 직접 비교해 이 칸을 만들지 않는다. */
    inline constexpr RHIStaticSamplerDesc kShadowCompareSamplerDesc{ RHISamplerFilter::Linear, RHISamplerAddress::Clamp, 1, 1 };
    static_assert( kArrStaticSamplerDesc.size() == shaderslot::kStaticSamplerArrayCount && shaderslot::kSamplerShadowCmp == shaderslot::kStaticSamplerArrayCount &&
                       shaderslot::kStaticSamplerCount == shaderslot::kStaticSamplerArrayCount + 1,
                   "정적 샘플러 서술 표의 칸 수가 셰이더의 샘플러 수(SW_STATIC_SAMPLER_ARRAY_COUNT · SW_STATIC_SAMPLER_COUNT)와 다르다" );

    // 표가 서술 형식 뒤에 있어 정적 함수 몸통은 표 뒤에 둔다.
    constexpr const RHIStaticSamplerDesc& RHIStaticSamplerDesc::get( uint32 samplerIndex )
    {
        return samplerIndex == shaderslot::kSamplerShadowCmp ? kShadowCompareSamplerDesc : kArrStaticSamplerDesc[static_cast<StaticSampler>( samplerIndex )];
    }
} // namespace sw
