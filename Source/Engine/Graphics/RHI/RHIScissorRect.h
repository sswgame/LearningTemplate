/**
 * @file RHIScissorRect.h
 * @brief 공간 태그가 붙은 픽셀 사각형과 가위(scissor) 사각형입니다. RHI 서술체 묶음(`RHITypes.h`) 없이 이것만 쓰는 헤더가 include 하도록 따로 둡니다(캔버스 그리기 목록은 게임이 보는 헤더라 제 형식 `CanvasScissorRect` 를 둔다).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/RHISurfaceExtent.h"

namespace sw
{
    /**
     * @struct RHISurfaceRect
     * @brief @p Space 방향의 픽셀 사각형(왼쪽 위 원점)입니다. 다른 방향의 사각형과는 대입되지 않는다.
     * @details 미리 돌린 화면에 논리 방향으로 잡은 사각형은 `RHISurfaceRotation::mapLogicalRect` 를 거쳐야 실제 이미지 사각형이 된다.
     */
    template <RHISurfaceSpace Space>
    struct RHISurfaceRect
    {
        uint32 _x{ 0 };      ///< 왼쪽 위 X (px)
        uint32 _y{ 0 };      ///< 왼쪽 위 Y (px)
        uint32 _width{ 0 };  ///< 너비 (px). 0 이면 아무것도 그리지 않는다
        uint32 _height{ 0 }; ///< 높이 (px). 0 이면 아무것도 그리지 않는다
    };
    /** @brief 사용자가 보는 방향의 사각형입니다(UI · 캔버스 클리핑). */
    using RHILogicalRect = RHISurfaceRect<RHISurfaceSpace::Logical>;
    /** @brief 대상 이미지 방향의 사각형입니다(텍스처 대상 · 스왑체인 이미지). */
    using RHIPhysicalRect = RHISurfaceRect<RHISurfaceSpace::Physical>;

    /**
     * @brief 가위 사각형입니다. 이 밖의 픽셀은 래스터라이저가 버린다. 단위는 대상 이미지 픽셀이고 원점은 왼쪽 위다(`RHIViewport` 와 같은 규약).
     * @details `IRHICommandList::setScissorRect` 로 설정한다. 실제 이미지 방향이라 논리 사각형(`RHILogicalRect`)은 `mapLogicalRect` 를 거쳐야 넘길 수 있다.
     *          Slate, Dear ImGui, Godot 도 사각 클리핑을 가위로 처리한다. 둥글거나 회전한 클리핑은 셰이더가 맡는다.
     */
    using RHIScissorRect = RHIPhysicalRect;
} // namespace sw
