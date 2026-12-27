/**
 * @file RHIViewport.h
 * @brief 렌더 패스가 그리는 크기와 뷰포트입니다.
 */
#pragma once
#include "Engine/Base/EngineConstants.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"

namespace sw
{
    /**
     * @struct RHISurfaceViewport
     * @brief @p Space 방향의 렌더링 뷰포트 영역입니다. DirectX 규약이며 모든 백엔드가 같습니다.
     * @details 원점은 좌상단이고 픽셀 +Y 는 아래쪽이다. 클립 공간과 NDC 의 +Y 는 위쪽이다(Direct3D 규약).
     *          Vulkan 은 내부에서 negative-height 뷰포트로 바꾸고, OpenGL 은 glClipControl 로 맞춘다.
     *          오프스크린 FBO 는 GL_UPPER_LEFT, 기본 프레임버퍼는 GL_LOWER_LEFT 이고, 둘 다 GL_ZERO_TO_ONE 이다.
     *          명령 목록(`IRHICommandList::setViewport`)은 대상 이미지 방향(`RHIViewport`)만 받는다. 미리 돌린 화면에 논리 방향으로 잡은 뷰포트는
     *          `RHISurfaceRotation::mapLogicalViewport` 를 거쳐야 넘길 수 있다(RHISurfaceExtent 와 같은 태그라 섞어 넘기면 컴파일에서 막힌다).
     *          템플릿이라 리플렉션을 받지 않는다. 직렬화 · 에디터 칸으로 쓰는 곳이 없다.
     */
    template <RHISurfaceSpace Space>
    struct RHISurfaceViewport
    {
        float32 _x;                ///< 뷰포트 좌상단 X
        float32 _y;                ///< 뷰포트 좌상단 Y
        float32 _width;            ///< 뷰포트 너비
        float32 _height;           ///< 뷰포트 높이 (양수; Vulkan이 부호 반전)
        float32 _minDepth{ 0.0f }; ///< 최소 깊이 (0.0~1.0)
        float32 _maxDepth{ 1.0f }; ///< 최대 깊이 (0.0~1.0)

        /**
         * @brief 원점 @p x · @p y 에서 크기 @p width × @p height 인 뷰포트입니다. 깊이는 0 ~ 1 입니다.
         * @details 기본 생성자를 두지 않는다. 크기를 빠뜨린 뷰포트가 창 기본 크기(1280 × 720)로 그려 대상과 어긋나는 일을 컴파일에서 막는다.
         */
        constexpr RHISurfaceViewport( float32 x, float32 y, float32 width, float32 height ) noexcept
            : _x{ x }
            , _y{ y }
            , _width{ width }
            , _height{ height }
        {
        }
        /** @brief 원점 (0, 0) 에서 크기 @p width × @p height 인 뷰포트입니다. */
        constexpr RHISurfaceViewport( float32 width, float32 height ) noexcept
            : RHISurfaceViewport{ 0.0f, 0.0f, width, height }
        {
        }
    };
    /** @brief 사용자가 보는 방향의 뷰포트입니다(화면 사각형). 화면 쓰기는 회전으로 옮긴 뒤 건다. */
    using RHILogicalViewport = RHISurfaceViewport<RHISurfaceSpace::Logical>;
    /** @brief 대상 이미지 방향의 뷰포트입니다(텍스처 대상 · 스왑체인 이미지). 명령 목록이 받는 형식이다. */
    using RHIViewport = RHISurfaceViewport<RHISurfaceSpace::Physical>;
} // namespace sw
