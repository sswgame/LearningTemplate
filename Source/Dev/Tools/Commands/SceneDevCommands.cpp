#include "pch.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 활성 씬의 개발 명령(데이터 레이어 · 하위 레벨 · 원점 · 스트리밍 셀 · 로드 큐 · 누수 곡선 · 시간 배율)입니다. 오브젝트 옮기기는 `SceneInspectDevCommands.cpp` 다. */
        struct SceneDevCommandsInternal
        {
            /**
             * @brief `camera.cut` — 활성 게임 카메라에 컷을 표시해 다음 프레임이 시간 누적 기록(TAA · 모션 블러 · 노출)을 버리게 합니다(언리얼 `bCameraCut`).
             *        시나리오가 제자리 변화(레이어 · 변수) 뒤 사진을 같은 누적 출발점에서 찍게 한다 — 그리지 않는 프레임에 기대지 않는다(`<AdvanceSimulation>` 은 마지막 프레임을 그린다).
             */
            static DevCommandResult runCameraCut( const vector<string>& /*listArgument*/ )
            {
                Scene*           pScene  = engine::ActiveSceneUtil::findActiveScene();
                CameraComponent* pCamera = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "camera.cut: the active scene has no game camera" );
                pCamera->markCut();
                return DevCommandReply::ok( "camera.cut: the next frame discards temporal history" );
            }

            /** @brief `scene.layer <name> <on|off>` — 활성 씬의 데이터 레이어를 켜고 끕니다. 인자가 없으면 켜진 레이어를 알립니다. */
            static DevCommandResult runDataLayer( const vector<string>& listArgument )
            {
                Scene* pScene = engine::ActiveSceneUtil::findActiveScene();
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::noActiveScene();
                SceneDataLayerSubsystem& layers = pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
                if ( listArgument.empty() )
                {
                    vector<string> listActive;
                    layers.collectActiveLayers( listActive );
                    return DevCommandReply::okFormat( "active data layers: %#", StringUtil::join( listActive, " " ) );
                }
                bool bOn = false;
                if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 1, bOn ) == false )
                    return DevCommandFailure::invalidArguments();
                if ( layers.setLayerActive( listArgument[0], bOn ) == false )
                    return DevCommandFailure::makeFormat( "the active scene does not declare data layer '%#'", listArgument[0] );
                return DevCommandReply::okFormat( "data layer %# %#", listArgument[0], bOn ? "on" : "off" );
            }

            /**
             * @brief `scene.sublevel add <name> <scene> <x> <y> <z> [yaw]` · `scene.sublevel remove <name>` — 활성 씬에 하위 레벨을 더하고 뺍니다(다음 프레임에 짓는다). 인자가 없으면 하위 레벨과 단계를 알립니다.
             */
            static DevCommandResult runSubLevel( const vector<string>& listArgument )
            {
                Scene* pScene = engine::ActiveSceneUtil::findActiveScene();
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::noActiveScene();
                SceneSubLevelSubsystem& subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
                if ( listArgument.empty() )
                {
                    vector<string> listName;
                    subLevels.collectSubLevelNames( listName );
                    DevCommandReply reply = DevCommandReply::ok();
                    reply.append( "sub-levels:" );
                    for ( const string& name : listName )
                    {
                        SubLevelState state{ SubLevelState::Queued };
                        (void)subLevels.tryGetSubLevelState( name, state ); // 방금 모은 이름이다
                        reply.appendFormat( " %#(%#)", name, EnumNameCache::getEnumName( state ) );
                    }
                    return reply;
                }
                if ( listArgument[0] == "remove" && listArgument.size() == 2 )
                {
                    if ( subLevels.removeSubLevel( listArgument[1] ) == false )
                        return DevCommandFailure::makeFormat( "no sub-level named '%#'", listArgument[1] );
                    return DevCommandReply::okFormat( "removing sub-level %#", listArgument[1] );
                }
                SceneSubLevelSubsystem::Placement placement{};
                float32                           yawDegrees{ 0.0f };
                const bool                        bParsed = listArgument[0] == "add" && ( listArgument.size() == 6 || listArgument.size() == 7 ) &&
                                                            DevCommandRegistrySubsystem::readFloat3Argument( listArgument, 3, placement._position ) &&
                                                            ( listArgument.size() == 6 || StringUtil::parseFloat( listArgument[6], yawDegrees ) );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                const expected<string, DevCommandFailure> scenePath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[2] );
                if ( scenePath.has_value() == false )
                    return DevCommandFailure::make( scenePath.error() );
                placement._rotation._y = yawDegrees * MathUtil::kDegreeToRadian;
                if ( subLevels.addSubLevel( *pScene, listArgument[1], *scenePath, placement ) == false )
                    return DevCommandFailure::makeFormat( "sub-level '%#' was not added (see the log)", listArgument[1] );
                return DevCommandReply::okFormat( "adding sub-level %#", listArgument[1] );
            }

            /** @brief `world.origin <x> <z>` — 활성 씬의 월드 원점을 절대 자리 (x, z) 로 옮깁니다(자동 옮기기와 같은 길). 인자가 없으면 지금 원점을 알립니다. */
            static DevCommandResult runWorldOrigin( const vector<string>& listArgument )
            {
                Scene* pScene = engine::ActiveSceneUtil::findActiveScene();
                if ( pScene == nullptr )
                    return DevCommandFailure::noActiveScene();
                float32 x{ 0.0f };
                float32 z{ 0.0f };
                if ( listArgument.empty() == false )
                {
                    const bool bOffsetRead = StringUtil::parseFloat( listArgument[0], x ) && StringUtil::parseFloat( listArgument[1], z );
                    if ( bOffsetRead == false )
                        return DevCommandFailure::invalidArguments();
                    if ( pScene->shiftWorldOrigin( double3{ static_cast<float64>( x ), 0.0, static_cast<float64>( z ) } ) == false )
                        return DevCommandFailure::make( "the world origin cannot move now (see the log)" );
                }
                const double3& origin = pScene->getWorldOrigin();
                return DevCommandReply::okFormat( "world origin %# %#", to_string( origin._x ), to_string( origin._z ) ); // 최단 왕복 표기(`to_string`)
            }

            static DevCommandResult runTagAdd( const vector<string>& listArgument )
            {
                if ( listArgument[1].empty() )
                    return DevCommandFailure::invalidArguments();
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( found.error() );
                GameObject* const     pObject = *found;
                const optional<TagID> tag     = TagRegistry::find( listArgument[1] );
                if ( tag.has_value() == false )
                    return DevCommandFailure::makeFormat( "tag '%#' is not declared in the tag table", listArgument[1] );
                pObject->addTag( *tag );
                return DevCommandReply::okFormat( "tagged %# with %#", listArgument[0], listArgument[1] );
            }

            /**
             * @brief `world.cells` — 스트리밍 중이면 올라 있는 셀 수를, 아니면 활성 씬을 쿠커처럼 셀로 나눠 셀 수 · 늘 올라 있는 씬 오브젝트 수를 알립니다.
             * @details 나누지 못하면(셀을 넘는 참조) 쿠커와 같은 오류가 씬 오브젝트마다 로그에 남는다 — 쿠킹 전에 에디터에서 위반을 본다.
             */
            static DevCommandResult runStreamingCells( const vector<string>& /*listArgument*/ )
            {
                Scene* pScene = engine::ActiveSceneUtil::findActiveScene();
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::noActiveScene();
                const SceneStreamingSubsystem::Grid& streaming = pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid();
                if ( streaming.isStreaming() )
                    return DevCommandReply::okFormat( "streaming: %# of %# cells loaded", streaming.getLoadedCellCount(), streaming.getCellCount() );
                if ( pScene->getSceneSettings()._bStreaming == false )
                    return DevCommandReply::ok( "the active scene does not stream" );
                StreamingCellPreview preview{};
                if ( StreamingCellPreview::rebuild( *pScene, preview ) == false )
                    return DevCommandFailure::make( "the active scene could not be split into cells - see the log" );
                if ( preview._listViolation.empty() == false )
                    return DevCommandFailure::makeFormat( "the cook would fail - %# cross-cell references (see the log or the Streaming Cells window)", static_cast<uint32>( preview._listViolation.size() ) );
                return DevCommandReply::okFormat( "%# cells, %# entities always loaded", static_cast<uint32>( preview._listCell.size() ), static_cast<uint32>( preview._listAlwaysLoadedID.size() ) );
            }

            static DevCommandResult runSceneLeakCurve( const vector<string>& listArgument )
            {
                constexpr int32 kDefaultMeasuredRounds = 8;
                int32           measuredRounds         = kDefaultMeasuredRounds;
                const bool      bInvalidArguments      = listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, measuredRounds ) == false;
                if ( bInvalidArguments )
                    return DevCommandFailure::invalidArguments();
                const expected<string, DevCommandFailure> scenePath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( scenePath.has_value() == false )
                    return DevCommandFailure::make( scenePath.error() );
                SceneSubsystem* pManager = &engine::EngineScopeUtil::getSubsystem<SceneSubsystem>();
                if ( pManager->startLoadLeakCheck( *scenePath, static_cast<uint32>( measuredRounds ) ) == false )
                    return DevCommandFailure::make( "could not start (see the log)" );
                return DevCommandReply::ok( "scene leak probe started - the verdict goes to the log when the rounds finish" );
            }

            /** @brief `timescale [scale]` — 게임 시간 배율을 보이거나 정합니다. */
            static DevCommandResult runTimeScale( const vector<string>& listArgument )
            {
                if ( listArgument.size() == 1 )
                {
                    float32 scale = 1.0f;
                    // 범위 밖 배율은 `set` 이 말없이 자르므로 여기서 사용법으로 거절한다
                    if ( DevCommandRegistrySubsystem::readFloatArgument( listArgument[0], GameTimeScaleSubsystem::kMinScale, GameTimeScaleSubsystem::kMaxScale, scale ) == false )
                        return DevCommandFailure::invalidArguments();
                    engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().set( scale );
                }
                // 정한 배율을 답한다 — 정지 요청(정지 메뉴 · 로딩 화면)이 걸려 있으면 실효 배율은 0 이라 그것을 덧붙인다.
                const GameTimeScaleSubsystem& timeScale = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>();
                return DevCommandReply::okFormat( "time scale = %#%#", timeScale.getSetting(), timeScale.isPaused() ? " (paused)" : "" );
            }

            /** @brief 감시 값 `Time.ScaleSetting` — `timescale` 이 정한 배율입니다(정지 요청은 `Time.Paused` 가 따로 본다). */
            [[nodiscard]] static bool tryGetTimeScaleSetting( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const GameTimeScaleSubsystem* const pTimeScale = engine::EngineScopeUtil::findSubsystem<GameTimeScaleSubsystem>();
                if ( pTimeScale == nullptr )
                    return false;
                outValue = static_cast<float64>( pTimeScale->getSetting() );
                return true;
            }

            /**
             * @brief `world.streamqueue`: 로드 큐를 보입니다. 올리려는 셀 조각(줄 차례: 우선순위 · 거리 · 단계)과 HLOD 대리 수, 텍스처 밉 줄(우선순위 · 밉)과 읽는 중 · 업로드 중 수.
             * @details 셀과 텍스처가 같은 우선순위(`Priority`)로 줄을 선다 — 둘을 한 화면에 놓아 차례가 어긋났는지 본다. 줄마다 앞 @p kMaxListedEntries 개만 적는다.
             */
            static DevCommandResult runStreamingQueue( const vector<string>& /*listArgument*/ )
            {
                constexpr uint32 kMaxListedEntries = 16;
                Scene*           pScene            = engine::ActiveSceneUtil::findActiveScene();
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::noActiveScene();
                const SceneStreamingSubsystem::Grid&            streaming = pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid();
                vector<SceneStreamingSubsystem::LoadQueueEntry> listCell;
                streaming.collectLoadQueue( listCell );
                DevCommandReply reply = DevCommandReply::ok();
                reply.appendFormat( "cells: %# pending of %# (%# loaded), HLOD %# shown of %#", static_cast<uint32>( listCell.size() ), streaming.getCellCount(), streaming.getLoadedCellCount(), streaming.getShownHLODCount(),
                                    streaming.getHLODCount() );
                for ( size_t index = 0; index < listCell.size() && index < kMaxListedEntries; ++index )
                {
                    const SceneStreamingSubsystem::LoadQueueEntry& entry = listCell[index];
                    string                                         layers;
                    for ( const string& layer : entry._listDataLayer )
                    {
                        layers.append( layers.empty() ? " [" : "," ).append( layer );
                    }
                    layers.append( layers.empty() ? "" : "]" );
                    reply.appendFormat( "\n  (%#, %#)%# %# %# m %#", entry._cell._x, entry._cell._z, layers, SceneDevCommandsInternal::getName( entry._priority ), entry._distance, EnumNameCache::getEnumName( entry._state ) );
                }
                AssetManager* pAssets = pScene->getObjectManager()->getSceneEngineSubsystems()._pAssetManager;
                if ( pAssets == nullptr )
                    return reply; // 에셋 서비스가 없다(도구) — 텍스처 줄이 없다
                const TextureCache::StreamingQueueSnapshot textures = pAssets->getAssetCache<TextureCache>().captureStreamingQueue();
                reply.appendFormat( "\ntextures: %# waiting, %# reading, %# uploading", static_cast<uint32>( textures._listWaiting.size() ), textures._readingCount, textures._uploadingCount );
                for ( size_t index = 0; index < textures._listWaiting.size() && index < kMaxListedEntries; ++index )
                {
                    const TextureMipRequest& request = textures._listWaiting[index];
                    reply.appendFormat( "\n  %# %# mips %#+%#", request._key, SceneDevCommandsInternal::getName( request._priority ), request._firstMip, request._mipCount );
                }
                return reply;
            }

            /** @brief 열거자 이름입니다. 범위 밖이면 "Unknown" 입니다. */
            static constexpr const utf8* getName( Priority priority )
            {
                constexpr const utf8* kArrName[kPriorityCount] = { "Lowest", "Low", "Normal", "High", "Highest" };
                const uint32          index                    = static_cast<uint32>( priority );
                return index < kPriorityCount ? kArrName[index] : "Unknown";
            }
        };
    } // namespace

    SW_DEV_COMMAND( SceneLeakCurve, "scene.leakcurve", "scene.leakcurve <scene> [measuredRounds]",
                    "Load a scene again and again (1 warmup + N measured, default 8) and judge whether leftover memory grows (leak detection L3)",
                    &SceneDevCommandsInternal::runSceneLeakCurve );
    SW_DEV_COMMAND( StreamingCells, "world.cells", "world.cells", "Show loaded streaming cells, or split the active scene into cells as the cooker would",
                    &SceneDevCommandsInternal::runStreamingCells );
    SW_DEV_COMMAND( StreamingQueue, "world.streamqueue", "world.streamqueue",
                    "Show the streaming load queue: pending cells (priority, distance, stage), HLOD proxies shown, and texture mip requests (priority) with reads in flight",
                    &SceneDevCommandsInternal::runStreamingQueue );
    SW_DEV_RENDER_STABLE_COMMAND( CameraCut, "camera.cut", "camera.cut", "Mark a cut on the active game camera so the next frame discards temporal history (TAA, motion blur, exposure)",
                                  &SceneDevCommandsInternal::runCameraCut );
    SW_DEV_COMMAND( DataLayer, "scene.layer", "scene.layer [<name> <on|off>]", "Turn a data layer of the active scene on or off, or list the active layers", &SceneDevCommandsInternal::runDataLayer );
    SW_DEV_COMMAND( SubLevel, "scene.sublevel", "scene.sublevel [add <name> <scene> <x> <y> <z> [yaw] | remove <name>]",
                    "Add a scene to the active scene as a runtime sub-level at a position, remove one, or list them with their state", &SceneDevCommandsInternal::runSubLevel );
    SW_DEV_COMMAND( WorldOrigin, "world.origin", "world.origin [<x> <z>]", "Move the world origin of the active scene to an absolute XZ position (all root objects shift), or print it",
                    &SceneDevCommandsInternal::runWorldOrigin );
    SW_DEV_COMMAND( TagAdd, "tag.add", "tag.add <object> <tag>", "Add a gameplay tag to a named object of the active scene", &SceneDevCommandsInternal::runTagAdd );
    SW_DEV_COMMAND( TimeScale, "timescale", "timescale [scale]", "Show or set the game time scale (gv_timeScale, 0 = frozen)",
                    &SceneDevCommandsInternal::runTimeScale );
    SW_AUTOMATION_WATCH( timeScaleSetting, "Time.ScaleSetting", "Game time scale set by timescale or gv_timeScale (a held pause is Time.Paused)", &SceneDevCommandsInternal::tryGetTimeScaleSetting,
                         Simulation );
} // namespace sw
