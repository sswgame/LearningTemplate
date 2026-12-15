/**
 * @file ImageSample.h
 * @brief CPU 에서 텍셀 격자를 읽는 쌍선형 샘플입니다. 텍셀 형식 · 배치(행 우선 배열 · 큐브 면 · 밉 구간)는 부르는 쪽이 텍셀 접근 함수로 준다.
 * @details 하늘 대기 표와 반사 프로브 · 팔면체 복사 맵이 이 한 벌을 쓴다. 언리얼 `FImageUtils` · 유니티 `Texture2D.GetPixelBilinear` 자리이고, 주소 방식은 GPU 샘플러의 clamp 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @brief 텍셀 격자 샘플 함수 모음입니다. */
    struct ImageSample
    {
        /**
         * @brief 픽셀 좌표(@p pixelX, @p pixelY — 텍셀 중심이 정수, uv 로는 `u * 너비 - 0.5`)를 가장자리에서 잘라 쌍선형으로 읽습니다.
         * @param texelAt `( uint32 x, uint32 y )` 로 텍셀을 주는 함수입니다. 결과 형식은 `* float32` 와 `+` 가 되는 값(float3 · float4)이다
         * @details 빈 격자(너비나 높이 0)는 읽을 텍셀이 없으므로 단언한다. 그대로 두면 `width - 1u` 가 감겨 @p texelAt 이 범위 밖 좌표로 불린다.
         */
        template <typename TTexelAt>
        [[nodiscard]] static auto sampleBilinearClamped( uint32 width, uint32 height, float32 pixelX, float32 pixelY, const TTexelAt& texelAt )
        {
            SW_ASSERT( width > 0u && height > 0u );
            const float32 clampedX = MathUtil::clamp( pixelX, 0.0f, static_cast<float32>( width - 1u ) );
            const float32 clampedY = MathUtil::clamp( pixelY, 0.0f, static_cast<float32>( height - 1u ) );
            const uint32  x0       = MathUtil::floorToIntClamped<uint32>( clampedX, 0u, width - 1u ); // NaN 은 clamp 를 지나온다. 정수 변환 전에 끝 칸으로 접는다
            const uint32  y0       = MathUtil::floorToIntClamped<uint32>( clampedY, 0u, height - 1u );
            const uint32  x1       = MathUtil::min( x0 + 1u, width - 1u );
            const uint32  y1       = MathUtil::min( y0 + 1u, height - 1u );
            const float32 blendX   = clampedX - static_cast<float32>( x0 );
            const float32 blendY   = clampedY - static_cast<float32>( y0 );
            const auto    top      = texelAt( x0, y0 ) * ( 1.0f - blendX ) + texelAt( x1, y0 ) * blendX;
            const auto    low      = texelAt( x0, y1 ) * ( 1.0f - blendX ) + texelAt( x1, y1 ) * blendX;
            return top * ( 1.0f - blendY ) + low * blendY;
        }
    };
} // namespace sw
