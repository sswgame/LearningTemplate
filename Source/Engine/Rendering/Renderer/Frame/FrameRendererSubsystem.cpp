#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Data/Content/GlobalAssetPath.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettingsSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Graphics/View/RenderViewSettings.h"
#include "Engine/Rendering/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        // 렌더러를 세우고 고르는 변수 — 이 파일(게임 스레드)만 읽고 렌더러에는 읽은 파이프라인(`RenderPipelineRequest`) · 보기 모드를 넘긴다. 익명 이름공간이라 렌더 쪽 코드는 이름을 볼 수 없다.

        /**
         * @brief `-gv_forwardShading=1` 이면 엔진 렌더 설정의 계열에서 포워드 파일만 봅니다(언리얼 `r.ForwardShading` 자리).
         * @details 데스크톱의 기본은 디퍼드이고 Android · 웹의 계열은 포워드뿐이라 효과가 없다. 팩이 요구한 기능은 그대로 본다(DBuffer 데칼을 요구하면 깊이 프리패스 포워드).
         */
        SW_GLOBAL_VARIABLE( bool, gv_forwardShading, false, "계열에서 포워드 파이프라인만 고른다 (데스크톱 기본은 디퍼드)" );
        /**
         * @brief `-gv_compactColorBuffers=1` 이면 파이프라인의 좁은 색 형식 판(첨부의 `_compactFormat`)을 그립니다.
         * @details 사용자 설정 `graphics.compactColorBuffers` 가 가리키는 변수다(Android 는 기본으로 켠다). 화면 버퍼의 대역을 줄이는 대신 HDR 색의 정밀도가 낮다.
         */
        SW_GLOBAL_VARIABLE( bool, gv_compactColorBuffers, false, "장면 색 · 톤맵 · 블룸 버퍼를 좁은 형식으로 (사용자 설정 graphics.compactColorBuffers)" );
        /**
         * @brief `-gv_renderPipeline=<파이프라인 XML>` 이면 그 파이프라인으로 그립니다(포워드 선택 · 엔진 렌더 설정의 계열보다 우선하고, 팩이 요구한 기능을 보지 않습니다).
         * @details 평소에는 플랫폼 · 품질 단계의 계열(`RenderSettings::_listRenderPipeline`)에서 팩 요구 기능(`PackEngineSettings::_listRequiredRenderFeature`)을 받는 파일을 고른다.
         *          이 스위치는 측정 · 검증용으로 그것을 덮는다(2D 시나리오의 `engine/pipelines/forward/forward_2d_pipeline.xml` — 그림자 맵과 톤맵이 없다).
         */
        SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_renderPipeline, "", "이 파이프라인 XML 로 그린다 (guid: 참조나 에셋 경로, 비우면 엔진 렌더 설정의 계열 · gv_forwardShading)" );
        /**
         * @brief `-gv_viewMode=<이름>` 은 주 출력(게임 창)의 보기 모드입니다. 에디터 씬 뷰 툴바와 같은 값을 가리킨다(`RenderViewMode`).
         * @details 여기 있는 이유는 검증이다 — 뷰 모드가 정말로 픽셀을 바꾸는지 `-gv_screenshot` 으로 확인하려면 에디터를 띄우지 않고 모드를 고를 수 있어야 한다.
         *          명령줄은 열거자 이름만 받는다(숫자는 오류). 도는 중에 바꾸면(콘솔 · 시나리오) 다음 프레임부터 그 모드다(`onViewModeVariableChanged`).
         */
        SW_GLOBAL_VARIABLE( RenderViewMode, gv_viewMode, RenderViewMode::Lit, "주 출력 보기 모드 (RenderViewMode 열거자 이름, 예: Wireframe)" );

        struct FrameRendererSubsystemInternal
        {
            /** @brief 파이프라인을 고르는 변수마다 @p function( 변수 ) 을 부릅니다. 바뀌면 다시 고르는 구독 · 해제가 이 목록 하나를 돈다. */
            template <typename TFunction>
            static void forEachPipelineVariable( TFunction&& function )
            {
                function( gv_renderPipeline );
                function( gv_forwardShading );
                function( gv_compactColorBuffers );
            }

            /** @brief 파이프라인을 골라 읽습니다(게임 스레드). 렌더러는 읽은 것을 받는다. */
            static RenderPipelineRequest loadChosenPipeline( const RHISubsystem& rhiSubsystem )
            {
                const string                  commandLinePath = gv_renderPipeline.getPath();
                RenderPipelineRequest::Choice choice{};
                choice._commandLinePath     = commandLinePath;
                choice._listFamilyPath      = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render.makePipelineOrder();
                choice._listRequiredFeature = engine::EngineScopeUtil::getSubsystem<PackEngineSettings>()._listRequiredRenderFeature;
                choice._bForward            = gv_forwardShading;
                // 장치가 R11G11B10 첨부를 못 그리면 설정을 켜도 넓은 형식이다(`RHICapabilities::_bR11G11B10Attachment`). 부르는 쪽은 모두 장치가 선 뒤다.
                choice._bCompactColor = gv_compactColorBuffers && rhiSubsystem.findRHI()->getDevice().getCapabilities()._bR11G11B10Attachment != SW_FALSE;
                return RenderPipelineRequest::choose( choice );
            }
        };
    } // namespace

    FrameRendererSubsystem::FrameRendererSubsystem( unique_ptr<FrameRenderer> frameRenderer, const RHISubsystem& rhiSubsystem )
        : _frameRenderer{ std::move( frameRenderer ) }
        , _offscreenRenderers{ nullptr }
        , _packetBuilder{ nullptr }
        , _rhiSubsystem{ rhiSubsystem }
    {
        _packetBuilder      = make_unique<RenderPacketBuilder>();
        _offscreenRenderers = make_unique<OffscreenSceneRenderers>();
        _frameRenderer->registerToolStateOwner( *this );
    }

    FrameRendererSubsystem::~FrameRendererSubsystem()
    {
        _packetBuilder->destroy();
        _packetBuilder.reset();
        _offscreenRenderers.reset();
        _frameRenderer.reset();
    }

    SubsystemInitResult FrameRendererSubsystem::initializeSubsystem()
    {
        RHI* const pRHI = _rhiSubsystem.findRHI();
        if ( pRHI == nullptr )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.NoRHIDevice", "FrameRenderer needs a ready RHI device" );
            return SubsystemInitResult::Failed;
        }
        IRHIDevice& device = pRHI->getDevice();
        _packetBuilder->initialize( device, &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() );
        // 주 렌더러만 하는 일의 상대 — 화면 밖 씬 렌더러는 걸지 않는다(`FrameRenderer::Dependencies`). initialize 앞이다(파이프라인 로드가 렌더 타깃을 공개한다).
        FrameRenderer::Dependencies host{};
        host._pProfiler        = &engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        host._pExtensions      = engine::EngineScopeUtil::findSubsystem<RenderExtensionRegistrySubsystem>();
        host._pSimulationOnly  = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>();
        host._pPinnedMaterials = &engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();

        const RenderSettings& render = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
        host._pPinnedMaterials->setQualityCap( render._materialQualityLevel, render._maxShaderLOD ); // 단계가 바뀌면 onConfigReloaded 가 다시 넣는다
        _frameRenderer->linkDependencies( host );
        // 커맨드라인이 주 출력의 보기 모드를 정했으면 여기서 받는다(에디터 씬 뷰는 툴바가 따로 정한다).
        // 모드가 아닌 값(`Count` 표식, 에디터 · 콘솔이 숫자로 넣은 범위 밖 값)은 Lit 으로 바꾸지 않고 기동을 멈춘다 — 검증 실행이 다른 모드를 찍고 통과하면 안 된다.
        const RenderViewMode viewMode = gv_viewMode;
        if ( RenderViewModeInfo::isValidMode( static_cast<int32>( viewMode ) ) == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.Initialize", "initialize: -gv_viewMode=%# is not a view mode (0 .. %#)", static_cast<int64>( viewMode ), static_cast<int64>( RenderViewMode::Count ) - 1 );
            return SubsystemInitResult::Failed;
        }
        // 다시 읽기 횟수는 읽기 앞에 적는다 — 읽는 도중의 다시 읽기를 놓치지 않는다(`AssetReloadWatch::markSeen`).
        _pipelineReload.markSeen();
        const RenderPipelineRequest firstPipeline = FrameRendererSubsystemInternal::loadChosenPipeline( _rhiSubsystem );
        _chosenPipelinePath                       = firstPipeline._path;
        if ( _frameRenderer->initialize( &device, &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), RenderFrameSettings::capture(), firstPipeline,
                                         engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._occlusionCulling ) == false ) // 엔진 설정을 읽을 때 검사했다
        {
            SW_LOG_ERROR_ID( "FrameRenderer.FailedInitializeFrameRenderer", "Failed to initialize FrameRenderer!" );
            return SubsystemInitResult::Failed;
        }
        if ( viewMode != RenderViewMode::Lit )
            _frameRenderer->setViewMode( viewMode );
        GlobalVariableManager& globalVariables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
        bool                   bAllRegistered  = globalVariables.findVariableOf( gv_viewMode ) != nullptr;
        FrameRendererSubsystemInternal::forEachPipelineVariable( [&]( const auto& variable )
        { bAllRegistered = bAllRegistered && globalVariables.findVariableOf( variable ) != nullptr; } );
        if ( bAllRegistered == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.PipelineVariableGvRenderPipeline", "파이프라인을 고르는 변수(forEachPipelineVariable)나 gv_viewMode 가 등록되지 않았다" );
            return SubsystemInitResult::Failed;
        }
        // 품질 단계 · 플랫폼 층이 바뀌면(`ConfigSubsystem::applyRenderQuality`) 엔진 렌더 설정의 파이프라인이 바뀔 수 있다 — 고른 결과가 달라졌을 때만 바꾼다.
        ConfigSubsystem* const pConfigManager = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>();
        if ( pConfigManager == nullptr )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.NoConfigManager", "FrameRenderer needs the Config subsystem - the render quality tier chooses the pipeline" );
            return SubsystemInitResult::Failed;
        }
        // 실패한 초기화 뒤에는 `shutdownSubsystem` 이 불리지 않으므로 콜백은 실패할 자리가 더 없을 때 건다.
        const GlobalVariableChangedDelegate onPipelineChanged = SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &FrameRendererSubsystem::onPipelineVariableChanged, this );
        FrameRendererSubsystemInternal::forEachPipelineVariable( [&]( const auto& variable )
        { globalVariables.findVariableOf( variable )->registerValueChanged( onPipelineChanged ); } );
        globalVariables.findVariableOf( gv_viewMode )->registerValueChanged( SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &FrameRendererSubsystem::onViewModeVariableChanged, this ) );
        _configReloadedSubscription = pConfigManager->onConfigReloaded().add( SW_DELEGATE_METHOD( Delegate<void( const hashed_string& )>, &FrameRendererSubsystem::onConfigReloaded, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void FrameRendererSubsystem::onPipelineVariableChanged( GlobalVariableInfo* pVariable )
    {
        StringBuilder<constant::buffer::kMax256> changeBuilder;
        changeBuilder.appendFormat( "%#=%#", pVariable->_name, pVariable->getValueAsString() );
        requestPipelineChange( changeBuilder.toString(), FrameRendererSubsystemInternal::loadChosenPipeline( _rhiSubsystem ) );
    }

    void FrameRendererSubsystem::onViewModeVariableChanged( GlobalVariableInfo* pVariable )
    {
        const RenderViewMode viewMode = gv_viewMode;
        if ( RenderViewModeInfo::isValidMode( static_cast<int32>( viewMode ) ) )
            _frameRenderer->setViewMode( viewMode );
        else
            SW_LOG_ERROR_ID( "FrameRenderer.ViewModeVariable", "%#=%# 은 보기 모드가 아니다 - 주 출력은 지금 모드로 둔다", pVariable->_name, pVariable->getValueAsString() );
    }

    void FrameRendererSubsystem::onConfigReloaded( const hashed_string& configTypeName )
    {
        if ( ( configTypeName == EngineConfig::StaticType()->_fullyQualifiedName ) == false )
            return;
        const RenderSettings& render = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().setQualityCap( render._materialQualityLevel, render._maxShaderLOD );
        RenderPipelineRequest pipeline = FrameRendererSubsystemInternal::loadChosenPipeline( _rhiSubsystem );
        if ( pipeline._path == _chosenPipelinePath )
            return; // 품질 단계가 바뀌어도 고른 파이프라인이 같다(명령줄이 골랐거나 단계가 같은 계열을 적었다)
        requestPipelineChange( "render quality", pipeline );
    }

    void FrameRendererSubsystem::refreshReloadedPipeline()
    {
        // 파이프라인 XML(또는 그 `_base` 부모)을 다시 읽었다(에디터 핫 리로드 — 공유 캐시 `SharedAssetCache<RenderPipelineAsset>`). 지금 고른 경로를 새 판으로 다시 받는다.
        if ( _pipelineReload.takeChanged() == false )
            return;
        requestPipelineChange( "pipeline reloaded", FrameRendererSubsystemInternal::loadChosenPipeline( _rhiSubsystem ) );
    }

    void FrameRendererSubsystem::requestPipelineChange( const string& change, const RenderPipelineRequest& pipeline )
    {
        // 렌더 쪽 객체(렌더러 · PSO 캐시)는 렌더 스레드가 다음 프레임 기록 전에 고친다 — 렌더 스레드와 GPU 를 세우지 않는다(셰이더 리로드 `ShaderHotReloadSubsystem` 과 같은 길).
        // 옛 패스 자원은 디바이스가 그것을 쓴 프레임의 GPU 완료 뒤로 미뤄 놓는다(백엔드 해제 큐). 렌더 스레드는 변수도 파일도 읽지 않는다 — 부르는 쪽(게임 스레드)이 읽어 넘긴다.
        _chosenPipelinePath               = pipeline._path;
        RenderThread* const pRenderThread = engine::EngineScopeUtil::findSubsystem<RenderThread>();
        // 글 · 요청은 델리게이트 인라인 버퍼를 넘어 명령과 같이 사는 공유 칸에 둔다(파이프라인 바꾸기마다 한 번).
        struct PipelineChange
        {
            FrameRendererSubsystem* _pOwner{ nullptr };
            string                  _change;
            RenderPipelineRequest   _pipeline;

            /** @brief 새 파이프라인의 패스 PSO 를 워커에 맡기고, 서면 바꾼다. 그동안 렌더러는 지금 파이프라인으로 그린다(`FrameRenderer::requestPipeline`). */
            static void request( const shared_ptr<const PipelineChange>& pChange )
            {
                pChange->_pOwner->_frameRenderer->requestPipeline( pChange->_pipeline, SW_DELEGATE_LAMBDA( FrameRenderer::PassPSOReadyDelegate, [pChange]()
                { pChange->_pOwner->applyPipelineChange( pChange->_change, pChange->_pipeline ); } ) );
            }
        };
        const shared_ptr<const PipelineChange> pChange = make_shared<const PipelineChange>( PipelineChange{ this, change, pipeline } );
        if ( pRenderThread == nullptr || pRenderThread->isAttached() == false )
        {
            // 패킷을 실행하는 쪽이 없다 — 렌더러를 만지는 스레드가 이 스레드 하나이고, 기다려 줄 다음 프레임도 없다.
            PipelineChange::request( pChange );
            _frameRenderer->finishPassPSOChanges();
            return;
        }
        pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pChange]( IRHIDevice& )
        { PipelineChange::request( pChange ); } ) );
    }

    void FrameRendererSubsystem::applyPipelineChange( const string& change, const RenderPipelineRequest& pipeline )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 렌더 스레드가 없으면 바꾸기를 청한 쪽이 바로 부른다
        // 화면 밖 렌더러는 옛 파이프라인으로 지었고 PSO 캐시를 함께 쓴다 — 내리고 다음 그리기가 새 파이프라인으로 다시 짓는다.
        _offscreenRenderers->shutdown();
        if ( _frameRenderer->selectPipeline( pipeline ) == false )
            SW_LOG_ERROR_ID( "FrameRenderer.ChangedButPipelineCould", "%# but the pipeline could not be selected - %#", change.c_str(), _frameRenderer->getStatusMessage().c_str() );
        else
            SW_LOG_INFO_ID( "FrameRenderer.ChangedDrawing", "%# - drawing with %#", change.c_str(), _frameRenderer->getPipelinePath().c_str() );
    }

    void FrameRendererSubsystem::shutdownSubsystem()
    {
        GlobalVariableManager& globalVariables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
        FrameRendererSubsystemInternal::forEachPipelineVariable( [&]( const auto& variable )
        { globalVariables.findVariableOf( variable )->unregisterValueChanged(); } );
        globalVariables.findVariableOf( gv_viewMode )->unregisterValueChanged();
        _configReloadedSubscription.reset();
        _packetBuilder->shutdown();
        _offscreenRenderers->shutdown(); // 주 렌더러의 PSO 캐시를 빌려 쓴다 — 먼저 내린다
        _frameRenderer->shutdown();
    }

    span<const utf8* const> FrameRendererSubsystem::getSubsystemDependencies() const
    {
        // 렌더 파이프라인은 팩 설정이 요구한 기능(`<Engine><_listRequiredRenderFeature>`)을 받는 계열 파일이다. 2D 정렬 레이어 표는 엔진 파일이고 기동에서 Render2DSettings 가 읽는다.
        // 파이프라인 읽기는 블렌드 프리셋 표(`RenderBlendPresetTable::find`)를 찾는다 — EngineDefaultAssets 가 읽는다.
        // RHI 는 공장이 받아 의존이 적힌다(`ScopedEngineSubsystemFactory::get`).
        static constexpr const utf8* kArrDependency[] = { EngineDefaultAssetsSubsystem::kSubsystemName, PackEngineSettingsSubsystem::kSubsystemName, Render2DSettingsSubsystem::kSubsystemName,
                                                          TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SW_ENGINE_SUBSYSTEM( FrameRendererSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        unique_ptr<FrameRenderer> frameRenderer          = make_unique<FrameRenderer>(); // 공장이 도는 동안 형식의 용도 태그가 걸려 있다(`EngineSubsystemRegistration::Factory::_memoryTag`)
        FrameRendererSubsystem&   frameRendererSubsystem = scope.emplaceSubsystem<FrameRendererSubsystem>( std::move( frameRenderer ), scope.get<RHISubsystem>() );
        (void)scope.exposeMember( frameRendererSubsystem, frameRendererSubsystem.getFrameRenderer() );      // 새 범위 — 겹치지 않는다
        (void)scope.exposeMember( frameRendererSubsystem, frameRendererSubsystem.getOffscreenRenderers() ); // 화면 밖 씬 렌더러(진단 감시 값이 수를 읽는다)
    } );

    // 위 공장이 건 렌더러 둘의 서브시스템 칸. 비어 있을 수 있다 — 렌더러를 두지 않는 호스트(전용 서버 · 헤드리스 · 테스트 하네스)는 만들지 않는다.
    SW_ENGINE_SUBSYSTEM_SLOT( FrameRenderer );
    SW_ENGINE_SUBSYSTEM_SLOT( OffscreenSceneRenderers );
} // namespace sw
