/**
 * @file PrimitiveRenderFlags.h
 * @brief 그릴 것 하나가 어느 패스 · 렌더 레이어 · 조명 채널에 드는지의 값입니다. 데이터 정의(외형 부품)가 컴포넌트 헤더 없이 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 그릴 것 하나가 어느 패스 · 렌더 레이어에서 보이고 어느 조명 채널의 빛을 받는지입니다(언리얼 UPrimitiveComponent 의 CastShadow · bRenderInMainPass · bHiddenInSceneCapture · LightingChannels,
     *        유니티 Renderer 의 ShadowCastingMode · renderingLayerMask).
     * @details 레지스트리에 드는 두 길(메시 컴포넌트, 인스턴스 배치)이 같은 형식을 들고, 빌더는 두 길 모두 이 값으로 `GPUInstance::_instanceFlags` 를 만든다.
     *          배치는 주인을 정할 때 이 값을 함께 받는다(`MeshInstanceBatch::setOwnerComponent`). 배치를 드는 컴포넌트가 이 값을 빠뜨리면 컴파일이 멈춘다.
     *          메인 패스를 끄고 그림자를 켜면 그림자만 드리운다(유니티 ShadowsOnly).
     *          렌더 레이어는 카메라 쪽 거르기이고 조명 채널은 빛 쪽 거르기라 칸이 따로다(언리얼 · 유니티 HDRP 도 나눈다). 카메라 레이어 4 이상에 둔 물체도 채널 0 의 빛을 받는다.
     */
    REFLECT()
    struct SW_API PrimitiveRenderFlags
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Draw into shadow maps" )
        bool _bCastShadow{ true };
        PROPERTY( Tooltip = "Draw in scene views; off with Cast Shadow on draws only the shadow" )
        bool _bRenderInMainPass{ true };
        PROPERTY( Tooltip = "Draw in render texture views (CCTV, mirrors)" )
        bool _bRenderInCapture{ true };
        /** @brief 든 렌더 레이어입니다(비트 n = 레이어 n, 기본은 레이어 0). 카메라의 `CameraRenderOutput::_renderLayerMask` 와 겹치는 뷰에서만 그린다. */
        PROPERTY( Tooltip = "Render layers (bit n = layer n, layers 0..23); drawn only in views whose camera sees one of them" )
        uint32 _renderLayerMask{ 1u };
        /**
         * @brief 받는 조명 채널입니다(비트 n = 채널 n, 채널 0..3, 기본은 채널 0). 빛의 `LightComponent::_lightingChannels` 와 겹치는 빛만 이것을 비추고, 그 빛의 그림자에만 드리운다.
         * @details 넷인 까닭은 디퍼드 G버퍼가 받는 쪽 비트를 넷만 싣기 때문이다(언리얼 LightingChannels 는 셋). 넘는 비트는 빌더가 오류를 남기고 버린다(`GPUSceneBuilder::makeInstanceFlags`).
         */
        PROPERTY( Tooltip = "Lighting channels (bit n = channel n, channels 0..3); lit and shadowed only by lights whose channels overlap" )
        uint32 _lightingChannels{ 1u };

        bool operator==( const PrimitiveRenderFlags& other ) const
        {
            return _bCastShadow == other._bCastShadow && _bRenderInMainPass == other._bRenderInMainPass && _bRenderInCapture == other._bRenderInCapture &&
                   _renderLayerMask == other._renderLayerMask && _lightingChannels == other._lightingChannels;
        }
        bool operator!=( const PrimitiveRenderFlags& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw
