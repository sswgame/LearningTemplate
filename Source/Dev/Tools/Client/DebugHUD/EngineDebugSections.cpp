/**
 * @file EngineDebugSections.cpp
 * @brief 엔진 기본 디버그 HUD 섹션입니다. 이미 있는 서비스(프로파일러, 씬, 물리, 오디오, 입력, 카메라, 디버그 값)에서 읽기만 합니다.
 * @details 섹션 본문은 HUD 가 켜져 있고 그 섹션이 켜져 있을 때만 4 Hz 로 불린다. 꺼진 섹션은 아무것도 읽지 않는다.
 *          네트워크 핑은 엔진에 연결 서비스가 없어 여기에 없다. 온라인 키트가 자기 .cpp 에 `SW_DEBUG_HUD_SECTION` 으로 등록한다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationRuntime.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/World/Navigation/NavDebugViewSubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/DebugHUD/DebugSceneStatLines.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/System/Console/DebugOverlaySubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kEngineDebugField{};
        template <>
        constexpr PrivateField<&InputSubsystem::_rawEvents> kEngineDebugField<struct RawEvents>{};
        template <>
        constexpr PrivateField<&SceneTransformHierarchy::_listDirtyRoot> kEngineDebugField<struct DirtyTransformRoots>{};
        template <>
        constexpr PrivateField<&SceneNavigationSubsystem::_pathQueue> kEngineDebugField<struct NavPathQueue>{};
        template <>
        constexpr PrivateField<&ScenePhysicsSubsystem::_pScene3D> kEngineDebugField<struct PhysicsScene3D>{};
        template <>
        constexpr PrivateField<&ScenePhysicsSubsystem::_pScene2D> kEngineDebugField<struct PhysicsScene2D>{};

        /**
         * @brief 받은 선을 디버그 드로우 큐로 옮기는 출구입니다. 디버그 HUD 범주(물리 · 내비)의 그리기가 쓴다.
         */
        class PhysicsDebugQueueRenderer final : public IPhysicsDebugRenderer
        {
        public:
            /** @brief @p category 는 선의 분류(범주 이름)입니다 — 에디터의 디버그 드로우 분류 토글이 먹는다. */
            PhysicsDebugQueueRenderer( IDebugDrawQueue& queue, const hashed_string& category )
                : _queue{ queue }
                , _category{ category }
            {
            }

            void drawLine( const float3& from, const float3& to, const float4& color ) override { _queue.drawLine( from, to, color, Duration::zero(), _category ); }

        private:
            IDebugDrawQueue& _queue;
            hashed_string    _category;
        };

        struct EngineDebugSectionsInternal
        {
            /** @brief 그래프 막대 높이의 상한(밀리초)입니다. 30 FPS 의 두 배이며, 넘는 프레임은 상한에 붙입니다. */
            static constexpr float32 kGraphMaxMilliseconds = 66.7f;
            /** @brief 메모리 섹션이 보이는 태그 수입니다(살아 있는 바이트가 큰 순). */
            static constexpr uint32 kMemoryTagLineCount = 4;
            static_assert( kMemoryTagLineCount <= kMemoryTagCount, "the memory section cannot list more tags than exist" );
            /** @brief Scenario 섹션의 긴 값(첫 실패 · 앞 단계) 줄 길이의 위쪽 한계(바이트)입니다 — HUD 패널이 화면을 가로지르지 않게. */
            static constexpr uint32 kFailureLineBytes = 72;
            /** @brief Scenario 섹션의 순서 값입니다 — 맨 위(지켜보는 사람이 가장 먼저 읽는 줄). */
            static constexpr int32 kScenarioSectionOrder = -100;

            static const utf8* getKeyboardFocusName( InputKeyboardFocus focus )
            {
                static constexpr auto kArrFocusName = EnumArray<InputKeyboardFocus, const utf8*>::makeKeyed( {
                    {      InputKeyboardFocus::Game,        "game"},
                    {        InputKeyboardFocus::UI,     "UI text"},
                    {InputKeyboardFocus::DevConsole, "dev console"},
                    {      InputKeyboardFocus::Tool, "tool window"},
                } );
                return focus < InputKeyboardFocus::Count ? kArrFocusName[focus] : "?";
            }

            static void writeFPS( DebugHUDSectionWriter& writer )
            {
                const DebugHUDRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<DebugHUDRegistrySubsystem>();
                float32                          arrSecond[DebugHUDRegistrySubsystem::kFrameHistoryCount];
                const uint32                     count = registry.copyFrameHistory( arrSecond );
                if ( count == 0 )
                    return;
                float32 total = 0.0f;
                float32 worst = 0.0f;
                float32 arrMillisecond[DebugHUDRegistrySubsystem::kFrameHistoryCount];
                for ( uint32 index = 0; index < count; ++index )
                {
                    total += arrSecond[index];
                    worst                 = MathUtil::max( worst, arrSecond[index] );
                    arrMillisecond[index] = arrSecond[index] * constant::time::kMillisecondsPerSecond;
                }
                const float32 average = total / static_cast<float32>( count );
                writer.addLineFormat( "FPS", "%.1f", average > 0.0f ? 1.0f / average : 0.0f );
                writer.addLineFormat( "frame", "%.2f ms (worst %.2f)", average * constant::time::kMillisecondsPerSecond, worst * constant::time::kMillisecondsPerSecond );
                for ( const DebugHUDRegistrySubsystem::FrameHitch& hitch : registry.getHitches() )
                {
                    fixed_string<constant::buffer::kMax32> label;
                    formatstring( label, "hitch frame %#", hitch._frameNumber );
                    writer.addLineFormat( label.view(), "%.2f ms", hitch._seconds * constant::time::kMillisecondsPerSecond );
                }
                writer.addGraph( arrMillisecond, count, kGraphMaxMilliseconds );
            }

            static void writeTiming( DebugHUDSectionWriter& writer )
            {
                FrameProfilerSubsystem& profiler  = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
                static const uint32     s_gtSlot  = profiler.registerScope( ProfileKey::kGameFrame.c_str() );
                static const uint32     s_rtSlot  = profiler.registerScope( ProfileKey::kRenderFrame.c_str() );
                static const uint32     s_gpuSlot = profiler.registerScope( ProfileKey::kGPUFrame.c_str(), &ProfileStatGroup::kGPUFrame );
                writer.addLineFormat( "game thread", "%.2f ms", profiler.getLastFrameMilliseconds( s_gtSlot ) );
                writer.addLineFormat( "render thread", "%.2f ms", profiler.getLastFrameMilliseconds( s_rtSlot ) );
                writer.addLineFormat( "GPU", "%.2f ms", profiler.getLastFrameMilliseconds( s_gpuSlot ) );
            }

            static void writeDraw( DebugHUDSectionWriter& writer )
            {
                FrameProfilerSubsystem& profiler    = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
                static const uint32     s_drawSlot  = profiler.registerScope( ProfileKey::kDrawIndirectCalls.c_str() );
                static const uint32     s_batchSlot = profiler.registerScope( ProfileKey::kDrawGPUBatchCount.c_str() );
                static const uint32     s_quadSlot  = profiler.registerScope( ProfileKey::kCanvasQuads.c_str() );
                writer.addLineFormat( "draw calls", "%#", profiler.getLastFrameCount( s_drawSlot ) );
                writer.addLineFormat( "GPU batches", "%#", profiler.getLastFrameCount( s_batchSlot ) );
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                writer.addLineFormat( "instances", "%#", pManager != nullptr ? pManager->getPrimitiveRegistry().getLiveSlotCount() : 0u );
                writer.addLineFormat( "UI quads", "%#", profiler.getLastFrameCount( s_quadSlot ) );
                // 렌더링 런타임 디버그 줄(언리얼 `stat rhi` · Godot Monitors 의 프리미티브 · VRAM): 삼각형은 주 시점 씬 드로우의 상한(GPU 컬링 전), 전이는 그래프가 낸 수.
                static const uint32 s_transitionSlot = profiler.registerScope( ProfileKey::kGraphTransitions.c_str() );
                writer.addLineFormat( "graph transitions", "%#", profiler.getLastFrameCount( s_transitionSlot ) );
                if ( RenderDebugRegistrySubsystem* const pDebug = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
                {
                    pDebug->requestStats(); // 보이는 동안만 렌더러가 센다
                    const RenderFrameStats stats = pDebug->getStats();
                    if ( stats._serial != 0 )
                        writer.addLineFormat( "triangles", "%# at most (%# draws)", stats._triangleCount, stats._drawCount );
                }
                const RHISubsystem* const pRHISubsystem = engine::EngineScopeUtil::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI          = pRHISubsystem != nullptr ? pRHISubsystem->findRHI() : nullptr;
                if ( pRHI != nullptr && pRHI->hasDevice() )
                    writer.addLineFormat( "GPU memory", "%.1f MB", DebugHUDSectionWriter::toMegabytes( pRHI->getDevice().getMemoryTracker().getTrackedBytes() ) );
            }

            static void writeMemory( DebugHUDSectionWriter& writer )
            {
                const MemoryProfiler* pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
                if ( pProfiler == nullptr || pProfiler->isTrackingEnabled() == false )
                {
                    // 태그 집계(Debug 의 MemoryProfiler)가 없는 구성이다. C 런타임 힙만 본다.
                    writer.addLineFormat( "CRT heap", "%.1f MB", DebugHUDSectionWriter::toMegabytes( MemoryProfiler::getPlatformHeapBytes() ) );
                    return;
                }
                writer.addLineFormat( "live", "%.1f MB", DebugHUDSectionWriter::toMegabytes( pProfiler->getLiveAllocatedBytes() ) );
                const array<MemoryTag, kMemoryTagCount> arrTag = pProfiler->makeTagOrderByLiveBytes();
                for ( uint32 index = 0; index < kMemoryTagLineCount; ++index )
                {
                    const uint64 bytes = pProfiler->getStats( arrTag[index] )._currentAllocatedBytes;
                    if ( bytes == 0 )
                        break;
                    writer.addLineFormat( Memory::getMemoryTagName( arrTag[index] ), "%.1f MB", DebugHUDSectionWriter::toMegabytes( bytes ) );
                }
            }

            static void writeObjects( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const DebugSceneStatLines::ObjectCount& count = DebugSceneStatLines::countObjects( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "objects", "%#", count._objectCount );
                writer.addLineFormat( "components", "%#", count._componentCount );
                writer.addLineFormat( "dirty transform roots", "%#", static_cast<uint32>( kEngineDebugField<DirtyTransformRoots>.read( pManager->getTransformHierarchy() ).size() ) );
            }

            static void writePhysics( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                DebugSceneStatLines::writePhysics( writer, pManager->getSubsystem<sw::ScenePhysicsSubsystem>() );
            }

            /** @brief 강체 물리의 바디 셰이프 · 캐릭터 캡슐을 선으로 그립니다. */
            static void drawPhysics( const DebugHUDSectionDraw& draw )
            {
                PhysicsDebugQueueRenderer        renderer{ draw._queue, hashed_string( "physics" ) };
                const sw::ScenePhysicsSubsystem& physics = draw._scene.getObjectManager()->getSubsystem<sw::ScenePhysicsSubsystem>();
                if ( const auto& pScene3D = kEngineDebugField<PhysicsScene3D>.read( physics ) )
                    pScene3D->drawDebug( renderer );
                if ( const auto& pScene2D = kEngineDebugField<PhysicsScene2D>.read( physics ) )
                    pScene2D->drawDebug( renderer );
            }

            static void writeAudio( DebugHUDSectionWriter& writer )
            {
                const AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
                if ( pAudio == nullptr || pAudio->isInitialized() == false )
                {
                    DebugSceneStatLines::writeAudio( writer, nullptr );
                    return;
                }
                const AudioEngineStats stats = pAudio->getEngine().getStats();
                DebugSceneStatLines::writeAudio( writer, &stats );
            }

            static void writeInput( DebugHUDSectionWriter& writer )
            {
                const InputSubsystem& input = engine::EngineScopeUtil::getSubsystem<InputSubsystem>();
                writer.addLine( "device", LocalizedText::findEnum( input.getActiveGlyphStyle() ) );
                writer.addLine( "keyboard", getKeyboardFocusName( input.getKeyboardFocus() ) );
                if ( const MouseDevice* pMouse = input.getMouse() )
                {
                    const int2 position = pMouse->getPosition();
                    writer.addLineFormat( "mouse", "%#, %#%#", position._x, position._y, input.isMouseLockActive() ? " (locked)" : "" );
                }
                writer.addLineFormat( "raw events waiting", "%#", kEngineDebugField<RawEvents>.read( input ).getCount() );
                if ( input.isVirtualInputAttached() )
                    writer.addLine( "virtual", input.isOSInputSuppressed() ? "exclusive" : "mixed" );
            }

            static void writeCamera( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const CameraComponent*   pCamera  = pManager != nullptr ? pManager->getCameraRegistry().selectCamera( CameraRole::Game ) : nullptr;
                if ( pCamera == nullptr )
                {
                    writer.addLine( "camera", "none" );
                    return;
                }
                const float3 position = pCamera->getCameraPosition();
                const float3 forward  = pCamera->getCameraForward();
                writer.addLineFormat( "position", "%.2f, %.2f, %.2f", position._x, position._y, position._z );
                writer.addLineFormat( "forward", "%.2f, %.2f, %.2f", forward._x, forward._y, forward._z );
                if ( pCamera->isOrthographic() )
                    writer.addLineFormat( "ortho height", "%.2f", pCamera->getOrthoHeight() );
                else
                    writer.addLineFormat( "FOV", "%.1f deg", pCamera->getFieldOfViewY() * MathUtil::kRadianToDegree );
            }

            /**
             * @brief 자동화 시나리오의 진행 · 판정 상태입니다(`IAutomationRuntime::findRunStatus` 를 읽기만 한다 — 실행기는 HUD 를 모른다).
             * @details 통과 · 진행은 중립 색, 실패 · 처리하지 않은 로그만 경고색이다. 체인이면 단계 n/N 과 앞 단계의 결과를 함께 낸다.
             */
            static void writeScenario( DebugHUDSectionWriter& writer )
            {
                const IAutomationRuntime* const  pRuntime = engine::EngineScopeUtil::findSubsystem<IAutomationRuntime>();
                const AutomationRunStatus* const pStatus  = pRuntime != nullptr ? pRuntime->findRunStatus() : nullptr;
                if ( pStatus == nullptr )
                {
                    writer.addLine( "scenario", "none" );
                    return;
                }
                const AutomationRunStatus& status = *pStatus;
                if ( status._stageCount > 1 )
                    writer.addLineFormat( "scenario", "%# (%#/%#)", status._scenarioName.c_str(), status._stageIndex + 1, status._stageCount );
                else
                    writer.addLine( "scenario", status._scenarioName );
                writer.addLineFormat( "step", "%# %#", status._stepNumber, status._stepType.empty() ? "-" : status._stepType.c_str() );
                const bool bRunning = status._result == AutomationResult::Running;
                const bool bGood    = AutomationRunResult::isPassedOrSkipped( status._result );
                // 진행 중의 실패는 이미 적혀 끝에서 Failed 가 된다 — 진행 중이어도 경고색이다.
                const bool bWarn = ( bRunning == false && bGood == false ) || status._failureCount > 0;
                writer.addLine( "state", bRunning ? "running" : EnumNameCache::getEnumName( status._result ), bWarn ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral );
                // 끝난 단계는 판정 값 한 줄(종류 · 까닭)을 낸다 — 끝 줄 · 보고와 같은 값이다.
                if ( bRunning == false && status._resultLine.empty() == false )
                    writer.addLine( "result", StringUtil::truncateWithEllipsis( status._resultLine, kFailureLineBytes ), bGood ? DebugHUDLineStyle::Neutral : DebugHUDLineStyle::Warning );
                if ( status._failureCount > 0 )
                {
                    // 첫 실패 줄만 — HUD 한 줄 폭에 맞춰 자른다(전문은 로그 · 보고에 있다).
                    StringBuilder<constant::buffer::kMax256> failureBuilder;
                    failureBuilder.appendFormat( "%# - %#", status._failureCount, status._firstFailure.c_str() );
                    const string failure = failureBuilder.toString();
                    writer.addLine( "failures", StringUtil::truncateWithEllipsis( failure, kFailureLineBytes ), DebugHUDLineStyle::Warning );
                }
                // 진행 중에는 모은 Warning · Error 수(허용 판정 전 — 중립), 끝나면 로그 게이트가 처리하지 않은 줄 수(있으면 경고색).
                const bool                             bUnhandledLog = bRunning == false && status._warningErrorCount > 0;
                fixed_string<constant::buffer::kMax32> warningErrorText;
                formatstring( warningErrorText, "%#", status._warningErrorCount );
                writer.addLine( bRunning ? "warn/error" : "unhandled log", warningErrorText.view(), bUnhandledLog ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral );
                writer.addLineFormat( "frame", "%#", status._frame );
                if ( status._previousStageName.empty() == false )
                {
                    const bool                               bPreviousGood = AutomationRunResult::isPassedOrSkipped( status._previousStageResult );
                    StringBuilder<constant::buffer::kMax256> previousBuilder;
                    previousBuilder.appendFormat( "%# %#", status._previousStageName.c_str(), EnumNameCache::getEnumName( status._previousStageResult ) );
                    if ( bPreviousGood == false && status._previousStageResultLine.empty() == false )
                        previousBuilder.appendFormat( ": %#", status._previousStageResultLine.c_str() );
                    const string previous = previousBuilder.toString();
                    writer.addLine( "previous", StringUtil::truncateWithEllipsis( previous, kFailureLineBytes ), bPreviousGood ? DebugHUDLineStyle::Neutral : DebugHUDLineStyle::Warning );
                }
            }

            static void writeOverlay( DebugHUDSectionWriter& writer )
            {
                // 게임이 쓴 디버그 값(`DebugOverlaySubsystem`)이다. 에디터 게임 뷰의 줄과 같은 것이다.
                vector<DebugOverlaySubsystem::Row> listRow;
                engine::EngineScopeUtil::getSubsystem<DebugOverlaySubsystem>().collectRows( listRow );
                if ( listRow.empty() )
                    writer.addLine( "values", "none" );
                for ( const DebugOverlaySubsystem::Row& row : listRow )
                {
                    writer.addLine( row._key, row._value );
                }
            }

            /** @brief HUD 섹션 순서 — NPC 섹션(230) 바로 아래다(대상 NPC 의 판단 다음에 그 길찾기를 읽는다). 섹션은 공개 조회만 읽는다(배포 엔진에는 HUD 가 없다). */
            static constexpr int32 kStreamSectionOrder = 231;

            // 내비 범주(선 · 걷는 면) — 스트리밍 섹션 아래에 이어 놓는다.
            static constexpr int32 kMeshSectionOrder     = 232;
            static constexpr int32 kAgentSectionOrder    = 233;
            static constexpr int32 kObstacleSectionOrder = 234;
            static constexpr int32 kSurfaceSectionOrder  = 235;

            static void drawFlags( const DebugHUDSectionDraw& draw, const utf8* pCategory, NavDebugDrawFlag flags )
            {
                PhysicsDebugQueueRenderer renderer{ draw._queue, hashed_string( pCategory ) };
                draw._scene.getObjectManager()->getSubsystem<NavDebugViewSubsystem>().drawLines( renderer, flags );
            }

            static void drawStream( const DebugHUDSectionDraw& draw ) { drawFlags( draw, "navstream", NavDebugDrawFlag::Cluster ); }
            static void drawMesh( const DebugHUDSectionDraw& draw ) { drawFlags( draw, "navmesh", NavDebugDrawFlag::Mesh ); }
            static void drawAgents( const DebugHUDSectionDraw& draw ) { drawFlags( draw, "navagents", NavDebugDrawFlag::Path | NavDebugDrawFlag::Velocity ); }
            static void drawObstacles( const DebugHUDSectionDraw& draw ) { drawFlags( draw, "navobstacles", NavDebugDrawFlag::Obstacle ); }
            static void drawSurface( const DebugHUDSectionDraw& draw ) { draw._scene.getObjectManager()->getSubsystem<NavDebugViewSubsystem>().updateSolidView( draw._bShown ); }

            /** @brief 디버그 HUD `navstream` — 종류마다 타일(내비 데이터 청크) 로드 상태 · 대략 그래프 · 먼 경로 수, 대상 에이전트의 먼 경로 상태입니다. */
            static void writeStreamSection( DebugHUDSectionWriter& writer )
            {
                GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "navigation", "no active scene" );
                    return;
                }
                vector<NavStreamStats> listStats;
                pManager->getSubsystem<NavDebugViewSubsystem>().collectStreamStats( listStats );
                if ( listStats.empty() )
                    writer.addLine( "navmesh", "none prepared" );
                for ( const NavStreamStats& stats : listStats )
                {
                    const string_view                      name = stats._agentType.empty() ? string_view( "default" ) : string_view( stats._agentType.c_str() );
                    fixed_string<constant::buffer::kMax64> label;
                    formatstring( label, "%# tiles", name );
                    writer.addLineFormat( label, "%# / %# loaded, %# loading", stats._loadedTileCount, stats._streamTileCount, stats._loadingTileCount );
                    if ( stats._failedTileCount > 0 )
                    {
                        fixed_string<constant::buffer::kMax32> failedCount;
                        formatstring( label, "%# failed tiles", name );
                        formatstring( failedCount, "%#", static_cast<uint64>( stats._failedTileCount ) );
                        writer.addLine( label, failedCount, DebugHUDLineStyle::Warning );
                    }
                    formatstring( label, "%# clusters", name );
                    writer.addLineFormat( label, "%# nodes, %# edges", stats._clusterCount, stats._clusterEdgeCount );
                    formatstring( label, "%# routes", name );
                    writer.addLineFormat( label, "%# coarse, %# virtual, %# replans", stats._coarseRouteAgentCount, stats._virtualAgentCount, stats._replanCount );
                }
                writer.addLineFormat( "path requests waiting", "%#", kEngineDebugField<NavPathQueue>.read( pManager->getSubsystem<SceneNavigationSubsystem>() ).getPendingCount() );
                const DebugHUDRegistrySubsystem* pRegistry = engine::EngineScopeUtil::findSubsystem<DebugHUDRegistrySubsystem>();
                const GameObjectHandle           target    = pRegistry != nullptr ? pRegistry->getTarget() : GameObjectHandle{};
                const GameObject*                pTarget   = target.isValid() ? pManager->resolveGameObject( target ) : nullptr;
                const NavMeshAgentComponent*     pAgent    = pTarget != nullptr ? pTarget->getComponent<NavMeshAgentComponent>() : nullptr;
                if ( pAgent == nullptr )
                    return;
                const utf8* pMode = pAgent->isInVirtualMove() ? "virtual (coarse graph)" : ( pAgent->isFollowingCoarseRoute() ? "intermediate target" : "fine path" );
                writer.addLine( "agent", pTarget->getName().view() );
                writer.addLine( "agent route", pMode );
                // 다시 계획한 수는 런타임이 읽지 않아 접근자 없이 개발 구성 반사 칸으로 읽는다.
                const uint32 replanCount = NavMeshAgentComponent::StaticType()->requireCodeProperty( hashed_string( "_routeReplanCount" ) ).getValue<uint32>( pAgent );
                writer.addLineFormat( "agent replans", "%# (%# coarse points)", replanCount, static_cast<uint32>( pAgent->getCoarseRoutePoints().size() ) );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( fps, "fps", "Frame rate", 0, DebugHUDSectionFlag::DefaultOn, &EngineDebugSectionsInternal::writeFPS );
    SW_DEBUG_HUD_SECTION( timing, "timing", "Thread times", 10, DebugHUDSectionFlag::DefaultOn | DebugHUDSectionFlag::UsesFrameProfiler,
                          &EngineDebugSectionsInternal::writeTiming );
    SW_DEBUG_HUD_SECTION( draw, "draw", "Rendering", 20, DebugHUDSectionFlag::UsesFrameProfiler, &EngineDebugSectionsInternal::writeDraw );
    SW_DEBUG_HUD_SECTION( memory, "memory", "Memory", 30, DebugHUDSectionFlag::None, &EngineDebugSectionsInternal::writeMemory );
    SW_DEBUG_HUD_SECTION( objects, "objects", "Scene", 40, DebugHUDSectionFlag::DefaultOn, &EngineDebugSectionsInternal::writeObjects );
    SW_DEBUG_HUD_CATEGORY( physics, "physics", "Physics", 50, DebugHUDSectionFlag::None, &EngineDebugSectionsInternal::writePhysics, &EngineDebugSectionsInternal::drawPhysics, "Physics" );
    SW_DEBUG_HUD_CATEGORY( audio, "audio", "Audio", 60, DebugHUDSectionFlag::None, &EngineDebugSectionsInternal::writeAudio, nullptr, "Audio" );
    SW_DEBUG_HUD_CATEGORY( input, "input", "Input", 70, DebugHUDSectionFlag::None, &EngineDebugSectionsInternal::writeInput, nullptr, "Input" );
    SW_DEBUG_HUD_SECTION( camera, "camera", "Camera", 80, DebugHUDSectionFlag::None, &EngineDebugSectionsInternal::writeCamera );
    SW_DEBUG_HUD_SECTION( overlay, "overlay", "Game values", 90, DebugHUDSectionFlag::DefaultOn, &EngineDebugSectionsInternal::writeOverlay );
    // 맨 위 — 지켜보는 사람이 가장 먼저 읽는 줄이다. 실행이 켠다(사용자 켬 · 끔 · 설정 파일과 무관).
    SW_DEBUG_HUD_SECTION( scenario, "scenario", "Scenario", EngineDebugSectionsInternal::kScenarioSectionOrder, DebugHUDSectionFlag::AutomationRun, &EngineDebugSectionsInternal::writeScenario );

    SW_DEBUG_HUD_CATEGORY( navstream, "navstream", "Navigation streaming (tiles, coarse graph, routes)", EngineDebugSectionsInternal::kStreamSectionOrder, DebugHUDSectionFlag::None,
                           &EngineDebugSectionsInternal::writeStreamSection, &EngineDebugSectionsInternal::drawStream, "Nav" );
    SW_DEBUG_HUD_CATEGORY( navmesh, "navmesh", "Navigation mesh polygons", EngineDebugSectionsInternal::kMeshSectionOrder, DebugHUDSectionFlag::None, nullptr, &EngineDebugSectionsInternal::drawMesh, nullptr );
    SW_DEBUG_HUD_CATEGORY( navagents, "navagents", "Navigation agents (path, velocity)", EngineDebugSectionsInternal::kAgentSectionOrder, DebugHUDSectionFlag::None, nullptr,
                           &EngineDebugSectionsInternal::drawAgents, nullptr );
    SW_DEBUG_HUD_CATEGORY( navobstacles, "navobstacles", "Navigation obstacles", EngineDebugSectionsInternal::kObstacleSectionOrder, DebugHUDSectionFlag::None, nullptr,
                           &EngineDebugSectionsInternal::drawObstacles, nullptr );
    SW_DEBUG_HUD_CATEGORY( navsurface, "navsurface", "Navigation walkable surface (mesh in the game view)", EngineDebugSectionsInternal::kSurfaceSectionOrder, DebugHUDSectionFlag::DrawsWhileHidden, nullptr,
                           &EngineDebugSectionsInternal::drawSurface, nullptr );
} // namespace sw
