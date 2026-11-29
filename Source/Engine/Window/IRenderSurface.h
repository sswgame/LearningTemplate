/**
 * @file IRenderSurface.h
 * @brief RHI 가 스왑체인을 걸 표면입니다. 창 시스템을 모르는 채로 필요한 것만 묻는 계약입니다.
 * @details 언리얼의 RHI 는 `void*` 창 핸들로 `FRHIViewport` 를 만들고, 창 시스템(Slate)은 RHI 위에 있습니다.
 *          이 저장소도 같은 방향이어야 합니다. `Graphics` 는 `Window` 를 include 하지 않고, `GenericWindow` 가
 *          이 인터페이스를 구현합니다. 그래서 인터페이스는 둘 다 볼 수 있는 `Common` 에 있습니다.
 *
 *          다섯 가지가 전부입니다. 스왑체인 생성에 필요한 핸들, 디스플레이, 크기, 그리고 백엔드 교체가
 *          네이티브 표면 재생성을 요구할 때(OpenGL ↔ DXGI 는 픽셀 포맷이 창에 붙습니다) 부를 훅입니다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /**
     * @enum RHISurfaceSpace
     * @brief 화면 크기 · 좌표가 어느 방향의 것인지입니다. 크기 · 사각형 형식의 태그로만 쓴다.
     * @details Logical 은 사용자가 보는 방향이다(창 · 입력 · UI · 렌더러 · 백버퍼 크기 `IRHIDevice::getBackBufferExtent`, Vulkan 의 currentExtent).
     *          Physical 은 스왑체인 이미지의 방향이다(Vulkan imageExtent · 프레임버퍼 · 화면 쓰기의 렌더 영역). 둘은 미리 돌린 서피스에서만 다르고,
     *          옮기는 길은 `RHISurfaceRotation`(RHISurfaceTransform.h) 하나다. 형식을 나눠 두 크기를 섞어 넘기면 컴파일에서 막힌다.
     *          창 표면이 논리 크기를 내므로 표면 계약 옆에 둔다. 그래서 창 층이 RHI 헤더를 끌지 않는다.
     */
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

    /** @brief 표면의 창 시스템입니다 — 같은 리눅스에서도 X11 과 Wayland 는 핸들의 뜻이 다르다(WSI 확장 · GL 문맥을 고르는 기준). */
    enum class NativeSurfaceKind : uint8
    {
        Win32 = 0,     ///< 핸들 HWND, 디스플레이 없음
        X11,           ///< 핸들 X11 Window, 디스플레이 Display*
        Wayland,       ///< 핸들 wl_surface*, 디스플레이 wl_display*
        AndroidWindow, ///< 핸들 ANativeWindow*, 디스플레이 없음. 표면이 앱 수명 안에서 사라졌다 생긴다(`WindowLifecycleEvent`)
        WebCanvas,     ///< 핸들 canvas 선택자 글(`const utf8*`), 디스플레이 없음
    };

    /**
     * @class IRenderSurface
     * @brief 스왑체인이 붙을 네이티브 표면입니다. `GenericWindow` 가 구현하고 `RHI` 와 `IRHIDevice` 가 사용합니다.
     */
    class SW_API IRenderSurface
    {
    public:
        /** @brief 빈 표면 인터페이스를 만듭니다. */
        IRenderSurface() = default;
        /** @brief 가상 소멸자입니다. */
        virtual ~IRenderSurface() = default;
        /** @brief 복사를 금지합니다. 표면은 창 하나와 일대일로 묶입니다. */
        IRenderSurface( const IRenderSurface& ) = delete;
        /** @brief 대입을 금지합니다. */
        IRenderSurface& operator=( const IRenderSurface& ) = delete;

        /** @brief 핸들 · 디스플레이가 어느 창 시스템의 것인지입니다. */
        virtual NativeSurfaceKind getSurfaceKind() const = 0;
        /** @brief 네이티브 표면 핸들입니다(HWND, X11 Window, wl_surface*, ANativeWindow*, canvas 선택자). */
        virtual void* getSurfaceHandle() const = 0;
        /** @brief 네이티브 디스플레이 연결입니다(X11 Display*, wl_display*). 없으면 nullptr 입니다. */
        virtual void* getSurfaceDisplay() const = 0;
        /** @brief 표면 크기(픽셀, 사용자가 보는 방향)입니다. 미리 돌린 스왑체인 이미지 크기는 RHI 가 `RHISurfaceRotation` 으로 구한다. */
        virtual RHILogicalExtent getSurfaceExtent() const = 0;
        /**
         * @brief 네이티브 표면을 같은 위치에 다시 만듭니다. 백엔드 교체가 그것을 요구할 때만 불립니다.
         * @return 다시 만들었으면 true 입니다. 실패하거나 지원하지 않으면 false 이며, 그 표면을 요구한 백엔드 교체는 그 자리에서 실패합니다.
         */
        [[nodiscard]] virtual bool recreateSurface() = 0;
    };
} // namespace sw
