/**
 * @file VulkanRHISwapChain.h
 * @brief 창 하나에 붙는 Vulkan 서피스 + 스왑체인입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanOwned.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIHandle.h"
#include "Engine/GraphicsCore/RHIFormat.h"

namespace sw
{
    /**
     * @enum VulkanSwapChainStatus
     * @brief acquire / present 결과 중 프레임 루프가 실제로 분기하는 네 가지입니다.
     * @details `VkResult` 를 그대로 내보내지 않는 이유는 두 가지입니다. 헤더에 Vulkan 열거형을 노출하지
     *          않으려는 것이 하나고(`VulkanRHIHandle.h` 참고), 40여 개 결과 코드 중 프레임 루프가
     *          정말 구분하는 것은 아래 값들뿐이라는 것이 다른 하나입니다.
     */
    enum class VulkanSwapChainStatus : uint8
    {
        Success,     ///< 그대로 쓸 수 있다
        Suboptimal,  ///< 쓸 수는 있지만 창과 어긋나 있음. 다시 만드는 편이 나음
        OutOfDate,   ///< 못 쓴다. 반드시 다시 만들어야 한다
        SurfaceLost, ///< 서피스가 사라졌다(VK_ERROR_SURFACE_LOST_KHR). 서피스부터 다시 만들어야 한다
        DeviceLost,  ///< 장치를 잃었다(VK_ERROR_DEVICE_LOST). 디바이스가 손실로 기록하고 더는 그리지 않는다
        Timeout,     ///< 시한 안에 이미지가 나오지 않았다(VK_TIMEOUT, 시한 0 이면 VK_NOT_READY). 쥔 이미지도 신호도 없다
        Failed,      ///< 그 밖의 실패 (원인 코드는 호출 지점에서 이미 로그로 남았다)
    };

    /**
     * @enum VulkanWsiKind
     * @brief 인스턴스 확장으로 고른, 서피스를 만드는 길입니다. `NativeSurfaceKind` 와 달리 같은 X11 창에서도 xlib 와 xcb 를 가릅니다.
     */
    enum class VulkanWsiKind : uint8
    {
        None,    ///< 아직 고르지 않았다(인스턴스 전)
        Win32,   ///< VK_KHR_win32_surface — HWND
        Xlib,    ///< VK_KHR_xlib_surface — Display* 와 X11 Window
        Xcb,     ///< VK_KHR_xcb_surface — Display* 에서 얻은 xcb 연결과 X11 Window
        Wayland, ///< VK_KHR_wayland_surface — wl_display* 와 wl_surface*
        Android, ///< VK_KHR_android_surface, ANativeWindow*(앱 수명 안에서 사라졌다 생긴다, `IRHIDevice::releaseSurface` · `restoreSurface`)
    };

    /**
     * @class VulkanRHISwapChain
     * @brief 창 하나의 서피스, 스왑체인, 백버퍼 이미지입니다. 만들고, 다시 만들고, 다음 이미지를 받고, 표시합니다.
     * @details Vulkan 은 다른 API 와 달리 백버퍼에 딸린 것이 많습니다. 이미지, 이미지 뷰, 프레임버퍼,
     *          그리고 "이 이미지를 써도 된다"(acquire)와 "이 이미지를 다 그렸다"(renderFinished)를
     *          알리는 세마포어 두 종류입니다. 모두 스왑체인의 수명과 같이 가므로 여기 모아 둡니다.
     *
     *          세마포어 두 종류는 인덱스가 다릅니다. acquire 세마포어는 인플라이트 프레임 슬롯
     *          (`frameSlot`)으로, renderFinished 세마포어는 스왑체인 이미지 인덱스로 셉니다. 드라이버가
     *          인플라이트 프레임 수보다 적은 이미지를 줄 수 있어서 두 개수가 같다는 보장이 없습니다.
     *          획득한 이미지를 표시하지 않고 끝난 프레임(무인 실행 · bPresent=false)은 그 이미지를 쥔 채로 다음 프레임에 넘긴다 —
     *          Vulkan 에는 present 말고 이미지를 돌려주는 길이 없어, 매 프레임 새로 획득하면 이미지가 바닥나 acquire 가 영원히 막힌다.
     * @note 프레임 슬롯(펜스, 커맨드 버퍼, 디스크립터 링)은 스왑체인의 것이 아니라 디바이스의 것입니다.
     *       그래서 `frameSlot` 을 인자로 받습니다. 스왑체인은 그 값을 보관하지 않습니다.
     *       메인 창과 다른 창(`IRHIDevice::createSwapChain`)이 같은 클래스 · 같은 규칙을 쓴다.
     */
    class VulkanRHISwapChain final : public IRHISwapChain
    {
    public:
        VulkanRHISwapChain();
        ~VulkanRHISwapChain() override                             = default;
        VulkanRHISwapChain( const VulkanRHISwapChain& )            = delete;
        VulkanRHISwapChain& operator=( const VulkanRHISwapChain& ) = delete;

        /**
         * @brief 창에 붙는 서피스를 만듭니다. 논리 디바이스보다 먼저 있어야 합니다.
         * @details 물리 디바이스를 고를 때 "이 큐 패밀리가 이 서피스에 present 할 수 있는가"를 묻기
         *          때문입니다. 그래서 서피스만 인스턴스 단계에서 먼저 만들어 둡니다.
         * @param wsiKind 인스턴스를 만들 때 고른 서피스 확장입니다. 이 플랫폼에서 만들 수 없는 종류(`None` 포함)는 대신하지 않고 false 입니다.
         */
        [[nodiscard]] bool createSurface( VkInstance instance, void* pWindowHandle, void* pDisplayHandle, VulkanWsiKind wsiKind );

        /** @brief 서피스를 파괴합니다. 스왑체인을 먼저 파괴한 뒤에 불러야 합니다(VUID-vkDestroySurfaceKHR-surface-01266). 인스턴스보다 먼저 부릅니다. */
        void destroySurface();

        /** @brief 백버퍼 포맷과 개수 요청값을 기억합니다. 서피스 능력으로 제한될 수 있습니다. */
        void setRequested( RHIFormat format, uint32 bufferCount );
        /**
         * @brief 색 공간 요청값을 바꿉니다. 다음 `create` 가 그 색 공간의 표면 포맷(`RHISwapChainDesc::getFormatFor` 의 포맷과 짝)을 고른다.
         * @param bColorSpaceExtension 인스턴스에 `VK_EXT_swapchain_colorspace` 를 켰는가 — 끈 인스턴스는 HDR 색 공간을 쓸 수 없어 SDR 만 받는다.
         */
        void setRequestedColorSpace( RHIColorSpace colorSpace, bool bColorSpaceExtension )
        {
            _requestedColorSpace  = colorSpace;
            _bColorSpaceExtension = bColorSpaceExtension ? SW_TRUE : SW_FALSE;
        }

        /**
         * @brief 스왑체인과 이미지 뷰를 만듭니다.
         * @details 요청 크기(창 크기, 논리)는 서피스가 고정 크기를 보고하면 무시됩니다(스펙 요구).
         * @param bVSync 장치의 VSync(`IRHIDevice::isVSyncEnabled`)입니다. Vulkan 은 present 호출에 동기화 인자가 없고 present 모드가 그 역할을 해서 만들 때 받는다(WebGPU `configure` 와 같다).
         * @return 서피스가 0 크기를 보고하면(창 최소화나 종료 중) false. 오류가 아니라 "지금은 못 만든다" 입니다.
         */
        [[nodiscard]] bool create( VkPhysicalDevice physicalDevice, VkDevice device, RHILogicalExtent requestedExtent, bool bVSync );

        /** @brief 이 스왑체인의 포맷으로 만든 렌더 패스에 맞는 프레임버퍼를 이미지마다 만듭니다. 렌더 패스는 없거나 포맷이 바뀌었으면 여기서 다시 짓는다(GPU 가 쉬는 자리에서만 부른다). */
        [[nodiscard]] bool createFramebuffers( VkDevice device );
        /** @brief 렌더 패스 둘을 파괴합니다. 스왑체인을 아주 버릴 때(창 닫기 · 장치 종료)만 부릅니다 — 다시 만들 때는 포맷이 같으면 그대로 쓴다. */
        void destroyRenderPasses();

        /** @brief acquire · renderFinished 세마포어를 만듭니다. `create` 로 이미지 수가 정해진 뒤에 부릅니다. */
        [[nodiscard]] bool createSemaphores( VkDevice device, uint32 frameCountInFlight );

        /** @brief 세마포어를 파괴합니다. 스왑체인을 다시 만들 때 이미지 수가 바뀔 수 있어 함께 갱신합니다. */
        void destroySemaphores();

        /** @brief 프레임버퍼, 이미지 뷰, 스왑체인을 파괴합니다(서피스는 남습니다). 물려줄 옛 스왑체인(`retireForRecreate`)도 놓는다. 논리 장치보다 먼저 부릅니다. */
        void destroy();
        /** @brief `destroy` 에 더해 렌더 패스 · 세마포어 · 서피스까지 놓습니다(창을 닫거나 서피스를 다시 만들 때). */
        void destroyAll();

        /**
         * @brief 다시 만들기 전에 프레임버퍼 · 이미지 뷰를 놓고 스왑체인 핸들은 다음 `create` 의 `oldSwapchain` 으로 물려줍니다(R-8).
         * @details 명세상 옛 스왑체인을 넘기면 표시 엔진이 자원을 넘겨받아 깜빡임 없이 바꾸고, 넘긴 옛 스왑체인은 생성이 실패해도 은퇴한다 — `create` 가 그 뒤 파괴한다.
         *          언리얼 `FVulkanSwapChain` 재생성과 같다.
         */
        void retireForRecreate();

        /**
         * @brief 이번 프레임에 그릴 이미지를 받아 옵니다. 성공하면 `getImageIndex()` 가 갱신됩니다.
         * @details 앞 프레임이 표시하지 않고 쥔 이미지가 있으면 다시 획득하지 않고 그것을 돌려준다(기다릴 세마포어도 없다).
         *          새로 획득했으면 그 신호를 이 프레임의 첫 제출이 기다려야 한다 — `takeAcquireWait` 로 꺼낸다.
         *          이미지가 GPU 대기 조각 하나(`RHIFenceWait::kSlice`) 안에 나오지 않으면 `Timeout` 이고 부르는 쪽은 그 프레임만 건너뛴다. 가린 · 최소화한 창의 FIFO 표시 엔진은 이미지를 오래 쥘 수 있어(사양상 정상)
         *          장치 소실로 보지 않는다. GPU 멈춤은 펜스 대기(`VulkanRHIDevice::waitForFence`)의 시한이 잡는다.
         * @param frameSlot 이번 프레임의 인플라이트 슬롯. 이 슬롯의 acquire 세마포어가 신호됩니다.
         */
        VulkanSwapChainStatus acquireNextImage( VkDevice device, uint32 frameSlot );
        /** @brief 방금 획득한 이미지의 acquire 세마포어를 꺼냅니다. 한 번 꺼내면 비웁니다. 물려받은 이미지면 VK_NULL_HANDLE 입니다. */
        VkSemaphore takeAcquireWait();
        /**
         * @brief 현재 이미지가 이 스왑체인에서 처음 쓰이면 true 를 돌려주고 쓰인 것으로 적습니다.
         * @details 스왑체인 이미지는 UNDEFINED 로 태어나고, 엔진은 쓰지 않는 동안 PRESENT_SRC 로 둔다고 본다(LOAD 렌더 패스 · 백버퍼 읽기 블릿 · present).
         *          present 는 PRESENT_SRC 를 요구한다(VUID-VkPresentInfoKHR-pImageIndices-01430, https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentInfoKHR.html).
         *          백버퍼에 쓰지 않는 프레임(resize 앞 프레임의 복사 건너뛰기, 획득 뒤 열리지 않은 패스)도 그 가정을 지키게, 획득한 자리에서
         *          `VulkanRHIDevice::prepareAcquiredImageForPresent` 가 true 면 UNDEFINED → PRESENT_SRC 로 옮긴다(메인 창과 다른 창 모두).
         */
        [[nodiscard]] bool takeCurrentImageFirstUse();
        /**
         * @brief 현재 이미지의 펜스 자리를 @p frameFence 로 바꾸고, 그 이미지를 마지막으로 쓴 다른 프레임의 펜스를 돌려줍니다. 부르는 쪽이 공통 GPU 대기로 기다린다(`VulkanRHIDevice::waitForFence`).
         * @details 마지막으로 쓴 프레임이 지금 프레임 슬롯(@p frameFence)이면 기다릴 것이 없다 — 부르는 쪽은 그 펜스를 `beginFrame` 에서 이미 기다렸다(리셋 뒤일 수 있다).
         * @return 기다릴 펜스입니다. 없으면 VK_NULL_HANDLE 입니다.
         */
        [[nodiscard]] VkFence exchangeImageFence( VkFence frameFence );
        /** @brief 이미지별 펜스 표를 비웁니다. 디바이스가 프레임 펜스를 다시 만들 때 부릅니다(표는 그 펜스의 사본이다). */
        void removeImageFences();

        /** @brief 현재 이미지를 화면에 표시합니다. 이 이미지의 renderFinished 세마포어를 기다립니다. 결과와 상관없이 이미지를 내려놓습니다. */
        VulkanSwapChainStatus present( VkQueue queue );

        /**
         * @brief 서피스의 지금 회전(`currentTransform`)이나 고정 크기(`currentExtent`)가 이 스왑체인을 만들 때와 달라졌는지입니다(다시 만들 까닭이 있는가).
         * @details `VK_SUBOPTIMAL_KHR` 만으로 다시 만들지 않는다 — Android 10+ 는 preTransform 이 currentTransform 과 다르면 표시마다 SUBOPTIMAL 을 준다
         *          (https://developer.android.com/games/optimize/vulkan-prerotation). 엔진은 90 · 180 · 270 은 currentTransform 으로 만들어 미리 돌리지만(`create`), 거울 회전 등
         *          엔진이 돌리지 않는 값은 IDENTITY 로 두고 합성기에 맡겨 SUBOPTIMAL 이 계속 온다 — 그마다 다시 만들면 같은 스왑체인을 프레임마다 다시 만든다.
         *          서피스가 정말 바뀌었을 때만 참이다: 고정 크기는 논리 크기(`getLogicalExtent`, 만들 때의 currentExtent)와, 회전은 만들 때의 currentTransform 과 대조한다.
         */
        [[nodiscard]] bool hasSurfaceChanged( VkPhysicalDevice physicalDevice ) const;

        bool isValid() const { return _swapChain.isValid(); }
        /** @brief 마지막 `create` 가 서피스 크기 0(최소화나 종료 중)이라 물러났는지입니다. 오류가 아니라 기다릴 상태입니다. */
        bool isSurfaceEmpty() const { return _bSurfaceEmpty; }

        uint32 getImageIndex() const { return _imageIndex; }
        uint32 getImageCount() const { return static_cast<uint32>( _listImage.size() ); }
        /** @brief 실제 스왑체인 이미지 크기입니다(프레임버퍼 · 렌더 영역 · 기본 뷰포트 · 블릿). 회전한 서피스면 논리 크기와 맞바뀐다. */
        RHIPhysicalExtent getImageExtent() const { return _rotation.getPhysicalExtent(); }
        /** @brief 논리 크기(사용자가 보는 방향)입니다. 창 크기와 대조하고 다시 만들 때 요청 크기로 쓴다. 돌리지 않으면 이미지 크기와 같다. */
        RHILogicalExtent getLogicalExtent() const override { return _rotation._logicalExtent; }
        /** @brief 엔진이 이미지를 미리 돌려 써야 하는 각도입니다(만들 때 서피스의 `currentTransform`, `create`). */
        RHISurfaceTransform getSurfaceTransform() const { return _rotation._transform; }
        /** @brief VkFormat 값입니다. 헤더에서 Vulkan 열거형을 쓰지 않으려고 uint32 로 보관합니다. */
        uint32 getImageFormat() const { return _imageFormat; }
        /** @brief 실제로 채택된 백버퍼 포맷입니다. 요청과 다를 수 있습니다. */
        RHIFormat getActualBackBufferFormat() const { return _actualBackBufferFormat; }
        /** @brief 실제로 채택된 색 공간입니다. 표면이 요청한 HDR 색 공간을 주지 않으면 SDR 이다(`create` 가 알린다). */
        RHIColorSpace getColorSpace() const { return _colorSpace; }
        /** @brief 표면이 받는 출력의 비트입니다(`makeColorSpaceBit` 들의 합 — 마지막 `create` 가 표면 포맷 목록에서 정한다). */
        uint8 getDisplayOutputSupport() const { return _displayOutputSupport; }

        /** @brief 표면 포맷을 다시 읽어 출력 능력을 고칩니다(창이 다른 모니터로 옮겨졌을 때). 읽지 못하면 앞 값을 둔다 — 잃은 표면은 다음 `create` 가 다룬다. */
        void refreshDisplayOutputSupport( VkPhysicalDevice physicalDevice );

        VkSurfaceKHR getSurface() const { return _surface.get(); }
        /** @brief 스왑체인 핸들입니다(HDR 마스터링 값 알리기 — `vkSetHdrMetadataEXT`). 없으면 VK_NULL_HANDLE 입니다. */
        VkSwapchainKHR getSwapChain() const { return _swapChain.get(); }

        /** @brief 현재 이미지입니다. 준비 안 됐으면 nullptr 입니다. */
        VkImage getCurrentImage() const;
        /** @brief 현재 이미지의 백버퍼 프레임버퍼입니다. 준비 안 됐으면 nullptr 입니다. */
        VkFramebuffer getCurrentFramebuffer() const;
        /**
         * @brief 이 스왑체인의 렌더 패스(loadOp = CLEAR)입니다. 없으면 VK_NULL_HANDLE 입니다.
         * @details 창마다 자기 포맷의 렌더 패스를 든다 — 주 창이 HDR 이어도 다른 창(에디터 도구 창)은 SDR 포맷 그대로 열리고 그려진다. 예전에는 주 창의 렌더 패스 하나를 나눠 써
         *          HDR 인 동안 새 창을 거절했고, HDR 로 바꾸면 열려 있던 창의 프레임버퍼가 어긋났다.
         */
        VkRenderPass getRenderPass() const { return _renderPass.get(); }
        /** @brief 같은 첨부의 loadOp = LOAD 변형입니다 — 한 프레임에 백버퍼를 두 번 이상 여는 길이 앞의 그림을 지우지 않게 고른다. */
        VkRenderPass getLoadRenderPass() const { return _renderPassLoad.get(); }
        /** @brief 현재 이미지의 renderFinished 세마포어입니다. 마지막 제출이 이것을 신호합니다. */
        VkSemaphore getRenderFinishedSemaphore() const;

    private:
        /** @brief 지금 이미지 포맷의 렌더 패스 둘(CLEAR · LOAD)을 확보합니다. `createFramebuffers` 안에서만 부릅니다. */
        [[nodiscard]] bool ensureRenderPasses( VkDevice device );
        /** @brief 표면 포맷을 @p outListFormat 에 읽고 거기서 출력 능력(`_displayOutputSupport`)을 정합니다. 표면 질의가 실패하거나 포맷이 없으면 false(능력은 그대로)입니다. */
        [[nodiscard]] bool readSurfaceFormats( VkPhysicalDevice physicalDevice, vector<VkSurfaceFormatKHR>& outListFormat );
        /** @brief 이미지마다 뷰를 만듭니다. `create` 안에서만 부릅니다. */
        [[nodiscard]] bool createImageViews( VkDevice device );
        /** @brief 프레임버퍼 · 이미지 뷰와 지금 스왑체인을 놓습니다(물려줄 옛 스왑체인은 남긴다). `destroy` · `retireForRecreate` 가 함께 쓴다. */
        void destroyCurrent();
        /** @brief 이 플랫폼의 창 시스템 호출로 서피스 핸들을 만듭니다. 소유는 `createSurface` 가 받습니다(플랫폼 갈래마다 돌아가는 자리가 여럿이라 만들기와 소유 받기를 나눈다). */
        [[nodiscard]] static bool createSurfaceHandle( VkInstance instance, void* pWindowHandle, void* pDisplayHandle, VulkanWsiKind wsiKind, VkSurfaceKHR& outSurface );

    private:
        // 소유 핸들은 먼저 만든 것(부모 쪽)이 위다 — 이 객체가 사라질 때 선언의 역순(렌더 패스 · 세마포어 · 프레임버퍼 · 뷰 · 스왑체인 · 서피스)으로 놓인다.
        VulkanOwned<VkSurfaceKHR, VkInstance> _surface;
        VulkanOwned<VkSwapchainKHR>           _swapChain;
        VulkanOwned<VkSwapchainKHR>           _retiredSwapChain; ///< 다음 `create` 가 `oldSwapchain` 으로 넘기고 파괴할 옛 스왑체인(`retireForRecreate`)

        vector<VkImage>                    _listImage; ///< 스왑체인이 소유한 이미지(핸들만 든다)
        vector<VulkanOwned<VkImageView>>   _listImageView;
        vector<VulkanOwned<VkFramebuffer>> _listFramebuffer;

        /// @brief 인플라이트 프레임 슬롯으로 셉니다.
        vector<VulkanOwned<VkSemaphore>> _listImageAvailableSemaphore;
        /// @brief 스왑체인 이미지 인덱스로 셉니다.
        vector<VulkanOwned<VkSemaphore>> _listRenderFinishedSemaphore;
        /// @brief 이미지 인덱스별로, 그 이미지를 마지막으로 쓴 디바이스 인플라이트 펜스입니다(소유하지 않는 사본).
        vector<VkFence> _listImageFence;
        /// @brief 이미지 인덱스별로, 이 스왑체인에서 한 번이라도 PRESENT_SRC 로 옮겼는지입니다(`takeCurrentImageFirstUse`).
        vector<uint8> _listImageUsed;
        /// @brief 방금 획득해 이 프레임의 첫 제출이 기다릴 세마포어입니다(`takeAcquireWait`).
        VkSemaphore _acquireWait;

        VulkanOwned<VkRenderPass> _renderPass;            ///< loadOp = CLEAR
        VulkanOwned<VkRenderPass> _renderPassLoad;        ///< loadOp = LOAD
        uint32                    _renderPassImageFormat; ///< 두 렌더 패스를 만든 이미지 포맷(VkFormat)

        uint32 _imageFormat;
        /// @brief 스왑체인의 preTransform(엔진 값, Identity 면 엔진이 돌리지 않는다)과 서피스의 currentExtent(논리 크기)입니다. 이미지 크기는 여기서 구한다(다른 백엔드와 같은 칸 하나).
        RHISurfaceRotation _rotation;
        uint32             _imageIndex;
        /// @brief 만들 때 서피스가 보고한 회전(VkSurfaceTransformFlagBitsKHR 값, `hasSurfaceChanged` 가 지금 값과 대조한다).
        uint32 _createdTransform;

        /// @brief 요청한 백버퍼 포맷입니다(계약값 `constant::render::kBackBufferFormat`).
        RHIFormat _requestedFormat;
        /// @brief 실제로 채택된 포맷입니다. 요청과 다르면 `IRHIDevice::getBackBufferFormat` 으로 드러납니다.
        RHIFormat _actualBackBufferFormat;
        /// @brief 요청한 색 공간입니다(`setRequestedColorSpace`). 포맷은 이것과 `_requestedFormat`(SDR 포맷)에서 정한다.
        RHIColorSpace _requestedColorSpace{ RHIColorSpace::SRGBNonLinear };
        /// @brief 채택한 색 공간입니다.
        RHIColorSpace _colorSpace{ RHIColorSpace::SRGBNonLinear };
        /// @brief 표면이 받는 출력의 비트입니다(SDR 비트는 늘 있다).
        uint8 _displayOutputSupport{ makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) };
        /// @brief 요청한 백버퍼 개수입니다. 0 이면 서피스 최소값 + 1 을 씁니다.
        uint32 _requestedBufferCount;
        /// @brief 마지막 `create` 가 서피스 크기 0 이라 물러났는지입니다. `create` 가 매번 다시 정합니다.
        uint8 _bSurfaceEmpty : 1;
        /// @brief 획득했지만 아직 표시하지 않은 이미지를 쥐고 있는가입니다. `present` · `destroy` 가 내린다.
        uint8 _bImageHeld : 1;
        /// @brief 인스턴스에 `VK_EXT_swapchain_colorspace` 를 켰는가입니다(`setRequestedColorSpace`). 끄면 HDR 색 공간을 받지 않는다.
        uint8 _bColorSpaceExtension : 1;
    };
} // namespace sw
