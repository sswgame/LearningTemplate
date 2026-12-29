#include "pch.h"

#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"

namespace sw
{
    /**
     * @brief `-gv_shaderHotReload=1` — 재컴파일기(Ctrl+F8)를 세웁니다. 기본은 Debug 만 켠다(파일 감시 · 재컴파일 큐를 측정 빌드에 두지 않는다).
     * @details 개발 빌드(Release)는 셰이더 리로드 시나리오가 `<Launch>` 로 켠다. 언리얼 `r.ShaderDevelopmentMode` 자리.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_shaderHotReload, build::kDebug, "Build the shader hot reload recompiler (Ctrl+F8). On by default in Debug only; scenarios turn it on in Release" );

    ShaderHotReloadSubsystem::ShaderHotReloadSubsystem( const FrameRendererSubsystem& frameRendererSubsystem, const RenderThreadSubsystem& renderThreadSubsystem,
                                                        ShaderCompileRetrySubscription compileRetryRegistration )
        : _shaderRecompiler{ nullptr }
        , _pRendererReload{ sw::make_shared<RendererReloadSignal>() }
        , _keptPreviousSubscription{}
        , _compileRetryRegistration{ std::move( compileRetryRegistration ) }
        , _frameRendererSubsystem{ frameRendererSubsystem }
        , _renderThreadSubsystem{ renderThreadSubsystem }
        , _bReady{ SW_FALSE }
    {
    }

    ShaderHotReloadSubsystem::~ShaderHotReloadSubsystem() = default;

    SubsystemInitResult ShaderHotReloadSubsystem::initializeSubsystem()
    {
        if ( gv_shaderHotReload )
        {
            _bReady = SW_FALSE;
            if ( _shaderRecompiler == nullptr )
                _shaderRecompiler = make_unique<ShaderRecompiler>();
            _shaderRecompiler->initialize();
            _shaderRecompiler->registerAnyShaderRecompiled( SW_DELEGATE_METHOD( ShaderRecompiledDelegate, &ShaderHotReloadSubsystem::onShaderRecompiled, this ) );
            // 묶음 뒤 렌더 스레드에서 지는 PSO 생성(옛 PSO 로 되돌림)을 리로드 알림에 싣는다 — 저장소는 주 렌더러와 화면 밖 렌더러가 함께 쓴다.
            _keptPreviousSubscription =
                _frameRendererSubsystem.getFrameRenderer().subscribePSOKeptPrevious( SW_DELEGATE_METHOD( RenderPSOCache::KeptPreviousDelegate, &ShaderHotReloadSubsystem::reportPipelineKept, this ) );
            _bReady = SW_TRUE;
        }
        return SubsystemInitResult::Succeeded;
    }

    void ShaderHotReloadSubsystem::shutdownSubsystem()
    {
        _keptPreviousSubscription.reset(); // 부르는 중인 알림이 돌아온 뒤에 끝난다 — 그 뒤로는 재컴파일기에 닿지 않는다
        if ( _shaderRecompiler != nullptr )
        {
            _shaderRecompiler->unregisterAnyShaderRecompiled(); // 백엔드 교체로 다시 서면 다시 건다
            _shaderRecompiler->shutdown();
        }
        _bReady = SW_FALSE;
    }

    void ShaderHotReloadSubsystem::discardShaders( const vector<string>& listSourceFolder )
    {
        engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().clearCache();
        notifyRenderers( listSourceFolder, false ); // 경로는 부분 문자열로 맞춘다(`ShaderBindingLayoutCache::matchesShaderPath`) — 폴더면 그 아래 모두다
    }

    void ShaderHotReloadSubsystem::onShaderRecompiled( const vector<string>& listShaderPath )
    {
        notifyRenderers( listShaderPath, true );
    }

    Subscription ShaderHotReloadSubsystem::subscribeRendererReload( RendererReloadDelegate onReload )
    {
        return _pRendererReload->add( std::move( onReload ) );
    }

    void ShaderHotReloadSubsystem::reportPipelineKept( const RHIPipelineStateDesc& desc, string_view label )
    {
        // 재컴파일기는 한 번 만든 뒤 이 서브시스템이 사라질 때까지 그 객체다 — 렌더 스레드에서 읽어도 된다. 목록은 재컴파일기가 제 잠금으로 지킨다.
        if ( _shaderRecompiler != nullptr )
            _shaderRecompiler->reportPipelineKept( desc, label );
    }

    void ShaderHotReloadSubsystem::notifyRenderers( const vector<string>& listShaderPath, bool bKeepsPrevious )
    {
        // 목록 · 구독 목록 · 깃발은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태 하나로 붙잡는다.
        struct ReloadNotification
        {
            FrameRenderer*                   _pFrameRenderer{ nullptr };
            OffscreenSceneRenderers*         _pOffscreenRenderers{ nullptr };
            vector<string>                   _listShaderPath;
            shared_ptr<RendererReloadSignal> _pRendererReload;
            bool                             _bKeepsPrevious{ true };

            /** @brief 패스 PSO 의 앞단을 워커에 맡기고, 서면 `apply` 를 부르게 한다. 렌더러를 만지는 스레드에서 부른다. */
            static void request( const shared_ptr<const ReloadNotification>& pNotification )
            {
                pNotification->_pFrameRenderer->requestShaderReload( pNotification->_listShaderPath, SW_DELEGATE_LAMBDA( FrameRenderer::PassPSOReadyDelegate, [pNotification]()
                { pNotification->apply(); } ) );
            }
            /** @brief 렌더러마다 옛 PSO 를 빼고 새것을 끼운다. */
            void apply() const
            {
                _pFrameRenderer->onShaderRecompiled( _listShaderPath );
                if ( _bKeepsPrevious == false )
                    _pFrameRenderer->releaseMaterialPSOVariants();
                _pOffscreenRenderers->onShaderRecompiled( _listShaderPath );
                // 주 렌더러가 레이아웃 · PSO 를 고친 뒤다 — 제 PSO 를 든 렌더러(에디터 UI)가 새 바이트코드로 다시 만든다.
                _pRendererReload->broadcast( _listShaderPath );
            }
        };
        const shared_ptr<const ReloadNotification> pNotification = sw::make_shared<const ReloadNotification>(
            ReloadNotification{ &_frameRendererSubsystem.getFrameRenderer(), &_frameRendererSubsystem.getOffscreenRenderers(), listShaderPath, _pRendererReload, bKeepsPrevious } );
        // 렌더 스레드에 맡기고 기다리지 않는다 — 렌더 쪽 객체(PSO 캐시 · 패스 자원)는 렌더 스레드가 다음 프레임 기록 전에 고친다. 화면 밖 렌더러는 주 렌더러가 함께 쓰는 PSO 캐시를 다시 채운 뒤다.
        RenderThread* const pRenderThread = _renderThreadSubsystem.findRenderThread();
        if ( pRenderThread == nullptr )
        {
            // 렌더 스레드가 없으면 패킷을 실행하는 쪽이 없다 — 렌더러를 만지는 스레드가 이 스레드 하나다.
            const ScopedMemoryTag memoryScope{ FrameRendererSubsystem::kSubsystemMemoryTag }; // 다시 짓는 PSO 표는 렌더러의 것이다
            ReloadNotification::request( pNotification );
            pNotification->_pFrameRenderer->finishPassPSOChanges();
            return;
        }
        pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pNotification]( IRHIDevice& )
        { ReloadNotification::request( pNotification ); } ) );
    }

    span<const utf8* const> ShaderHotReloadSubsystem::getSubsystemDependencies() const
    {
        // 셰이더 캐시 뒤에 서야 캐시보다 먼저 사라져 다시 컴파일 창 등록을 놓는다.
        static constexpr const utf8* kArrDependency[] = { FrameRendererSubsystem::kSubsystemName, RenderThreadSubsystem::kSubsystemName, ShaderCacheSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemHostMask ShaderHotReloadSubsystem::getSubsystemHost() const
    {
        return EngineSubsystemHost::kClient;
    }
} // namespace sw
