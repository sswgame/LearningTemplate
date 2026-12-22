/**
 * @file RHIScissorRect.h
 * @brief 가위(scissor) 사각형입니다. 공간 태그가 붙은 사각형(`RHISurfaceRect`)은 GraphicsCore 의 RHISurfaceExtent.h 에 있고, 이 헤더는 RHI 이름의 별칭만 둔다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"

namespace sw
{
    /**
     * @brief 가위 사각형입니다. 이 밖의 픽셀은 래스터라이저가 버린다. 단위는 대상 이미지 픽셀이고 원점은 왼쪽 위다(`RHIViewport` 와 같은 규약).
     * @details `IRHICommandList::setScissorRect` 로 설정한다. 실제 이미지 방향이라 논리 사각형(`RHILogicalRect`)은 `mapLogicalRect` 를 거쳐야 넘길 수 있다.
     *          Slate, Dear ImGui, Godot 도 사각 클리핑을 가위로 처리한다. 둥글거나 회전한 클리핑은 셰이더가 맡는다.
     */
    using RHIScissorRect = RHIPhysicalRect;
} // namespace sw
