/**
 * @file ShaderHotReloadSubsystem.h
 * @brief 기동 순서에서 ShaderHotReload 를 맡는 서브시스템입니다. `gv_shaderHotReload` 이 켜졌으면(Debug 기본, Release 는 시나리오가 켠다) 셰이더 라이브 리로드를 시작하고,
 *        꺼졌으면 자리만 둡니다(순서와 백엔드 교체의 재시작 목록이 구성마다 같습니다).
 * @details 재컴파일은 셰이더 바인딩 레이아웃 캐시 항목을 파괴하는데, 렌더러의 PSO 레이아웃 테이블과 패스 컨텍스트의 1-entry 캐시가 그 실체를
 *          가리키는 날 포인터를 보관하고 있습니다. 콜백은 게임 스레드(틱의 핫 리로드 블록)에서 불리고 렌더 스레드는 직전 패킷을 그리는 중이라, 렌더 스레드에
 *          맡겨 다음 프레임 기록 전에 반영합니다(`RenderThread::enqueueCommand`) — 렌더 스레드와 GPU 를 세우지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/LockedMulticastDelegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

namespace sw
{
    class FrameRendererSubsystem;
    struct RHIPipelineStateDesc;
    class RenderThreadSubsystem;
    class ShaderRecompiler;

    /**
     * @class ShaderHotReloadSubsystem
     * @brief 셰이더 재컴파일을 렌더러에 알리는 서브시스템입니다.
     */
    class SW_DEV_TOOLS_API ShaderHotReloadSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "ShaderHotReload", MemoryTag::Shader );
        /** @brief 에디터가 재컴파일 실패를 알림으로 띄우고 다시 컴파일을 건다(`EditorStatusViewModel::syncShaderReloadNotifications`). */
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules;

        /**
         * @brief @p frameRendererSubsystem 과 @p renderThreadSubsystem 은 이것보다 오래 삽니다(이것이 그들에 의존합니다).
         * @param compileRetryRegistration 셰이더 컴파일 실패의 다시 컴파일 창 등록(`ShaderCacheSubsystem::subscribeCompileRetryDialog`). 사람이 지켜보는 에디터 실행이 아니면 빈 토큰이다.
         *        캐시보다 먼저 놓아야 해서 이것이 든다 — 이 서브시스템은 셰이더 캐시에 의존하므로 캐시보다 먼저 사라진다.
         */
        ShaderHotReloadSubsystem( const FrameRendererSubsystem& frameRendererSubsystem, const RenderThreadSubsystem& renderThreadSubsystem, ShaderCompileRetrySubscription compileRetryRegistration );
        ~ShaderHotReloadSubsystem() override;

        ShaderHotReloadSubsystem( const ShaderHotReloadSubsystem& )            = delete;
        ShaderHotReloadSubsystem& operator=( const ShaderHotReloadSubsystem& ) = delete;

        /** @brief 실패해도 성공으로 칩니다. 개발 도구 하나 때문에 기동을 멈추지 않습니다. */
        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
        SubsystemHostMask       getSubsystemHost() const override;

        /** @brief 셰이더 라이브 리로드입니다. `gv_shaderHotReload` 이 꺼졌거나 시작하지 않았으면 nullptr 입니다(배포본은 DevTools 를 짓지 않는다). */
        ShaderRecompiler* findShaderRecompiler() const { return _bReady ? _shaderRecompiler.get() : nullptr; }

        /**
         * @brief @p listSourceFolder 의 셰이더로 만든 것(컴파일 결과 · PSO · 레이아웃)을 버립니다. 그 폴더의 소스를 지운 쪽이 부른다.
         * @details 리로드와 달리 옛 PSO 를 맡아 두지 않는다. 같은 자리에 다시 생긴 셰이더가 깨져 있으면 지운 소스의 그림이 남기 때문이다.
         *          컴파일 결과와 머티리얼 PSO 는 폴더를 가리지 않고 모두 버린다(드문 일이고 다음 요청이 구워 둔 것을 읽는다).
         */
        void discardShaders( const vector<string>& listSourceFolder );

        /** @brief 바뀐 셰이더 경로들을 렌더 스레드에서 받는 알림입니다(`subscribeRendererReload`). */
        using RendererReloadDelegate = Delegate<void( const vector<string>& listShaderPath )>;
        /**
         * @brief 주 렌더러(`FrameRenderer`) 밖에서 PSO 를 직접 든 렌더러(에디터 UI)가 셰이더 재컴파일을 받는 자리입니다.
         * @details 주 렌더러 · 화면 밖 렌더러가 PSO · 레이아웃을 고친 뒤 같은 렌더 스레드 일에서 부른다(렌더 스레드가 없으면 알린 스레드에서). 걸고 놓기는 어느 스레드에서나 한다 —
         *          놓기는 그 구독을 부르는 중인 알림이 돌아올 때까지 기다린다(`LockedMulticastDelegate`). 여기에 걸지 않은 PSO 는 리로드를 모른 채 옛 셰이더로 그린다.
         */
        [[nodiscard]] Subscription subscribeRendererReload( RendererReloadDelegate onReload );
        /**
         * @brief 컴파일은 됐지만 PSO(@p desc)를 다시 만들지 못해 리로드 앞의 PSO 로 되돌린 사실을 리로드 알림(`ShaderRecompiler::copyLastFailures`)에 싣습니다. 어느 스레드에서나 부른다.
         * @details 주 렌더러의 PSO 저장소는 제 알림(`FrameRenderer::subscribePSOKeptPrevious`)으로 여기에 닿고, 제 PSO 를 든 렌더러(에디터 UI)는 직접 부른다. 재컴파일기가 서지 않았으면 아무 일도 하지 않는다.
         */
        void reportPipelineKept( const RHIPipelineStateDesc& desc, string_view label );

    private:
        void onShaderRecompiled( const vector<string>& listShaderPath );
        /** @brief 바뀐 셰이더를 렌더러에 알립니다. @p bKeepsPrevious 가 false 면 맡아 둔 옛 머티리얼 PSO 도 놓습니다. */
        void notifyRenderers( const vector<string>& listShaderPath, bool bKeepsPrevious );

    private:
        /** @brief 렌더러 알림의 구독 목록입니다. 렌더 스레드에 맡긴 일이 이 서브시스템보다 늦게 돌아도 되게 공유해 든다. */
        using RendererReloadSignal = LockedMulticastDelegate<void( const vector<string>& )>;

        unique_ptr<ShaderRecompiler>     _shaderRecompiler;
        shared_ptr<RendererReloadSignal> _pRendererReload;          ///< `subscribeRendererReload` 의 구독들
        Subscription                     _keptPreviousSubscription; ///< 주 렌더러 PSO 저장소의 되돌림 알림 구독(백엔드 교체로 다시 서면 다시 건다)
        Subscription                     _recompiledSubscription;   ///< 재컴파일 알림 칸 구독(재컴파일기가 먼저 사라지면 무효가 된다)
        ShaderCompileRetrySubscription   _compileRetryRegistration; ///< 다시 컴파일 창 등록. 백엔드 교체로 다시 서도 그대로 둔다(만들 때 한 번 건다)
        const FrameRendererSubsystem&    _frameRendererSubsystem;
        const RenderThreadSubsystem&     _renderThreadSubsystem;
        uint8                            _bReady : 1;
    };
} // namespace sw
