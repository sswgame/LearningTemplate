/**
 * @file RHISurfaceTransform.h
 * @brief 스왑체인 서피스의 회전(pre-rotation)과 논리 크기 ↔ 실제 이미지 크기 · 좌표 대응입니다.
 * @details 회전한 휴대 기기 화면(Android)에서 Vulkan 스왑체인을 서피스의 지금 회전(`currentTransform`)으로 만들면 합성기가 다시 돌리지 않는다 —
 *          대신 엔진이 그림을 미리 돌려 써야 한다. 화면에 쓰는 그리기(Present · Canvas · 개발 겹치기)는 논리 크기(사용자가 보는 방향)로 계산하고 정점 단계에서
 *          클립 위치만 돌려 스왑체인 이미지에 바로 쓴다. 뷰포트 · 가위는 `mapLogicalRect` 로 옮긴다. 대기 텍스처와 그것을 옮기는 출력 패스가 없어 화면 전체 복사가 한 번 준다.
 *          Android 지침(https://developer.android.com/games/optimize/vulkan-prerotation)의 정점 회전 길이다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Graphics/RHI/RHIViewport.h"
#include "Engine/Reflection/ReflectionEnumMacros.h"
#include "Engine/Window/IRenderSurface.h"

namespace sw
{
    /**
     * @enum RHISurfaceTransform
     * @brief 스왑체인 이미지가 화면에 나가기 전에 엔진이 미리 돌려 둔 각도입니다(시계 방향 — Vulkan `VK_SURFACE_TRANSFORM_ROTATE_*_BIT_KHR` 와 같은 뜻).
     * @details 거울(mirror) 회전은 받지 않는다 — 스왑체인이 그것을 currentTransform 으로 쓰지 않고 합성기에 맡긴다(`VulkanRHISwapChain::create`).
     *          리플렉션 열거라 개발 변수(`-gv_forceScreenRotation=Rotate90`)와 로그가 이름으로 읽는다.
     */
    ENUM()
    enum class RHISurfaceTransform : uint8
    {
        Identity,  ///< 돌리지 않는다(데스크톱 · 기기의 기본 방향)
        Rotate90,  ///< 시계 방향 90 도
        Rotate180, ///< 180 도
        Rotate270, ///< 시계 방향 270 도
    };

    /** @brief @p Space 방향의 픽셀 사각형(왼쪽 위 원점)입니다. 화면 쓰기의 뷰포트 · 가위를 논리 좌표에서 실제 이미지 좌표로 옮길 때 쓴다. */
    template <RHISurfaceSpace Space>
    struct RHISurfaceRect
    {
        uint32 _x{ 0 };
        uint32 _y{ 0 };
        uint32 _width{ 0 };
        uint32 _height{ 0 };
    };
    using RHILogicalRect  = RHISurfaceRect<RHISurfaceSpace::Logical>;
    using RHIPhysicalRect = RHISurfaceRect<RHISurfaceSpace::Physical>;

    /**
     * @struct RHISurfaceRotation
     * @brief 서피스 회전과 논리 크기입니다. 실제 이미지 크기(화면 쓰기의 렌더 영역)와 뷰포트 · 가위 대응을 여기서 구한다. 텍스처 대상은 Identity 다.
     * @details 논리 크기는 렌더러가 보는 백버퍼 크기(`IRHIDevice::getBackBufferExtent`)이고, 실제 크기는 스왑체인 이미지 크기다(90 · 270 이면 너비 · 높이를 맞바꾼 것).
     */
    struct RHISurfaceRotation
    {
        RHISurfaceTransform _transform{ RHISurfaceTransform::Identity };
        RHILogicalExtent    _logicalExtent{};

        /** @brief 돌리지 않으면 true 입니다. */
        constexpr bool isIdentity() const { return _transform == RHISurfaceTransform::Identity; }
        /** @brief 90 · 270 이면 true 입니다. 실제 이미지의 너비 · 높이가 논리와 맞바뀐다. */
        constexpr bool isAxisSwapped() const { return _transform == RHISurfaceTransform::Rotate90 || _transform == RHISurfaceTransform::Rotate270; }
        /**
         * @brief 시계 방향 90 도 회전 수(0..3)입니다. 셰이더 `CommonMath::rotateClipToSurface` 가 받는 값이다.
         * @details 풀스크린 그리기는 `draw( 3, 3 × 이 값 )` 으로 시작 정점에 싣고(fullscreen.hlsli), 캔버스는 루트 상수로 넘긴다(canvas.hlsl).
         */
        constexpr uint32 getQuarterTurns() const
        {
            switch ( _transform )
            {
                case RHISurfaceTransform::Rotate90:
                    return 1;
                case RHISurfaceTransform::Rotate180:
                    return 2;
                case RHISurfaceTransform::Rotate270:
                    return 3;
                case RHISurfaceTransform::Identity:
                    break;
            }
            return 0;
        }
        /** @brief 실제 스왑체인 이미지의 크기입니다(Vulkan imageExtent, 화면 쓰기의 렌더 영역). */
        constexpr RHIPhysicalExtent getPhysicalExtent() const
        {
            return isAxisSwapped() ? RHIPhysicalExtent{ _logicalExtent._height, _logicalExtent._width } : RHIPhysicalExtent{ _logicalExtent._width, _logicalExtent._height };
        }

        /**
         * @brief 논리 좌표의 사각형 @p rect 를 실제 이미지 좌표로 옮깁니다(뷰포트 · 시저). 논리 전체 사각형은 실제 이미지 전체가 된다.
         * @details 식은 https://developer.android.com/games/optimize/vulkan-prerotation 의 "Non-Full Screen Viewport and Scissor" 와 같다(bufferWidth · bufferHeight = 실제 크기).
         *          @p rect 는 먼저 논리 크기 안으로 자른다. 식이 `실제 크기 - 너비 - x` 꼴의 부호 없는 뺄셈이라 대상 밖 사각형이 넘쳐 큰 값이 되기 때문이다
         *          (가위는 어차피 렌더 영역으로 잘리니 Vulkan 의 `vkCmdSetScissor` 와 같은 결과다). 대상 밖으로 다 나간 사각형은 크기 0 이 된다.
         */
        constexpr RHIPhysicalRect mapLogicalRect( const RHILogicalRect& requested ) const
        {
            const RHIPhysicalExtent physical = getPhysicalExtent();
            RHILogicalRect          rect{};
            rect._x      = requested._x < _logicalExtent._width ? requested._x : _logicalExtent._width;
            rect._y      = requested._y < _logicalExtent._height ? requested._y : _logicalExtent._height;
            rect._width  = requested._width < _logicalExtent._width - rect._x ? requested._width : _logicalExtent._width - rect._x;
            rect._height = requested._height < _logicalExtent._height - rect._y ? requested._height : _logicalExtent._height - rect._y;
            switch ( _transform )
            {
                case RHISurfaceTransform::Rotate90:
                    return RHIPhysicalRect{ physical._width - rect._height - rect._y, rect._x, rect._height, rect._width };
                case RHISurfaceTransform::Rotate180:
                    return RHIPhysicalRect{ physical._width - rect._width - rect._x, physical._height - rect._height - rect._y, rect._width, rect._height };
                case RHISurfaceTransform::Rotate270:
                    return RHIPhysicalRect{ rect._y, physical._height - rect._width - rect._x, rect._height, rect._width };
                case RHISurfaceTransform::Identity:
                    break;
            }
            return RHIPhysicalRect{ rect._x, rect._y, rect._width, rect._height };
        }
        /**
         * @brief 논리 뷰포트 @p viewport 를 실제 이미지 뷰포트로 옮깁니다. 식은 `mapLogicalRect` 와 같고 소수 픽셀을 그대로 둔다.
         * @details 실수라 넘칠 뺄셈이 없어 자르지 않는다. 대상 밖 부분은 패스가 가위로 자른다(`IRHICommandContext::setViewport`).
         */
        constexpr RHIViewport mapLogicalViewport( const RHILogicalViewport& viewport ) const
        {
            const float32 physicalWidth  = static_cast<float32>( getPhysicalExtent()._width );
            const float32 physicalHeight = static_cast<float32>( getPhysicalExtent()._height );
            RHIViewport   mapped{};
            mapped._minDepth = viewport._minDepth;
            mapped._maxDepth = viewport._maxDepth;
            switch ( _transform )
            {
                case RHISurfaceTransform::Rotate90:
                    mapped._x      = physicalWidth - viewport._height - viewport._y;
                    mapped._y      = viewport._x;
                    mapped._width  = viewport._height;
                    mapped._height = viewport._width;
                    return mapped;
                case RHISurfaceTransform::Rotate180:
                    mapped._x      = physicalWidth - viewport._width - viewport._x;
                    mapped._y      = physicalHeight - viewport._height - viewport._y;
                    mapped._width  = viewport._width;
                    mapped._height = viewport._height;
                    return mapped;
                case RHISurfaceTransform::Rotate270:
                    mapped._x      = viewport._y;
                    mapped._y      = physicalHeight - viewport._width - viewport._x;
                    mapped._width  = viewport._height;
                    mapped._height = viewport._width;
                    return mapped;
                case RHISurfaceTransform::Identity:
                    break;
            }
            mapped._x      = viewport._x;
            mapped._y      = viewport._y;
            mapped._width  = viewport._width;
            mapped._height = viewport._height;
            return mapped;
        }
    };
} // namespace sw
