/**
 * @file RHISurfaceExtent.h
 * @brief 화면 크기 · 좌표의 방향 태그(`RHISurfaceSpace`), 그 태그가 붙은 픽셀 크기, 표면의 창 시스템 종류(`NativeSurfaceType`)입니다.
 * @details Logical 은 사용자가 보는 방향이다(창 · 입력 · UI · 렌더러 · 백버퍼 크기 `IRHIDevice::getBackBufferExtent`, Vulkan 의 currentExtent).
 *          Physical 은 스왑체인 이미지의 방향이다(Vulkan imageExtent · 프레임버퍼 · 화면 쓰기의 렌더 영역). 둘은 미리 돌린 서피스에서만 다르고,
 *          옮기는 길은 `RHISurfaceRotation`(RHISurfaceTransform.h) 하나다. 형식을 나눠 두 크기를 섞어 넘기면 컴파일에서 막힌다.
 *          창 표면 계약(`IRenderSurface`)이 논리 크기를 내려고 include 한다. Core 만 쓰는 잎 헤더라 창 층보다 아래인 GraphicsCore 에 둔다
 *          (언리얼 FIntPoint 처럼 창 · RHI 가 함께 보는 값 형식).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 화면 크기 · 좌표가 어느 방향의 것인지입니다. 크기 · 사각형 · 뷰포트 형식의 태그로만 쓴다. */
    ENUM()
    enum class RHISurfaceSpace : uint8
    {
        Logical,
        Physical,
    };

    /** @brief @p Space 방향의 픽셀 크기입니다. 다른 방향의 크기와는 대입 · 비교되지 않는다. */
    template <RHISurfaceSpace Space>
    struct RHISurfaceExtent
    {
        uint32 _width{ 0 };
        uint32 _height{ 0 };

        constexpr bool isEmpty() const { return _width == 0 || _height == 0; }
        constexpr bool operator==( const RHISurfaceExtent& other ) const { return _width == other._width && _height == other._height; }
        constexpr bool operator!=( const RHISurfaceExtent& other ) const { return ( *this == other ) == false; }
    };
    /** @brief 사용자가 보는 방향의 크기입니다(창 · 입력 · UI · 렌더러). */
    using RHILogicalExtent = RHISurfaceExtent<RHISurfaceSpace::Logical>;
    /** @brief 스왑체인 이미지 방향의 크기입니다(백엔드의 스왑체인 · 프레임버퍼 · 화면 쓰기의 렌더 영역). */
    using RHIPhysicalExtent = RHISurfaceExtent<RHISurfaceSpace::Physical>;

    /**
     * @struct RHISurfaceRect
     * @brief @p Space 방향의 픽셀 사각형(왼쪽 위 원점)입니다. 다른 방향의 사각형과는 대입되지 않는다.
     * @details 미리 돌린 화면에 논리 방향으로 잡은 사각형은 `RHISurfaceRotation::mapLogicalRect` 를 거쳐야 실제 이미지 사각형이 된다.
     *          캔버스 그리기 목록(게임이 보는 헤더)도 가위를 이 형식으로 든다. 일괄을 합칠 때 바이트로 비교해 패딩이 없다.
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
     * @brief 가위(scissor) 사각형입니다. 이 밖의 픽셀은 래스터라이저가 버린다. 단위는 대상 이미지 픽셀이고 원점은 왼쪽 위다(`RHIViewport` 와 같은 규약).
     * @details `IRHICommandList::setScissorRect` 로 설정한다. 실제 이미지 방향이라 논리 사각형(`RHILogicalRect`)은 `mapLogicalRect` 를 거쳐야 넘길 수 있다.
     *          Slate, Dear ImGui, Godot 도 사각 클리핑을 가위로 처리한다. 둥글거나 회전한 클리핑은 셰이더가 맡는다.
     */
    using RHIScissorRect = RHIPhysicalRect;

    /**
     * @brief 표면의 창 시스템입니다. 같은 리눅스에서도 X11 과 Wayland 는 핸들의 뜻이 다르다(WSI 확장 · GL 문맥을 고르는 기준).
     * @details 스왑체인 서술(`RHISwapChainDesc`)이 들고 창 표면(`IRenderSurface::getSurfaceType`)이 낸다. 그래서 스왑체인 서술도 창 헤더 없이 선다.
     */
    ENUM()
    enum class NativeSurfaceType : uint8
    {
        Win32 = 0,     ///< 핸들 HWND, 디스플레이 없음
        X11,           ///< 핸들 X11 Window, 디스플레이 Display*
        Wayland,       ///< 핸들 wl_surface*, 디스플레이 wl_display*
        AndroidWindow, ///< 핸들 ANativeWindow*, 디스플레이 없음. 표면이 앱 수명 안에서 사라졌다 생긴다(`WindowLifecycleEvent`)
        WebCanvas,     ///< 핸들 canvas 선택자 글(`const utf8*`), 디스플레이 없음
    };
} // namespace sw
