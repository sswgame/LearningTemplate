/**
 * @file RHI.h
 * @brief RHI 팩토리와 플랫폼 도우미입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/DecoratorChain.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    class CommandLine;
    class IRHIDevice;

    class IRenderSurface;

    /** @brief `-gv_rhiBackend`: 쓸 RHI 백엔드입니다. 개발 도구(백엔드 교체기 · 시나리오 실행기)도 이 심볼로 읽습니다. */
    SW_API SW_EXTERN_GLOBAL_VARIABLE( RHIBackend, gv_rhiBackend );

    /**
     * @class RHI
     * @brief 플랫폼과 백엔드에 맞는 IRHIDevice 를 만드는 팩토리입니다.
     */
    REFLECT( DevReflect )
    class SW_API RHI
    {
    public:
        REFLECT_BODY( DevReflect );
        // 백엔드 선택에 관한 질문 중
        /**
         * @brief 커맨드라인이 백엔드를 명시했는지, 명시했다면 무엇인지 반환합니다.
         * @details 이 질문은 두 곳에서 필요합니다. `Engine` 은 "명시했는가"를 묻고(안 했으면 설정
         *          기본값으로 덮습니다), `RHI::initialize` 는 "무엇인가"를 묻습니다. 이를 통해 쓸 수 없을 때
         *          조용히 폴백해도 되는지도 정합니다. 두 곳이 이 함수 하나로 답해야 `-vk` 와 `-gv_rhiBackend` 가
         *          같은 백엔드를 고를 때 같은 결과(쓸 수 없으면 에러)가 납니다.
         * @param commandLine 파싱이 끝난 커맨드라인
         * @param outBackend 명시했을 때만 채워집니다
         * @return 커맨드라인이 백엔드를 명시했으면 true
         */
        [[nodiscard]] static bool tryGetCommandLineBackend( const CommandLine& commandLine, RHIBackend& outBackend );

        // ------------------------------------------------------------------------------
        // 1) 수명: 복사/이동 금지, initialize/shutdown, 소프트 재생성
        // ------------------------------------------------------------------------------
        /** @brief 디바이스 없이 만듭니다. */
        RHI();

        /** @brief 복사를 금지합니다. */
        RHI( const RHI& ) = delete;
        /** @brief 이동을 금지합니다. */
        RHI( RHI&& ) = delete;
        /** @brief 디바이스를 정리합니다. */
        ~RHI();
        /** @brief 대입을 금지합니다. */
        RHI& operator=( const RHI& ) = delete;
        /** @brief 이동 대입을 금지합니다. */
        RHI& operator=( RHI&& ) = delete;

        /**
         * @brief 기본 백엔드로 디바이스를 초기화합니다.
         * @param pSurface 스왑체인을 붙일 표면(보통 활성 `GenericWindow`)입니다. RHI 는 창 시스템을 모르므로 부르는 쪽이 넘깁니다.
         *                 백엔드 교체(`recreateDevice`)도 같은 표면을 다시 씁니다.
         */
        [[nodiscard]] bool initialize( IRenderSurface* pSurface );
        /**
         * @brief VSync 를 정합니다(설정 · 사용자 설정이 부르는 입구 하나). 백엔드 교체 · 장치 다시 만들기도 이 값으로 장치를 세운다. CLI `-vsync` 는 장치가 덮는다.
         * @details 장치가 서 있으면 `IRHIDevice::setVSync` 로 곧바로 적용한다. 그때는 렌더 스레드가 멈춘 상태에서만 부른다.
         */
        void setVSync( bool bVSync );
        /** @brief 디바이스를 종료하고 모듈을 언로드합니다. */
        void shutdown();

        /** @brief 앱 재시작 없이 현재 디바이스를 파괴하고 백엔드를 다시 만듭니다. */
        [[nodiscard]] bool recreateDevice( RHIBackend backend );

        /** @brief gv_rhiBackend 가 바뀌면 백엔드 교체를 예약합니다. */
        void schedulePendingBackendChange( RHIBackend requested );
        /** @brief 대기 중인 백엔드 변경이 있는지 반환합니다. */
        bool hasPendingBackendChange() const { return _bPendingBackendChange == SW_TRUE; }
        /** @brief 대기 중인 백엔드를 가져가고 플래그(장치 다시 만들기 예약 포함)를 해제합니다. */
        RHIBackend consumePendingBackendChange();
        /**
         * @brief 잃은 장치를 같은 백엔드로 다시 만들도록 예약합니다(`RHIDeviceLostPolicy::Recreate`). 적용은 백엔드 교체와 같은 프레임 끝의 길이다(`hasPendingBackendChange`).
         * @details 같은 백엔드를 고른 교체는 보통 아무 일도 하지 않으므로 따로 표시한다(`isDeviceRecreatePending`).
         */
        void scheduleDeviceRecreate();
        /** @brief 잃은 장치의 다시 만들기가 예약돼 있으면 true 입니다. `consumePendingBackendChange` 가 지운다. */
        bool isDeviceRecreatePending() const { return _bPendingDeviceRecreate == SW_TRUE; }
        /**
         * @brief 이 백엔드가 장치를 잃은 뒤 같은 백엔드로 다시 만들 수 있으면 true 입니다. 열거자마다 정한다(새 백엔드는 컴파일에서 이 판정을 요구받는다).
         * @details DX11 · DX12 · Vulkan 은 새 장치를 만들고 자원을 다시 올리면 된다. OpenGL 은 컨텍스트 손실 뒤 창 픽셀 포맷이 한 번만 붙어(WGL) 창까지 다시 만들어야 하고,
         *          WebGPU 는 브라우저가 장치를 거둬 같은 어댑터를 다시 받는다는 보장이 없다 — 둘은 종료로 답한다.
         */
        [[nodiscard]] static bool canRecreateAfterDeviceLost( RHIBackend backend );
        /** @brief 커밋된 백엔드를 반환합니다. */
        RHIBackend getCommittedBackend() const { return _committedRHIBackend; }

        // ------------------------------------------------------------------------------
        // 2) 표시 이름 — 플랫폼 기본은 `RHIAvailability::getPlatformDefaultBackend`, 디바이스 생성은 서비스 `RHIBackendRegistrySubsystem::createDevice` 가 맡는다(정적 창구를 두지 않는다)
        // ------------------------------------------------------------------------------

        /** @brief 백엔드 열거형의 표시용 이름을 반환합니다. */
        static const utf8* getBackendTypeName( RHIBackend backend );

        // ------------------------------------------------------------------------------
        // 3) 조회 — initialize 이후
        // ------------------------------------------------------------------------------
        /** @brief 디바이스가 있는지 반환합니다. */
        bool hasDevice() const { return _device != nullptr; }

        /** @brief 활성 IRHIDevice 를 반환합니다. */
        IRHIDevice& getDevice() const { return *_device; }
        /** @brief 마지막 `initialize` 의 결과입니다. App 이 "이 기계에서 그 백엔드를 못 돌린다" 를 종료 코드로 알릴 때 읽습니다(`Engine::getRHIInitResult`). */
        RHIInitResult getInitResult() const { return _initResult; }

        // ------------------------------------------------------------------------------
        // 4) 개발 기능이 감싸는 칸
        // ------------------------------------------------------------------------------
        /**
         * @brief 바인드 시점 bindless 검사 칸입니다. 개발 기능이 검사 데코레이터를 더하고, 백엔드를 바꿔도 칸이 남아 다시 붙지 않아도 된다. 게임 스레드에서만 더하고 뺀다.
         * @details 데코레이터를 빼면 칸이 바로 사슬을 허문다. 병렬 기록이 사슬을 읽으므로 빼는 쪽이 먼저 렌더 스레드를 비운다(`IRHIDevice::flushRenderThread`).
         */
        DecoratorChain<IBindlessIndexValidator>& getBindlessIndexValidatorSlot() { return _bindlessIndexValidator; }
        /** @brief 검사 칸에 더하고 뺀 것을 사슬에 들입니다. 바뀐 것이 있으면 렌더 스레드를 비운 뒤 다시 짓는다(기록 워커가 사슬을 읽는다). 렌더러가 게임 스레드에서 패킷을 짓기 전에 부른다(`EngineRenderer::submitFrame`). */
        void applyBindlessIndexValidatorChanges();

    private:
        /**
         * @brief @p backend 의 장치를 만들어 표면 · VSync · bindless 검사 칸을 붙이고 초기화합니다. `initialize` 와 `recreateDevice` 가 함께 쓴다.
         * @return 성공이면 Succeeded, 만들지 못했으면 Failed, 초기화가 졌으면 장치가 알린 결과이고 그때 `_device` 는 비었다.
         */
        RHIInitResult initializeDevice( RHIBackend backend );
        /**
         * @brief 두 백엔드 중 하나라도 창 재생성을 요구하면(WGL 픽셀 포맷은 창에 한 번만 붙습니다) 표면을 다시 만듭니다.
         * @return 필요 없었거나 다시 만들었으면 true 입니다. 필요했는데 실패했으면 false 이며, 그 창에 새 디바이스를 만들면 안 됩니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool recreateSurfaceForSwap( IRenderSurface* pSurface, RHIBackend previousBackend, RHIBackend nextBackend );

    private:
        BindlessIndexValidatorBase              _bindlessIndexValidatorBase;
        DecoratorChain<IBindlessIndexValidator> _bindlessIndexValidator; ///< `_bindlessIndexValidatorBase` 를 감싼다. 디바이스보다 오래 산다(`_device` 보다 먼저 선언)
        unique_ptr<IRHIDevice>                  _device;
        IRenderSurface*                         _pSurface;

        RHIBackend             _pendingRHIBackend;
        RHIBackend             _committedRHIBackend;
        RHIInitResult          _initResult;
        uint8                  _bVSync                 : 1; ///< `setVSync` 의 값 — 장치를 새로 세울 때 넘긴다
        uint8                  _bPendingBackendChange  : 1;
        uint8                  _bPendingDeviceRecreate : 1; ///< 잃은 장치를 같은 백엔드로 다시 만들 예약(`scheduleDeviceRecreate`)
        [[maybe_unused]] uint8 _reserved               : 5;
    };
} // namespace sw
