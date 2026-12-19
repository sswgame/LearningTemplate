/**
 * @file GPUSpriteInstanceData.h
 * @brief 인스턴스마다 다른 스프라이트 값(UV 사각형, 색, 픽셀 스냅)을 셰이더 레이아웃 그대로 묶은 16바이트입니다.
 * @details 칸은 셰이더와 함께 컴파일하는 `Content/engine/shaders/instance_data.hlsli` 의 `SpriteInstanceData` 하나에 선언하고 이 형식이 물려받는다.
 *          셰이더에서 해석하는 함수는 `InstanceData::computeUvRect` 와 `InstanceData::computeTint` 입니다. 이 값은 `GPUInstance::_sprite` 에 그대로 실립니다.
 *          메시 컴포넌트와 인스턴스 배치 항목은 담기 전 값(`InstanceSpriteFrame`)을 들고, 렌더러의 인스턴스 수집(`GPUSceneBuilder`)이 `make` 로 담습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Presentation/InstanceSpriteFrame.h"

#include "instance_data.hlsli"

namespace sw
{
    /**
     * @struct GPUSpriteInstanceData
     * @brief 인스턴스 하나의 아틀라스 프레임(UV 사각형)과 색입니다. 기본값은 텍스처 전체, 흰색 불투명입니다.
     * @details 머티리얼 인스턴스가 아니라 인스턴스에 싣는 이유: 배치 키는 머티리얼 인스턴스입니다. 프레임마다 바뀌는 아틀라스 프레임과
     *          페이드 알파를 인스턴스 파라미터로 바꾸면 스프라이트마다 인스턴스가 생겨 배치가 하나씩 갈립니다. 여기 실으면 같은 텍스처의
     *          스프라이트는 프레임과 색이 달라도 한 드로우입니다(언리얼의 Custom Primitive Data, 유니티의 MaterialPropertyBlock 에 해당합니다).
     *
     *          UV 사각형은 꼭짓점 둘로 담습니다: 사각형의 왼쪽 위가 읽는 `_uvStart` 와 오른쪽 아래가 읽는 `_uvEnd`(각각 unorm16 둘).
     *          (u, v, 폭, 높이) 그대로가 아니라 꼭짓점으로 담는 것은 뒤집기 때문입니다. 폭이 음수인 프레임(좌우 반전)이 그대로 들어갑니다.
     *          대신 꼭짓점은 [0, 1] 로 제한됩니다(아틀라스 안의 사각형이 이 값의 역할이고, 반복 타일링은 머티리얼 uvRect 의 역할입니다).
     *          unorm16 은 4096 텍셀 아틀라스에서 텍셀의 1/16 보다 촘촘합니다. 색은 RGBA8 입니다.
     */
    struct GPUSpriteInstanceData : shadermath::SpriteInstanceData
    {
        // 칸(_uvStart · _uvEnd · _tint · _pixelSnap)은 물려받는다. 픽셀 스냅 단위는 픽셀 퍼펙트 카메라(`PixelPerfectCameraComponent`)가 정하고
        // 메시 컴포넌트가 보관한다(`InstanceSpriteFrame::_pixelSnap`, 유니티 Pixel Perfect Camera 의 Pixel Snapping).

        /**
         * @brief (u, v, 폭, 높이) 사각형과 색으로 만듭니다. 머티리얼 uvRect 와 같은 형식입니다.
         * @details 꼭짓점 (u, v) 와 (u + 폭, v + 높이) 를 [0, 1] 로 제한해 담고, 색은 [0, 1] 로 제한해 8비트로 담습니다.
         */
        static GPUSpriteInstanceData make( const float4& uvRect, const float4& tint )
        {
            GPUSpriteInstanceData data{};
            data._uvStart = makeUnorm16x2( uvRect._x, uvRect._y );
            data._uvEnd   = makeUnorm16x2( uvRect._x + uvRect._z, uvRect._y + uvRect._w );
            data._tint    = makeRGBA8( tint );
            return data;
        }

        /** @brief 담기 전 값 하나(프레임 · 색 · 스냅 단위)를 담습니다(렌더러의 인스턴스 수집이 부른다). */
        static GPUSpriteInstanceData make( const InstanceSpriteFrame& frame )
        {
            GPUSpriteInstanceData data = make( frame._uvRect, frame._tint );
            data._pixelSnap            = frame._pixelSnap;
            return data;
        }

        /** @brief 실수 둘을 [0, 1] 로 제한해 unorm16 둘로 담습니다(x 가 하위 16비트). HLSL `InstanceData::unpackUnorm16x2` 의 역입니다. */
        static uint32 makeUnorm16x2( float32 x, float32 y ) { return toWord( unorm16x2::fromFloat2( float2{ x, y } ) ); }

        /** @brief 색을 [0, 1] 로 제한해 RGBA8 로 담습니다(r 이 하위 바이트). 강조 색(`GPUInstanceHighlight::pack`)도 이것으로 담는다. */
        static uint32 makeRGBA8( const float4& color ) { return toWord( unorm8x4::fromFloat4( color ) ); }

        /** @brief 4 바이트 묶음을 그대로 단어 하나로 옮깁니다. 묶음은 성분 순서대로 놓여 리틀 엔디언에서 첫 성분이 하위 바이트다. */
        template <typename TPacked>
        static uint32 toWord( const TPacked& packed )
        {
            static_assert( sizeof( TPacked ) == sizeof( uint32 ), "단어 하나에 담는 묶음이어야 한다" );
            uint32 word{ 0 };
            Memory::copy( &word, &packed, sizeof( word ) );
            return word;
        }

        /** @brief 필드가 모두 같으면 true 입니다(스냅 단위는 비트로 비교합니다). */
        bool operator==( const GPUSpriteInstanceData& other ) const
        {
            return _uvStart == other._uvStart && _uvEnd == other._uvEnd && _tint == other._tint &&
                   Memory::compare( &_pixelSnap, &other._pixelSnap, sizeof( _pixelSnap ) ) == 0;
        }
        /** @brief operator== 의 부정입니다. */
        bool operator!=( const GPUSpriteInstanceData& other ) const { return ( *this == other ) == false; }
    };
    static_assert( sizeof( GPUSpriteInstanceData ) == sizeof( shadermath::SpriteInstanceData ), "GPUSpriteInstanceData must not add fields to the shared SpriteInstanceData" );
} // namespace sw
