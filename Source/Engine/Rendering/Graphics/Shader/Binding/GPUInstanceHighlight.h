/**
 * @file GPUInstanceHighlight.h
 * @brief 인스턴스 강조(상호작용 외곽선 · 감각 모드 · 가려진 실루엣)를 셰이더 레이아웃 그대로 담는 32비트 값입니다.
 * @details HLSL 쪽은 `Content/engine/resource/shaders/shared/instance/instance_data.hlsli` 의 `highlight` 이고, 읽는 셰이더는 `highlight_outline.hlsl` 입니다.
 *          컴포넌트 층(Object)이 렌더러(Renderer)를 include 할 수 없어 `GPUSpriteInstanceData` 처럼 렌더러 아래의 계약 폴더에 둡니다.
 *          배치 키가 아니라 인스턴스 내용이라, 강조를 켜고 꺼도 배치를 다시 나누지 않고 그 인스턴스만 다시 올라갑니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"

#include "shared/binding/binding_slots.hlsli"

namespace sw
{
    // 방식(`InstanceHighlightStyle`)은 표현 폴더에 있다 — 게임 코드가 GPU 칸을 모르고 강조를 정한다(`Engine/Rendering/Renderer/Interface/InstanceHighlight.h`).

    /**
     * @struct GPUInstanceHighlight
     * @brief 하위 3 바이트가 색(RGB8, r 이 하위), 비트 24~26 이 방식(`InstanceHighlightStyle`), 비트 27~31 이 불투명도(0~31)입니다. 0 이면 강조가 없습니다.
     */
    struct GPUInstanceHighlight
    {
        // 비트 자리는 셰이더와 같은 값이다(binding_slots.hlsli SW_HIGHLIGHT_STYLE_SHIFT · SW_HIGHLIGHT_OPACITY_*). 값은 hlsli 한 곳에만 적는다.
        static constexpr uint32 kStyleShift   = SW_HIGHLIGHT_STYLE_SHIFT;
        static constexpr uint32 kStyleMask    = SW_HIGHLIGHT_STYLE_MASK;
        static constexpr uint32 kOpacityShift = SW_HIGHLIGHT_OPACITY_SHIFT;
        static constexpr uint32 kOpacityMax   = SW_HIGHLIGHT_OPACITY_MAX; ///< 5 비트
        static_assert( static_cast<uint32>( InstanceHighlightStyle::OccludedOutline ) <= kStyleMask, "the highlight style must fit its 3 bits" );
        // 방식 값은 셰이더가 같은 수로 읽는다(binding_slots.hlsli SW_HIGHLIGHT_STYLE_*).
        static_assert( static_cast<uint32>( InstanceHighlightStyle::None ) == SW_HIGHLIGHT_STYLE_NONE, "강조 방식 None 이 셰이더 값과 다르다" );
        static_assert( static_cast<uint32>( InstanceHighlightStyle::Outline ) == SW_HIGHLIGHT_STYLE_OUTLINE, "강조 방식 Outline 이 셰이더 값과 다르다" );
        static_assert( static_cast<uint32>( InstanceHighlightStyle::Sense ) == SW_HIGHLIGHT_STYLE_SENSE, "강조 방식 Sense 가 셰이더 값과 다르다" );
        static_assert( static_cast<uint32>( InstanceHighlightStyle::OccludedFill ) == SW_HIGHLIGHT_STYLE_OCCLUDED_FILL, "강조 방식 OccludedFill 이 셰이더 값과 다르다" );
        static_assert( static_cast<uint32>( InstanceHighlightStyle::OccludedOutline ) == SW_HIGHLIGHT_STYLE_OCCLUDED_OUTLINE, "강조 방식 OccludedOutline 이 셰이더 값과 다르다" );

        /** @brief 방식 · 색 · 불투명도로 담습니다. 방식이 None 이면 색과 무관하게 0 입니다. */
        static uint32 pack( InstanceHighlightStyle style, const float3& color, float32 opacity = 1.0f )
        {
            if ( style == InstanceHighlightStyle::None )
                return 0u;
            const uint32  rgb     = PackUtil::packUnorm8x4( float4{ color, 0.0f } );             // 알파 바이트는 0 이고 방식 · 불투명도가 덮는다
            const float32 clamped = opacity > 0.0f ? ( opacity < 1.0f ? opacity : 1.0f ) : 0.0f; // NaN 은 0 이다
            const uint32  alpha   = MathUtil::roundToInt<uint32>( clamped * static_cast<float32>( kOpacityMax ) );
            return rgb | ( static_cast<uint32>( style ) << kStyleShift ) | ( alpha << kOpacityShift );
        }
        /** @brief 강조 하나를 담습니다(렌더러의 인스턴스 수집이 부른다). */
        static uint32 pack( const InstanceHighlight& highlight ) { return pack( highlight._style, highlight._color, highlight._opacity ); }
        /** @brief 담긴 방식입니다. */
        static InstanceHighlightStyle getStyle( uint32 packed ) { return static_cast<InstanceHighlightStyle>( ( packed >> kStyleShift ) & kStyleMask ); }
        /** @brief 담긴 불투명도(0~1)입니다. */
        static float32 getOpacity( uint32 packed ) { return static_cast<float32>( packed >> kOpacityShift ) / static_cast<float32>( kOpacityMax ); }
    };
} // namespace sw
