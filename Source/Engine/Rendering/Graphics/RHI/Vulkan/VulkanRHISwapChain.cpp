#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHISwapChain.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIFenceWait.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRenderPassCache.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

#if defined( SW_PLATFORM_ANDROID )
    #include <android/native_window.h>
    #include <vulkan/vulkan_android.h>
#elif defined( SW_PLATFORM_LINUX )
    #include "Core/Base/X11Headers.h"

    #include <X11/Xlib-xcb.h>
    #include <vulkan/vulkan_wayland.h>
    #include <vulkan/vulkan_xcb.h>
    #include <vulkan/vulkan_xlib.h>
    #include <xcb/xcb.h>
#elif defined( SW_PLATFORM_WINDOWS )
// Win32 표면 헤더는 VulkanRHIUtil.h 가 이미 연다.
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct VulkanRHISwapChainInternal
        {
            /** @brief 색 공간의 Vulkan 표면 색 공간입니다. */
            static constexpr auto kArrColorSpace = EnumArray<RHIColorSpace, VkColorSpaceKHR>::makeKeyed( {
                {     RHIColorSpace::SRGBNonLinear,       VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                {       RHIColorSpace::HDR10ST2084,         VK_COLOR_SPACE_HDR10_ST2084_EXT},
                {RHIColorSpace::ExtendedSRGBLinear, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT},
            } );

            static VkColorSpaceKHR toVulkanColorSpace( RHIColorSpace colorSpace ) { return kArrColorSpace[colorSpace]; }

            /** @brief VkResult 를 프레임 루프가 가르는 `VulkanSwapChainStatus` 로 접습니다. */
            static VulkanSwapChainStatus toSwapChainStatus( VkResult result )
            {
                if ( result == VK_SUCCESS )
                    return VulkanSwapChainStatus::Success;
                if ( result == VK_SUBOPTIMAL_KHR )
                    return VulkanSwapChainStatus::Suboptimal;
                if ( result == VK_ERROR_OUT_OF_DATE_KHR )
                    return VulkanSwapChainStatus::OutOfDate;
                if ( result == VK_ERROR_SURFACE_LOST_KHR )
                    return VulkanSwapChainStatus::SurfaceLost;
                if ( result == VK_ERROR_DEVICE_LOST )
                    return VulkanSwapChainStatus::DeviceLost;
                // 사양(vkAcquireNextImageKHR): 시한 0 은 기다리지 않고 VK_NOT_READY, 0 과 UINT64_MAX 사이의 시한이 지나면 VK_TIMEOUT 이다.
                // https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html
                if ( result == VK_TIMEOUT || result == VK_NOT_READY )
                    return VulkanSwapChainStatus::Timeout;
                return VulkanSwapChainStatus::Failed;
            }

#if defined( SW_PLATFORM_LINUX )
            // 창 시스템 길(Wayland · Xlib · Xcb)마다 표면을 만드는 함수다.
            // Wayland — 핸들은 wl_surface*, 디스플레이는 wl_display* 다(`WaylandWindow`). 구조체의 두 포인터는 불완전 타입이라 Wayland 헤더가 없어도 된다.
            static bool createWaylandSurface( VkInstance instance, void* pWindowHandle, void* pDisplayHandle, VkSurfaceKHR& outSurface )
            {
                PFN_vkCreateWaylandSurfaceKHR pCreateFn     = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>( vkGetInstanceProcAddr( instance, "vkCreateWaylandSurfaceKHR" ) );
                const bool                    bCannotCreate = pCreateFn == nullptr || pDisplayHandle == nullptr || pWindowHandle == nullptr;
                if ( bCannotCreate )
                {
                    SW_LOG_ERROR_ID( "Vulkan.CannotCreateWaylandVulkan", "Cannot create a Wayland Vulkan surface (loader entry %#, display %#, surface %#)", pCreateFn != nullptr ? 1 : 0,
                                     pDisplayHandle != nullptr ? 1 : 0, pWindowHandle != nullptr ? 1 : 0 );
                    return false;
                }
                VkWaylandSurfaceCreateInfoKHR createInfo{};
                createInfo.sType   = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
                createInfo.display = static_cast<struct wl_display*>( pDisplayHandle );
                createInfo.surface = static_cast<struct wl_surface*>( pWindowHandle );
                if ( pCreateFn( instance, &createInfo, nullptr, &outSurface ) != VK_SUCCESS )
                {
                    SW_LOG_ERROR_ID( "Vulkan.FailedCreateWaylandVulkan", "Failed to create Wayland Vulkan surface!" );
                    return false;
                }
                return true;
            }

            /** @brief xlib · xcb 길이 함께 받는 X11 디스플레이 · 창 검사입니다. */
            static bool isValidX11Target( Display* pDisplay, Window window )
            {
                if ( pDisplay == nullptr || window == 0 )
                {
                    SW_LOG_ERROR_ID( "Vulkan.InvalidX11DisplayWindow", "Invalid X11 display/window for Vulkan surface." );
                    return false;
                }
                return true;
            }

            static bool createXlibSurface( VkInstance instance, Display* pDisplay, Window window, VkSurfaceKHR& outSurface )
            {
                if ( isValidX11Target( pDisplay, window ) == false )
                    return false;

                PFN_vkCreateXlibSurfaceKHR pCreateFn = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(
                    vkGetInstanceProcAddr( instance, "vkCreateXlibSurfaceKHR" ) );
                if ( pCreateFn == nullptr )
                {
                    SW_LOG_ERROR_ID( "Vulkan.VkCreateXlibSurfaceKHRNotAvailableVulkan", "vkCreateXlibSurfaceKHR not available from Vulkan loader!" );
                    return false;
                }

                VkXlibSurfaceCreateInfoKHR createInfo{};
                createInfo.sType  = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
                createInfo.dpy    = pDisplay;
                createInfo.window = window;
                if ( pCreateFn( instance, &createInfo, nullptr, &outSurface ) != VK_SUCCESS )
                {
                    SW_LOG_ERROR_ID( "Vulkan.FailedCreateXlibVulkan", "Failed to create Xlib Vulkan surface!" );
                    return false;
                }
                return true;
            }

            static bool createXcbSurface( VkInstance instance, Display* pDisplay, Window window, VkSurfaceKHR& outSurface )
            {
                if ( isValidX11Target( pDisplay, window ) == false )
                    return false;

                PFN_vkCreateXcbSurfaceKHR pCreateFn = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(
                    vkGetInstanceProcAddr( instance, "vkCreateXcbSurfaceKHR" ) );
                if ( pCreateFn == nullptr )
                {
                    SW_LOG_ERROR_ID( "Vulkan.VkCreateXcbSurfaceKHRNotAvailableVulkan", "vkCreateXcbSurfaceKHR not available from Vulkan loader!" );
                    return false;
                }

                xcb_connection_t* pConnection = XGetXCBConnection( pDisplay );
                if ( pConnection == nullptr )
                {
                    SW_LOG_ERROR_ID( "Vulkan.XGetXCBConnectionFailedCannotCreate", "XGetXCBConnection failed — cannot create Vulkan xcb surface." );
                    return false;
                }

                VkXcbSurfaceCreateInfoKHR createInfo{};
                createInfo.sType      = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
                createInfo.connection = pConnection;
                createInfo.window     = static_cast<xcb_window_t>( window );
                if ( pCreateFn( instance, &createInfo, nullptr, &outSurface ) != VK_SUCCESS )
                {
                    SW_LOG_ERROR_ID( "Vulkan.FailedCreateXCBVulkan", "Failed to create XCB Vulkan surface!" );
                    return false;
                }
                return true;
            }
#endif
        };
    } // namespace

    VulkanRHISwapChain::VulkanRHISwapChain()
        : _surface{}
        , _swapChain{}
        , _retiredSwapChain{}
        , _listImage{}
        , _listImageView{}
        , _listFramebuffer{}
        , _listImageAvailableSemaphore{}
        , _listRenderFinishedSemaphore{}
        , _listImageFence{}
        , _acquireWait{ nullptr }
        , _renderPass{}
        , _renderPassLoad{}
        , _renderPassImageFormat{ 0 }
        , _imageFormat{ 0 }
        , _imageIndex{ 0 }
        , _createdTransform{ 0 }
        , _requestedFormat{ constant::render::kBackBufferFormat }
        , _actualBackBufferFormat{ constant::render::kBackBufferFormat }
        , _bSurfaceEmpty{ SW_FALSE }
        , _bImageHeld{ SW_FALSE }
        , _bImageCarriedOver{ SW_FALSE }
        , _bColorSpaceExtension{ SW_FALSE }
        , _requestedBufferCount{ 0 }
    {
    }

    bool VulkanRHISwapChain::hasSurfaceChanged( VkPhysicalDevice physicalDevice ) const
    {
        VkSurfaceCapabilitiesKHR capabilities{};
        if ( _surface.get() == VK_NULL_HANDLE || vkGetPhysicalDeviceSurfaceCapabilitiesKHR( physicalDevice, _surface.get(), &capabilities ) != VK_SUCCESS )
            return true; // 묻지 못하면 다시 만들어 본다(다시 만들기가 진짜 오류를 낸다)
        const bool bFixedExtent = capabilities.currentExtent.width != UINT32_MAX && capabilities.currentExtent.height != UINT32_MAX;
        // currentExtent 는 지금 방향의 크기다 — 이미지 크기(회전하면 맞바뀐 것)가 아니라 만들 때의 논리 크기와 대조한다.
        const bool bExtentChanged = bFixedExtent && RHILogicalExtent{ capabilities.currentExtent.width, capabilities.currentExtent.height } != _rotation._logicalExtent;
        return bExtentChanged || static_cast<uint32>( capabilities.currentTransform ) != _createdTransform;
    }

    bool VulkanRHISwapChain::createSurface( VkInstance instance, void* pWindowHandle, void* pDisplayHandle, VulkanWsiType wsiType )
    {
        VkSurfaceKHR surface{ VK_NULL_HANDLE };
        if ( createSurfaceHandle( instance, pWindowHandle, pDisplayHandle, wsiType, surface ) == false )
            return false;
        _surface.attach( instance, surface );
        return true;
    }

    bool VulkanRHISwapChain::createSurfaceHandle( VkInstance instance, void* pWindowHandle, [[maybe_unused]] void* pDisplayHandle, VulkanWsiType wsiType, VkSurfaceKHR& outSurface )
    {
#if defined( SW_PLATFORM_WINDOWS )

        switch ( wsiType )
        {
            case VulkanWsiType::Win32:
            {
                VkWin32SurfaceCreateInfoKHR createInfo{};
                createInfo.sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
                createInfo.hwnd      = static_cast<HWND>( pWindowHandle );
                createInfo.hinstance = GetModuleHandleW( nullptr );

                if ( VulkanRHIUtil::isVkSuccess( vkCreateWin32SurfaceKHR( instance, &createInfo, nullptr, &outSurface ), "vkCreateWin32SurfaceKHR" ) == false )
                {
                    SW_LOG_ERROR_ID( "Vulkan.FailedCreateWindowSurface", "Failed to create window surface!" );
                    return false;
                }
                return true;
            }
            case VulkanWsiType::None:
            case VulkanWsiType::Xlib:
            case VulkanWsiType::Xcb:
            case VulkanWsiType::Wayland:
            case VulkanWsiType::Android:
            {
                SW_LOG_ERROR_ID( "Vulkan.VulkanWSITypeCannot", "Vulkan WSI type %# cannot create a surface on Windows (only Win32 can).", static_cast<uint32>( wsiType ) );
                return false;
            }
        }
        SW_LOG_ERROR_ID( "Vulkan.UnknownVulkanWSIType", "Unknown Vulkan WSI type %#.", static_cast<uint32>( wsiType ) );
        return false;
#elif defined( SW_PLATFORM_LINUX )
        // 아래 둘은 X11 길(xlib · xcb)만 읽는다. Wayland 는 핸들의 뜻이 달라 자기 길에서 따로 검사한다.
        Display* pDisplay = static_cast<Display*>( pDisplayHandle );
        Window   window   = static_cast<Window>( reinterpret_cast<uintptr_t>( pWindowHandle ) );

        switch ( wsiType )
        {
            case VulkanWsiType::Wayland:
            {
                return VulkanRHISwapChainInternal::createWaylandSurface( instance, pWindowHandle, pDisplayHandle, outSurface );
            }
            case VulkanWsiType::Xlib:
            {
                return VulkanRHISwapChainInternal::createXlibSurface( instance, pDisplay, window, outSurface );
            }
            case VulkanWsiType::Xcb:
            {
                return VulkanRHISwapChainInternal::createXcbSurface( instance, pDisplay, window, outSurface );
            }
            case VulkanWsiType::None:
            case VulkanWsiType::Win32:
            case VulkanWsiType::Android:
            {
                SW_LOG_ERROR_ID( "Vulkan.VulkanWSITypeCannot2", "Vulkan WSI type %# cannot create a surface on Linux (instance creation picks Xlib, Xcb or Wayland).", static_cast<uint32>( wsiType ) );
                return false;
            }
        }
        SW_LOG_ERROR_ID( "Vulkan.UnknownVulkanWSIType", "Unknown Vulkan WSI type %#.", static_cast<uint32>( wsiType ) );
        return false;
#elif defined( SW_PLATFORM_ANDROID )
        if ( wsiType != VulkanWsiType::Android || pWindowHandle == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.AndroidNeedsNativeWindow", "Vulkan on Android needs an ANativeWindow surface (WSI type %#, window %#)", static_cast<uint32>( wsiType ), pWindowHandle );
            return false;
        }
        VkAndroidSurfaceCreateInfoKHR createInfo{};
        createInfo.sType  = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        createInfo.window = static_cast<ANativeWindow*>( pWindowHandle );
        if ( VulkanRHIUtil::isVkSuccess( vkCreateAndroidSurfaceKHR( instance, &createInfo, nullptr, &outSurface ), "vkCreateAndroidSurfaceKHR" ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.FailedCreateAndroidSurface", "Failed to create the Android Vulkan surface" );
            return false;
        }
        return true;
#else
    #error "Unsupported platform"
#endif
    }

    void VulkanRHISwapChain::destroySurface()
    {
        _surface.reset();
    }

    void VulkanRHISwapChain::setRequested( RHIFormat format, uint32 bufferCount )
    {
        _requestedFormat        = format;
        _actualBackBufferFormat = format;
        _requestedBufferCount   = bufferCount;
    }

    bool VulkanRHISwapChain::readSurfaceFormats( VkPhysicalDevice physicalDevice, vector<VkSurfaceFormatKHR>& outListFormat )
    {
        const bool bFormatsRead = VulkanRHIUtil::enumerateVk( outListFormat, "vkGetPhysicalDeviceSurfaceFormatsKHR", [physicalDevice, this]( uint32* pCount, VkSurfaceFormatKHR* pData )
        { return vkGetPhysicalDeviceSurfaceFormatsKHR( physicalDevice, _surface.get(), pCount, pData ); } );
        if ( bFormatsRead == false || outListFormat.empty() )
            return false;

        // 출력 능력 — HDR 색 공간은 엔진 포맷과 짝인 표면 포맷(`RHISwapChainDesc::getFormatFor`)이 있을 때만 받는다. 언리얼 `FVulkanSwapChain` 의 HDR 표면 포맷 고르기와 같은 짝이다.
        // `VK_EXT_swapchain_colorspace` 를 켜지 않은 인스턴스는 그 색 공간을 쓸 수 없어 SDR 만이다.
        _displayOutputSupport = RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear );
        for ( const RHIColorSpace colorSpace : EnumRange<RHIColorSpace>{} )
        {
            if ( _bColorSpaceExtension == SW_FALSE || colorSpace == RHIColorSpace::SRGBNonLinear )
                continue;
            const VkColorSpaceKHR vkColorSpace = VulkanRHISwapChainInternal::toVulkanColorSpace( colorSpace );
            const VkFormat        vkFormat     = VulkanRHIUtil::toVulkanTextureFormat( RHISwapChainDesc::getFormatFor( colorSpace, _requestedFormat ) );
            for ( const VkSurfaceFormatKHR& availableFormat : outListFormat )
            {
                if ( availableFormat.colorSpace == vkColorSpace && availableFormat.format == vkFormat )
                    _displayOutputSupport = static_cast<uint8>( _displayOutputSupport | RHICapabilities::makeColorSpaceBit( colorSpace ) );
            }
        }
        return true;
    }

    void VulkanRHISwapChain::refreshDisplayOutputSupport( VkPhysicalDevice physicalDevice )
    {
        if ( _surface.get() == nullptr )
            return;
        vector<VkSurfaceFormatKHR> listFormat;
        (void)readSurfaceFormats( physicalDevice, listFormat ); // 못 읽으면 앞 값을 둔다(isVkSuccess 가 까닭을 남긴다)
    }

    // 길이 유지(긴 함수 정리 기준): 표면 능력 조회 · 형식 고르기 · 스왑체인 · 이미지 뷰 생성의 순서가 곧 의미라 나누지 않는다.
    bool VulkanRHISwapChain::create( VkPhysicalDevice physicalDevice, VkDevice device, RHILogicalExtent requestedExtent, bool bVSync )
    {
        _bSurfaceEmpty = SW_FALSE;
        // 서피스 질의가 실패하면(서피스 분실 · 메모리 부족) 쓰레기 능력 · 빈 포맷 목록으로 스왑체인을 고르지 않고 실패로 돌려준다(재생성 경로가 다시 부른다).
        VkSurfaceCapabilitiesKHR capabilities{};
        if ( VulkanRHIUtil::isVkSuccess( vkGetPhysicalDeviceSurfaceCapabilitiesKHR( physicalDevice, _surface.get(), &capabilities ), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR" ) == false )
            return false;

        vector<VkSurfaceFormatKHR> listFormat;
        if ( readSurfaceFormats( physicalDevice, listFormat ) == false )
            return false;
        if ( _requestedColorSpace != RHIColorSpace::SRGBNonLinear && ( _displayOutputSupport & RHICapabilities::makeColorSpaceBit( _requestedColorSpace ) ) == 0 )
        {
            // 능력은 장치가 색 공간을 고를 때 이미 맞췄다 — 그 뒤 창이 HDR 이 아닌 모니터로 옮겨 표면이 바뀐 것이다(능력 표가 정한 길: SDR 로 만들고 렌더러는 채택값을 본다).
            SW_LOG_INFO_ID( "Vulkan.SwapChainColorSpaceGone", "The surface no longer offers color space %# - the swap chain is created as SDR", EnumNameCache::getEnumName( _requestedColorSpace ) );
        }
        const RHIColorSpace colorSpace = ( _displayOutputSupport & RHICapabilities::makeColorSpaceBit( _requestedColorSpace ) ) != 0 ? _requestedColorSpace : RHIColorSpace::SRGBNonLinear;

        // 백버퍼 포맷은 요청값(constant::render::kBackBufferFormat)이지 보장이 아니다. 서피스가 B8G8R8A8 만 줄 수 있다.
        // 언리얼 FVulkanSwapChain 과 같은 규칙이다: 요청 → 대체 → 첫 번째 순으로 고르고, 채택한 값을 반환한다
        // (getActualBackBufferFormat → IRHIDevice::getBackBufferFormat). 백버퍼에 그리는 PSO 는 그 값으로
        // 만든다(FrameRenderer::ensurePresentPSO). 렌더타깃 포맷은 PSO 의 일부이지 계약 상수가 아니다.
        // 표면 형식을 RHIFormat 으로 역매핑한 것만 후보다(대응이 없는 형식은 PSO 를 만들 수 없다). 고른 RHIFormat 이 곧 보고 값이라 둘이 어긋날 수 없다.
        vector<RHIFormat>          listCandidate;
        vector<VkSurfaceFormatKHR> listCandidateSurface;
        for ( const VkSurfaceFormatKHR& availableFormat : listFormat )
        {
            if ( availableFormat.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
                continue;
            const optional<RHIFormat> mapped = RHIFormatInfo::findOfNative( VulkanRHIUtil::kArrTextureFormatRow, &VulkanRHIUtil::TextureFormatRow::_vkFormat, availableFormat.format );
            if ( mapped.has_value() == false )
                continue;
            listCandidate.push_back( *mapped );
            listCandidateSurface.push_back( availableFormat );
        }
        const RHIFormat requestedRHIFormat = RHISwapChainDesc::getFormatFor( colorSpace, _requestedFormat );
        // HDR 색 공간은 위에서 짝을 확인한 포맷 하나다(대체 포맷이 없다 — 포맷은 색 공간에서 정한다).
        if ( colorSpace != RHIColorSpace::SRGBNonLinear )
        {
            listCandidate.clear();
            listCandidateSurface.clear();
            VkSurfaceFormatKHR hdrFormat{};
            hdrFormat.format     = VulkanRHIUtil::toVulkanTextureFormat( requestedRHIFormat );
            hdrFormat.colorSpace = VulkanRHISwapChainInternal::toVulkanColorSpace( colorSpace );
            listCandidate.push_back( requestedRHIFormat );
            listCandidateSurface.push_back( hdrFormat );
        }
        const optional<RHIFormat> picked = RHIFormatInfo::pickSwapChainFormat( requestedRHIFormat, span<const RHIFormat>{ listCandidate } );
        if ( picked.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.SwapChainNoMappedFormat", "The surface offers no sRGB-nonlinear format the RHI can map (%# formats) - swap chain creation fails.", static_cast<uint32>( listFormat.size() ) );
            return false;
        }
        VkSurfaceFormatKHR surfaceFormat = listCandidateSurface[0];
        for ( size_t index = 0; index < listCandidate.size(); ++index )
        {
            if ( listCandidate[index] == *picked )
            {
                surfaceFormat = listCandidateSurface[index];
                break;
            }
        }
        const VkFormat requestedFormat = VulkanRHIUtil::toVulkanTextureFormat( requestedRHIFormat );
        if ( surfaceFormat.format != requestedFormat )
        {
            SW_LOG_INFO_ID( "Vulkan.SwapChainFormatDiffers", "The swap chain adopted a different format than requested (requested VkFormat %#, adopted %#) - back buffer PSOs are built with getBackBufferFormat().",
                            static_cast<uint32>( requestedFormat ), static_cast<uint32>( surfaceFormat.format ) );
        }

        // present 모드가 Vulkan 의 VSync 스위치다. DX/GL 처럼 present 호출에 넘길 인자가 없다.
        // FIFO 는 스펙이 항상 지원을 보장하므로 켠 경우엔 그대로 쓰고, 끈 경우에만 서피스가 주는
        // 목록에서 MAILBOX(삼중 버퍼, 티어링 없음) → IMMEDIATE 순으로 고른다. 둘 다 없으면 FIFO 로
        // 남는다. 실패가 아니라 "이 서피스는 끌 수 없다" 이므로 로그만 남긴다.
        VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
        if ( bVSync == false )
        {
            vector<VkPresentModeKHR> listPresentMode;
            if ( VulkanRHIUtil::enumerateVk( listPresentMode, "vkGetPhysicalDeviceSurfacePresentModesKHR", [physicalDevice, this]( uint32* pCount, VkPresentModeKHR* pData )
            { return vkGetPhysicalDeviceSurfacePresentModesKHR( physicalDevice, _surface.get(), pCount, pData ); } ) == false )
                return false;

            for ( const VkPresentModeKHR mode : listPresentMode )
            {
                if ( mode == VK_PRESENT_MODE_MAILBOX_KHR )
                {
                    presentMode = mode;
                    break;
                }
                if ( mode == VK_PRESENT_MODE_IMMEDIATE_KHR )
                    presentMode = mode;
            }

            if ( presentMode == VK_PRESENT_MODE_FIFO_KHR )
                SW_LOG_INFO_ID( "Vulkan.VSyncOffRequestedBut", "VSync off was requested but the surface offers neither MAILBOX nor IMMEDIATE - staying on FIFO." );
        }
        SW_LOG_INFO_ID( "Vulkan.PresentMode", "present 모드 %# (VSync %#)",
                        presentMode == VK_PRESENT_MODE_FIFO_KHR      ? "FIFO"
                        : presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "MAILBOX"
                                                                     : "IMMEDIATE",
                        bVSync );

        // 서피스가 크기를 고정한 경우( currentExtent != UINT32_MAX ) 반드시 그 값을 써야 한다.
        VkExtent2D extent = capabilities.currentExtent;
        if ( capabilities.currentExtent.width == UINT32_MAX || capabilities.currentExtent.height == UINT32_MAX )
        {
            extent.width  = MathUtil::clamp( requestedExtent._width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width );
            extent.height = MathUtil::clamp( requestedExtent._height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height );
        }

        // 창이 최소화되거나 파괴되는 중이면 서피스가 0 크기를 보고한다. 그대로 넘기면
        // vkCreateSwapchainKHR / vkCreateFramebuffer / vkCmdBeginRenderPass 가 줄줄이 0 크기로
        // 불려 검증 오류가 쏟아진다(종료 경로에서 실제로 그랬다). 크기가 생기면 재생성 경로가
        // 다시 부르므로 여기서는 조용히 물러난다.
        if ( extent.width == 0 || extent.height == 0 )
        {
            SW_LOG_TRACE_ID( "Vulkan.CreateSwapChainSurfaceSizeX", "createSwapChain: surface size is 0 (%#x%#) - the window is minimizing or closing. Skipping swap chain creation.",
                             extent.width, extent.height );
            _bSurfaceEmpty = SW_TRUE;
            return false;
        }

        // 백버퍼 개수도 백엔드 간 계약이다. 요청값을 존중하되 서피스 능력으로 클램프한다.
        // maxImageCount 0 은 상한이 없다는 뜻이다(사양 VkSurfaceCapabilitiesKHR).
        const uint32 maxImageCount = capabilities.maxImageCount > 0 ? capabilities.maxImageCount : UINT32_MAX;
        const uint32 imageCount    = MathUtil::clamp( _requestedBufferCount > 0 ? _requestedBufferCount : capabilities.minImageCount + 1, capabilities.minImageCount, maxImageCount );

        VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ( ( capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ) == 0 )
        {
            if ( ( capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR ) != 0 )
                compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
            else if ( ( capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR ) != 0 )
                compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
            else if ( ( capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR ) != 0 )
                compositeAlpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
        }

        // 회전한 휴대 기기 화면(currentTransform 이 90 · 180 · 270)은 currentTransform 그대로 만들어 합성기의 회전 패스를 없앤다(pre-rotation) — 그림은 엔진이 논리 크기로 계산하고
        // 화면 쓰기의 정점 단계가 클립 위치를 돌려 쓴다(`IRHIDevice::getTargetTransform`). 이미지 크기는 기기 기본 방향의 크기(90 · 270 이면 currentExtent 의 너비 · 높이를 맞바꾼 것)이고,
        // 논리 크기는 currentExtent 그대로다(https://developer.android.com/games/optimize/vulkan-prerotation — "Keep the swapchain size fixed to the identity resolution").
        // 거울 회전 · INHERIT 은 엔진이 돌리지 않는다 — IDENTITY 로 두고 합성기가 돌린다(지원하지 않으면 currentTransform 그대로, 그림은 돌지 않는다).
        RHISurfaceTransform           surfaceTransform = RHISurfaceTransform::Identity;
        VkSurfaceTransformFlagBitsKHR preTransform     = ( capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ) != 0 ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : capabilities.currentTransform;
        switch ( capabilities.currentTransform )
        {
            case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:
                surfaceTransform = RHISurfaceTransform::Rotate90;
                break;
            case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR:
                surfaceTransform = RHISurfaceTransform::Rotate180;
                break;
            case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR:
                surfaceTransform = RHISurfaceTransform::Rotate270;
                break;
            default:
                break;
        }
        if ( surfaceTransform != RHISurfaceTransform::Identity )
            preTransform = capabilities.currentTransform;
        const RHISurfaceRotation rotation{
            surfaceTransform, RHILogicalExtent{ extent.width, extent.height }
        };
        const RHIPhysicalExtent physicalExtent = rotation.getPhysicalExtent();
        const VkExtent2D        imageExtent{ physicalExtent._width, physicalExtent._height };

        VkSwapchainCreateInfoKHR createInfo{};
        createInfo.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        createInfo.surface          = _surface.get();
        createInfo.minImageCount    = imageCount;
        createInfo.imageFormat      = surfaceFormat.format;
        createInfo.imageColorSpace  = surfaceFormat.colorSpace;
        createInfo.imageExtent      = imageExtent;
        createInfo.imageArrayLayers = 1;
        // 백버퍼는 그리기(COLOR_ATTACHMENT)만이 아니라 블릿의 목적지(포스트 체인의 마지막 블릿 · 오프스크린 → 백버퍼)와
        // 읽기의 출처(스크린샷 · 리드백)로도 쓰인다. COLOR_ATTACHMENT 만 주면 백버퍼로 블릿하는 프레임마다
        // 검증 레이어가 "TRANSFER_DST 없이 TRANSFER_DST_OPTIMAL 레이아웃" 을 찍는다(옛 RenderPassGPUTest.FusedPostChainMatchesStaged
        // 의 Vulkan 구간에서 드러났고, 그 테스트는 3f70e665f3 에서 지웠다). 서피스가 허락하는 것만 더한다.
        VkImageUsageFlags imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if ( ( capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0 )
            imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if ( ( capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0 )
            imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        createInfo.imageUsage       = imageUsage;
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        createInfo.preTransform     = preTransform;
        createInfo.compositeAlpha   = compositeAlpha;
        createInfo.presentMode      = presentMode;
        createInfo.clipped          = VK_TRUE;

        createInfo.oldSwapchain = _retiredSwapChain.get();

        VkSwapchainKHR swapChain{ VK_NULL_HANDLE };
        const VkResult createResult = vkCreateSwapchainKHR( device, &createInfo, nullptr, &swapChain );
        // 넘긴 옛 스왑체인은 생성 결과와 상관없이 은퇴했다(명세 vkCreateSwapchainKHR) — 여기서 놓는다. 이미지는 GPU 가 쉰 뒤라(재생성 앞 waitForQueuesIdle) 쓰는 곳이 없다.
        _retiredSwapChain.reset();
        if ( createResult != VK_SUCCESS )
        {
            _swapChain.reset();
            return false;
        }
        _swapChain.attach( device, swapChain );

        if ( VulkanRHIUtil::enumerateVk( _listImage, "vkGetSwapchainImagesKHR", [device, this]( uint32* pCount, VkImage* pData )
        { return vkGetSwapchainImagesKHR( device, _swapChain.get(), pCount, pData ); } ) == false )
            return false;

        _imageFormat            = static_cast<uint32>( surfaceFormat.format );
        _actualBackBufferFormat = *picked;
        _colorSpace             = colorSpace;
        _rotation               = rotation;
        _imageIndex             = 0;
        _createdTransform       = static_cast<uint32>( capabilities.currentTransform );
        _listImageFence.assign( _listImage.size(), VK_NULL_HANDLE );
        _listImageUsed.assign( _listImage.size(), SW_FALSE );

        return createImageViews( device );
    }

    bool VulkanRHISwapChain::createImageViews( VkDevice device )
    {
        _listImageView.clear();
        for ( const VkImage image : _listImage )
        {
            VkImageViewCreateInfo createInfo{};
            createInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            createInfo.image                           = image;
            createInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
            createInfo.format                          = static_cast<VkFormat>( _imageFormat );
            createInfo.components.r                    = VK_COMPONENT_SWIZZLE_IDENTITY;
            createInfo.components.g                    = VK_COMPONENT_SWIZZLE_IDENTITY;
            createInfo.components.b                    = VK_COMPONENT_SWIZZLE_IDENTITY;
            createInfo.components.a                    = VK_COMPONENT_SWIZZLE_IDENTITY;
            createInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
            createInfo.subresourceRange.baseMipLevel   = 0;
            createInfo.subresourceRange.levelCount     = 1;
            createInfo.subresourceRange.baseArrayLayer = 0;
            createInfo.subresourceRange.layerCount     = 1;

            VkImageView imageView{ VK_NULL_HANDLE };
            if ( VulkanRHIUtil::isVkSuccess( vkCreateImageView( device, &createInfo, nullptr, &imageView ), "vkCreateImageView" ) == false )
            {
                _listImageView.clear(); // 앞서 만든 뷰를 놓는다
                return false;
            }
            _listImageView.emplace_back().attach( device, imageView );
        }
        return true;
    }

    bool VulkanRHISwapChain::ensureRenderPasses( VkDevice device )
    {
        if ( _renderPass.isValid() && _renderPassImageFormat == _imageFormat )
            return true;
        // 다시 만든 스왑체인의 포맷이 바뀌었다(표면이 다른 포맷만 준다 — 모니터 이동 · HDR 전환). 옛 포맷의 렌더 패스로 프레임버퍼를 만들면 첨부 포맷이 어긋난다.
        if ( _renderPass.isValid() )
            SW_LOG_INFO_ID( "Vulkan.SwapChainRenderPassFormatChanged", "The swap chain format changed (VkFormat %# -> %#) - rebuilding the swap chain render passes", _renderPassImageFormat, _imageFormat );
        destroyRenderPasses();
        // CLEAR 변종과 LOAD 변종. 한 프레임 안에서 백버퍼 렌더패스를 두 번 이상 여는 경우(그래프가 백버퍼에 그린 뒤 UI 를 얹는 경로)에 CLEAR 변종으로 다시 열면 앞의 내용이
        // 통째로 지워진다. 첨부 포맷 · 개수 · 샘플 수가 같아 프레임버퍼와 파이프라인은 두 렌더패스 모두와 호환된다(render pass compatibility).
        // LOAD 변종은 앞선 패스의 finalLayout 인 PRESENT_SRC 에서 시작한다.
        VulkanRHIRenderPassCache::VulkanRenderPassKey clearKey{};
        clearKey.addColor( _imageFormat, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR );
        const VkRenderPass clearPass = VulkanRHIRenderPassCache::createFromKey( device, clearKey );
        if ( clearPass != VK_NULL_HANDLE )
            _renderPass.attach( device, clearPass );
        VulkanRHIRenderPassCache::VulkanRenderPassKey loadKey{};
        loadKey.addColor( _imageFormat, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR );
        const VkRenderPass loadPass = VulkanRHIRenderPassCache::createFromKey( device, loadKey );
        if ( loadPass != VK_NULL_HANDLE )
            _renderPassLoad.attach( device, loadPass );
        if ( _renderPass.isValid() == false || _renderPassLoad.isValid() == false )
        {
            destroyRenderPasses();
            return false;
        }
        _renderPassImageFormat = _imageFormat;
        return true;
    }

    void VulkanRHISwapChain::destroyRenderPasses()
    {
        _renderPassLoad.reset();
        _renderPass.reset();
        _renderPassImageFormat = 0;
    }

    bool VulkanRHISwapChain::createFramebuffers( VkDevice device )
    {
        if ( ensureRenderPasses( device ) == false )
            return false;
        _listFramebuffer.clear();
        for ( const VulkanOwned<VkImageView>& imageView : _listImageView )
        {
            VkImageView             arrAttachment[] = { imageView.get() };
            VkFramebufferCreateInfo framebufferInfo{};
            framebufferInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            framebufferInfo.renderPass      = _renderPass.get();
            framebufferInfo.attachmentCount = 1;
            framebufferInfo.pAttachments    = arrAttachment;
            framebufferInfo.width           = getImageExtent()._width;
            framebufferInfo.height          = getImageExtent()._height;
            framebufferInfo.layers          = 1;
            VkFramebuffer framebuffer{ VK_NULL_HANDLE };
            if ( VulkanRHIUtil::isVkSuccess( vkCreateFramebuffer( device, &framebufferInfo, nullptr, &framebuffer ), "vkCreateFramebuffer" ) == false )
            {
                _listFramebuffer.clear(); // 앞서 만든 프레임버퍼를 놓는다
                return false;
            }
            _listFramebuffer.emplace_back().attach( device, framebuffer );
        }
        return true;
    }

    bool VulkanRHISwapChain::createSemaphores( VkDevice device, uint32 frameCountInFlight )
    {
        // acquire 세마포어는 프레임 슬롯으로, renderFinished 세마포어는 이미지 인덱스로 센다.
        // 두 개수는 다를 수 있으므로 각자 맞는 크기로 잡는다. 둘 다 이미지 수로 잡으면 드라이버가 인플라이트
        // 프레임 수보다 적은 이미지를 줄 때 범위 밖 접근이 된다.
        _listImageAvailableSemaphore.resize( frameCountInFlight );
        _listRenderFinishedSemaphore.resize( _listImage.size() );

        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

        const auto createAll = [&]( vector<VulkanOwned<VkSemaphore>>& listSemaphore )
        {
            for ( VulkanOwned<VkSemaphore>& ownedSemaphore : listSemaphore )
            {
                VkSemaphore semaphore{ VK_NULL_HANDLE };
                if ( VulkanRHIUtil::isVkSuccess( vkCreateSemaphore( device, &semaphoreInfo, nullptr, &semaphore ), "vkCreateSemaphore" ) == false )
                    return false;
                ownedSemaphore.attach( device, semaphore );
            }
            return true;
        };
        return createAll( _listImageAvailableSemaphore ) && createAll( _listRenderFinishedSemaphore );
    }

    void VulkanRHISwapChain::destroySemaphores()
    {
        _listRenderFinishedSemaphore.clear();
        _listImageAvailableSemaphore.clear();
    }

    void VulkanRHISwapChain::retireForRecreate()
    {
        // 지난 create 가 생성까지 가지 못해 물려줄 것이 남았는데 지금 것도 있으면, 지금 것을 넘기고 옛것은 놓는다(넘길 수 있는 것은 은퇴하지 않은 하나다). 이동 대입이 옛것을 놓는다.
        if ( _swapChain.isValid() )
            _retiredSwapChain = std::move( _swapChain );
        destroyCurrent();
    }

    void VulkanRHISwapChain::destroy()
    {
        destroyCurrent();
        _retiredSwapChain.reset();
    }

    void VulkanRHISwapChain::destroyAll()
    {
        // 스왑체인이 서피스 위에 있으므로 서피스가 마지막이다. 렌더 패스는 다음 `createFramebuffers` 가 다시 만든다.
        destroy();
        destroyRenderPasses();
        destroySemaphores();
        destroySurface();
    }

    void VulkanRHISwapChain::destroyCurrent()
    {
        // 프레임버퍼 → 이미지 뷰 → 스왑체인 순서다.
        _listFramebuffer.clear();
        _listImageView.clear();
        _swapChain.reset();
        // 스왑체인이 소유한 이미지이므로 핸들만 버린다. 쥐고 있던 이미지도 같이 사라진다 — 남기면 새 스왑체인에서 첫 acquire 를 건너뛰어 이미지 없이 그린다.
        _listImage.clear();
        _listImageFence.clear();
        _listImageUsed.clear();
        _imageIndex  = 0;
        _bImageHeld  = SW_FALSE;
        _acquireWait = nullptr;
    }

    VulkanSwapChainStatus VulkanRHISwapChain::waitForNextImage( VkDevice device, uint32 frameSlot )
    {
        if ( _swapChain.get() == nullptr || frameSlot >= _listImageAvailableSemaphore.size() )
            return VulkanSwapChainStatus::OutOfDate;
        _bImageCarriedOver = _bImageHeld;
        if ( _bImageHeld )
            return VulkanSwapChainStatus::Success;

        // UINT64_MAX 는 무한 대기다. 상한을 넘긴 Timeout 은 그 프레임만 건너뛴다(머리말).
        const uint64                timeoutNanoseconds = static_cast<uint64>( RHIFenceWait::kSlice.toNanoseconds() );
        const VkResult              result             = vkAcquireNextImageKHR( device, _swapChain.get(), timeoutNanoseconds,
                                                                                _listImageAvailableSemaphore[frameSlot].get(), VK_NULL_HANDLE, &_imageIndex );
        const VulkanSwapChainStatus status             = VulkanRHISwapChainInternal::toSwapChainStatus( result );
        if ( status == VulkanSwapChainStatus::Failed )
            SW_LOG_ERROR_ONCE_ID( "Vulkan.VkAcquireNextImageKHRFailedErrorCode", "vkAcquireNextImageKHR failed! Error code: %#", static_cast<int32>( result ) );
        // Suboptimal 도 이미지를 넘겨준 것이다 — 쥐고, 그 신호를 기다린다.
        if ( status == VulkanSwapChainStatus::Success || status == VulkanSwapChainStatus::Suboptimal )
        {
            _bImageHeld  = SW_TRUE;
            _acquireWait = _listImageAvailableSemaphore[frameSlot].get();
        }
        return status;
    }

    VkSemaphore VulkanRHISwapChain::takeImageWait()
    {
        const VkSemaphore wait = _acquireWait;
        _acquireWait           = nullptr;
        return wait;
    }

    VkFence VulkanRHISwapChain::exchangeImageFence( VkFence frameFence )
    {
        if ( _imageIndex >= _listImageFence.size() )
            return VK_NULL_HANDLE;
        // 이 이미지를 지난번에도 같은 프레임 슬롯이 썼으면 기다릴 것이 없다 — 그 펜스는 `beginFrame` 첫머리가 이미 기다렸고, 창별 스왑체인(`useSwapChain`)은 프레임 도중에
        // 획득하므로 그 펜스가 이미 리셋돼 이번 프레임을 제출하기 전에는 신호가 오지 않는다(기다리면 시한까지 서다 장치 소실이 된다 — Release 창 체인의 editor.screen ResizeWindow).
        const VkFence imageFence     = _listImageFence[_imageIndex];
        _listImageFence[_imageIndex] = frameFence;
        return imageFence != frameFence && _bImageCarriedOver == SW_FALSE ? imageFence : VK_NULL_HANDLE;
    }

    void VulkanRHISwapChain::removeImageFences()
    {
        std::fill( _listImageFence.begin(), _listImageFence.end(), VK_NULL_HANDLE );
    }

    VulkanSwapChainStatus VulkanRHISwapChain::present( VkQueue queue )
    {
        if ( _swapChain.get() == nullptr || _imageIndex >= _listRenderFinishedSemaphore.size() )
            return VulkanSwapChainStatus::OutOfDate;

        VkSemaphore    arrWaitSemaphore[] = { _listRenderFinishedSemaphore[_imageIndex].get() };
        VkSwapchainKHR arrSwapChain[]     = { _swapChain.get() };

        VkPresentInfoKHR presentInfo{};
        presentInfo.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores    = arrWaitSemaphore;
        presentInfo.swapchainCount     = 1;
        presentInfo.pSwapchains        = arrSwapChain;
        presentInfo.pImageIndices      = &_imageIndex;

        const VkResult result = vkQueuePresentKHR( queue, &presentInfo );
        // 성공이든 OutOfDate 든 이미지는 프레젠테이션 엔진으로 넘어갔다. 재생성 경로에서도 이미지 자체가 사라진다.
        _bImageHeld                        = SW_FALSE;
        const VulkanSwapChainStatus status = VulkanRHISwapChainInternal::toSwapChainStatus( result );
        if ( status == VulkanSwapChainStatus::Failed )
            SW_LOG_ERROR_ONCE_ID( "Vulkan.VkQueuePresentKHRFailedErrorCode", "vkQueuePresentKHR failed! Error code: %#", static_cast<int32>( result ) );
        return status;
    }

    bool VulkanRHISwapChain::takeCurrentImageFirstUse()
    {
        if ( _imageIndex >= _listImageUsed.size() || _listImageUsed[_imageIndex] != SW_FALSE )
            return false;
        _listImageUsed[_imageIndex] = SW_TRUE;
        return true;
    }

    VkImage VulkanRHISwapChain::getCurrentImage() const
    {
        if ( _imageIndex >= _listImage.size() )
            return VK_NULL_HANDLE;
        return _listImage[_imageIndex];
    }

    VkFramebuffer VulkanRHISwapChain::getCurrentFramebuffer() const
    {
        if ( _imageIndex >= _listFramebuffer.size() )
            return VK_NULL_HANDLE;
        return _listFramebuffer[_imageIndex].get();
    }

    VkSemaphore VulkanRHISwapChain::getRenderFinishedSemaphore() const
    {
        if ( _imageIndex >= _listRenderFinishedSemaphore.size() )
            return VK_NULL_HANDLE;
        return _listRenderFinishedSemaphore[_imageIndex].get();
    }
} // namespace sw
