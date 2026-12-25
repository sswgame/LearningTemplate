/**
 * @file GPUSpriteInstanceData.h
 * @brief 인스턴스마다 다른 스프라이트 값(UV 사각형, 색, 픽셀 스냅)을 셰이더 레이아웃 그대로 묶은 16바이트입니다.
 * @details 칸은 셰이더와 함께 컴파일하는 `Content/engine/resource/shaders/shared/instance/instance_data.hlsli` 의 `SpriteInstanceData` 하나에 선언하고 이 형식이 물려받는다.
 *          셰이더에서 해석하는 함수는 `InstanceData::computeUvRect` 와 `InstanceData::computeTint` 입니다. 이 값은 `GPUInstance::_sprite` 에 그대로 실립니다.
 *          메시 컴포넌트와 인스턴스 배치 항목은 담기 전 값(`InstanceSpriteFrame`)을 들고, 렌더러의 인스턴스 수집(`GPUSceneBuilder`)이 `make` 로 담습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Renderer/Interface/InstanceSpriteFrame.h"

#include "shared/instance/instance_data.hlsli"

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
            data._uvStart = PackUtil::packUnorm16x2( float2{ uvRect._x, uvRect._y } ); // HLSL `InstanceData::unpackUnorm16x2` 의 역
            data._uvEnd   = PackUtil::packUnorm16x2( float2{ uvRect._x + uvRect._z, uvRect._y + uvRect._w } );
            data._tint    = PackUtil::packUnorm8x4( tint );
            return data;
        }

        /** @brief 담기 전 값 하나(프레임 · 색 · 스냅 단위)를 담습니다(렌더러의 인스턴스 수집이 부른다). */
        static GPUSpriteInstanceData make( const InstanceSpriteFrame& frame )
        {
            GPUSpriteInstanceData data = make( frame._uvRect, frame._tint );
            data._pixelSnap            = frame._pixelSnap;
            return data;
        }

        /** @brief 담긴 UV 사각형 (u, v, 폭, 높이) 입니다. 셰이더 `InstanceData::computeUvRect` 와 같은 값입니다(양자화 뒤). */
        float4 getUVRect() const
        {
            const float2 start = PackUtil::unpackUnorm16x2( _uvStart );
            const float2 end   = PackUtil::unpackUnorm16x2( _uvEnd );
            return float4{ start._x, start._y, end._x - start._x, end._y - start._y };
        }

        /** @brief 담긴 색입니다. 셰이더 `InstanceData::computeTint` 와 같은 값입니다(양자화 뒤). */
        float4 getTint() const { return PackUtil::unpackUnorm8x4( _tint ); }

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
