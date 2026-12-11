#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Dev/DevSceneStreamingAccess.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneCellSplitter.h"
#include "Engine/Scene/SceneDataLayerSubsystem.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Scene/SceneSubLevelSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 활성 씬의 개발 명령(순간이동 · 데이터 레이어 · 하위 레벨 · 원점 · 스트리밍 셀 · 로드 큐 · 누수 곡선 · 시간 배율)입니다. */
        struct SceneCommandsInternal
        {
            /** @brief `<object> <x> <y> <z>` 인자를 활성 씬 오브젝트의 루트 트랜스폼과 위치로 풉니다. 못 풀면 까닭을 담은 실패입니다. */
            static expected<SceneComponent*, DevCommandFailure> resolveMoveTarget( const vector<string>& listArgument, float3& outPosition )
            {
                const bool bInvalidMoveArguments = listArgument.size() != 4 || StringUtil::parseFloat( listArgument[1], outPosition._x ) == false ||
                                                   StringUtil::parseFloat( listArgument[2], outPosition._y ) == false || StringUtil::parseFloat( listArgument[3], outPosition._z ) == false;
                if ( bInvalidMoveArguments )
                    return DevCommandFailure::invalidArguments();
                GameObject*     pObject   = engine::findActiveObject( hashed_string( listArgument[0] ) );
                SceneComponent* pRootNode = pObject != nullptr ? pObject->getComponent<SceneComponent>() : nullptr;
                if ( pRootNode == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "no object named '%#' with a transform in the active scene", listArgument[0] );
                    return DevCommandFailure::make( reply.view() );
                }
                return pRootNode;
            }

            static DevCommandResult runTeleport( const vector<string>& listArgument )
            {
                float3                                             position{};
                const expected<SceneComponent*, DevCommandFailure> rootNode = resolveMoveTarget( listArgument, position );
                if ( rootNode.has_value() == false )
                    return unexpected<DevCommandFailure>( rootNode.error() );
                ( *rootNode )->teleportTo( position );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "teleported %#", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief `move <object> <x> <y> <z>` — 순간이동이 아니라 이어진 움직임으로 옮깁니다. 화면 속도 · 물리의 이동 경로 기록이 남는다(시나리오가 이어진 카메라 움직임을 만든다). */
            static DevCommandResult runMove( const vector<string>& listArgument )
            {
                float3                                             position{};
                const expected<SceneComponent*, DevCommandFailure> rootNode = resolveMoveTarget( listArgument, position );
                if ( rootNode.has_value() == false )
                    return unexpected<DevCommandFailure>( rootNode.error() );
                ( *rootNode )->setWorldPosition( position );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "moved %#", listArgument[0] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief `scene.layer <name> <on|off>` — 활성 씬의 데이터 레이어를 켜고 끕니다. 인자가 없으면 켜진 레이어를 알립니다. */
            /**
             * @brief `camera.cut` — 활성 게임 카메라에 컷을 표시해 다음 프레임이 시간 누적 기록(TAA · 모션 블러 · 노출)을 버리게 합니다(언리얼 `bCameraCut`).
             *        시나리오가 제자리 변화(레이어 · 변수) 뒤 사진을 같은 누적 출발점에서 찍게 한다 — 그리지 않는 프레임에 기대지 않는다(`<AdvanceSimulation>` 은 마지막 프레임을 그린다).
             */
            static DevCommandResult runCameraCut( const vector<string>& listArgument )
            {
                (void)listArgument;
                SceneSubsystem*  pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*           pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                CameraComponent* pCamera  = pScene != nullptr ? pScene->getActiveGameCamera() : nullptr;
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "camera.cut: the active scene has no game camera" );
                pCamera->markCut();
                return DevCommandReply::ok( "camera.cut: the next frame discards temporal history" );
            }

            static DevCommandResult runDataLayer( const vector<string>& listArgument )
            {
                SceneSubsystem* pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*          pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                SceneDataLayerSubsystem& layers = pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
                if ( listArgument.empty() )
                {
                    vector<string> listActive;
                    layers.collectActiveLayers( listActive );
                    StringBuilder<constant::buffer::kMax512> reply;
                    reply.append( "active data layers:" );
                    for ( const string& layer : listActive )
                    {
                        reply.appendFormat( " %#", layer );
                    }
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                const bool bOn = listArgument.size() == 2 && listArgument[1] == "on";
                if ( listArgument.size() != 2 || ( bOn == false && listArgument[1] != "off" ) )
                    return DevCommandFailure::invalidArguments();
                StringBuilder<constant::buffer::kMax256> reply;
                if ( layers.setLayerActive( listArgument[0], bOn ) == false )
                {
                    reply.appendFormat( "the active scene does not declare data layer '%#'", listArgument[0] );
                    return DevCommandFailure::make( reply.view() );
                }
                reply.appendFormat( "data layer %# %#", listArgument[0], listArgument[1] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /**
             * @brief `scene.sublevel add <name> <scene> <x> <y> <z> [yaw]` · `scene.sublevel remove <name>` — 활성 씬에 하위 레벨을 더하고 뺍니다(다음 프레임에 짓는다). 인자가 없으면 하위 레벨과 단계를 알립니다.
             */
            static DevCommandResult runSubLevel( const vector<string>& listArgument )
            {
                SceneSubsystem* pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*          pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                SceneSubLevelSubsystem& subLevels = pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
                if ( listArgument.empty() )
                {
                    vector<string> listName;
                    subLevels.collectSubLevelNames( listName );
                    StringBuilder<constant::buffer::kMax512> reply;
                    reply.append( "sub-levels:" );
                    for ( const string& name : listName )
                    {
                        SubLevelState state{ SubLevelState::Queued };
                        (void)subLevels.findSubLevelState( name, state ); // 방금 모은 이름이다
                        reply.appendFormat( " %#(%#)", name, getEnumName( state ) );
                    }
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                StringBuilder<constant::buffer::kMax256> reply;
                if ( listArgument[0] == "remove" && listArgument.size() == 2 )
                {
                    if ( subLevels.removeSubLevel( listArgument[1] ) == false )
                    {
                        reply.appendFormat( "no sub-level named '%#'", listArgument[1] );
                        return DevCommandFailure::make( reply.view() );
                    }
                    reply.appendFormat( "removing sub-level %#", listArgument[1] );
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                SceneSubLevelSubsystem::Placement placement{};
                float32                           yawDegrees{ 0.0f };
                const bool                        bParsed = listArgument[0] == "add" && ( listArgument.size() == 6 || listArgument.size() == 7 ) && StringUtil::parseFloat( listArgument[3], placement._position._x ) &&
                                     StringUtil::parseFloat( listArgument[4], placement._position._y ) && StringUtil::parseFloat( listArgument[5], placement._position._z ) &&
                                     ( listArgument.size() == 6 || StringUtil::parseFloat( listArgument[6], yawDegrees ) );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                placement._rotation._y = yawDegrees * MathUtil::kDegreeToRadian;
                if ( subLevels.addSubLevel( *pScene, listArgument[1], listArgument[2], placement ) == false )
                {
                    reply.appendFormat( "sub-level '%#' was not added (see the log)", listArgument[1] );
                    return DevCommandFailure::make( reply.view() );
                }
                reply.appendFormat( "adding sub-level %#", listArgument[1] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief `world.origin <x> <z>` — 활성 씬의 월드 원점을 절대 자리 (x, z) 로 옮깁니다(자동 옮기기와 같은 길). 인자가 없으면 지금 원점을 알립니다. */
            static DevCommandResult runWorldOrigin( const vector<string>& listArgument )
            {
                string          reply;
                SceneSubsystem* pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*          pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                if ( pScene == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                float32 x{ 0.0f };
                float32 z{ 0.0f };
                if ( listArgument.empty() == false )
                {
                    if ( listArgument.size() != 2 || StringUtil::parseFloat( listArgument[0], x ) == false || StringUtil::parseFloat( listArgument[1], z ) == false )
                        return DevCommandFailure::invalidArguments();
                    if ( pScene->shiftWorldOrigin( double3{ static_cast<float64>( x ), 0.0, static_cast<float64>( z ) } ) == false )
                        return DevCommandFailure::make( "the world origin cannot move now (see the log)" );
                }
                const double3& origin = pScene->getWorldOrigin();
                reply                 = "world origin ";
                StringUtil::appendNumber( reply, origin._x );
                reply += ' ';
                StringUtil::appendNumber( reply, origin._z );
                return DevCommandReply::ok( reply );
            }

            static DevCommandResult runTagAdd( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 || listArgument[1].empty() )
                    return DevCommandFailure::invalidArguments();
                GameObject*                              pObject = engine::findActiveObject( hashed_string( listArgument[0] ) );
                StringBuilder<constant::buffer::kMax256> reply;
                if ( pObject == nullptr )
                {
                    reply.appendFormat( "no object named '%#' in the active scene", listArgument[0] );
                    return DevCommandFailure::make( reply.view() );
                }
                const optional<TagID> tag = TagRegistry::find( listArgument[1] );
                if ( tag.has_value() == false )
                {
                    reply.appendFormat( "tag '%#' is not declared in the tag table", listArgument[1] );
                    return DevCommandFailure::make( reply.view() );
                }
                pObject->addTag( *tag );
                reply.appendFormat( "tagged %# with %#", listArgument[0], listArgument[1] );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /**
             * @brief `world.cells` — 스트리밍 중이면 올라 있는 셀 수를, 아니면 활성 씬을 쿠커처럼 셀로 나눠 셀 수 · 늘 올라 있는 씬 오브젝트 수를 알립니다.
             * @details 나누지 못하면(셀을 넘는 참조) 쿠커와 같은 오류가 씬 오브젝트마다 로그에 남는다 — 쿠킹 전에 에디터에서 위반을 본다.
             */
            static DevCommandResult runStreamingCells( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                SceneSubsystem* pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*          pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                const SceneStreamingSubsystem& streaming = pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
                if ( streaming.isStreaming() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "streaming: %# of %# cells loaded", streaming.getLoadedCellCount(), streaming.getCellCount() );
                    return DevCommandReply::ok( string( replyBuilder.view() ) );
                }
                if ( pScene->getSceneSettings()._bStreaming == false )
                    return DevCommandReply::ok( "the active scene does not stream" );
                StreamingCellPreview preview{};
                if ( StreamingCellPreview::build( *pScene, preview ) == false )
                    return DevCommandFailure::make( "the active scene could not be split into cells - see the log" );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                if ( preview._listViolation.empty() == false )
                {
                    textBuilder.appendFormat( "the cook would fail - %# cross-cell references (see the log or the Streaming Cells window)", static_cast<uint32>( preview._listViolation.size() ) );
                    return DevCommandFailure::make( textBuilder.view() );
                }
                textBuilder.appendFormat( "%# cells, %# entities always loaded", static_cast<uint32>( preview._listCell.size() ), static_cast<uint32>( preview._listAlwaysLoadedID.size() ) );
                return DevCommandReply::ok( string( textBuilder.view() ) );
            }

            static DevCommandResult runSceneLeakCurve( const vector<string>& listArgument )
            {
                constexpr int32 kDefaultMeasuredRounds = 8;
                int32           measuredRounds         = kDefaultMeasuredRounds;
                const bool      bInvalidArguments      = listArgument.empty() || listArgument.size() > 2 || ( listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, measuredRounds ) == false );
                if ( bInvalidArguments )
                    return DevCommandFailure::invalidArguments();
                SceneSubsystem* pManager = &engine::getSubsystem<SceneSubsystem>();
                if ( pManager->startLoadLeakCheck( listArgument[0], static_cast<uint32>( measuredRounds ) ) == false )
                    return DevCommandFailure::make( "could not start (see the log)" );
                return DevCommandReply::ok( "scene leak probe started - the verdict goes to the log when the rounds finish" );
            }

            /** @brief `timescale [scale]` — 게임 시간 배율을 보이거나 정합니다. */
            static DevCommandResult runTimeScale( const vector<string>& listArgument )
            {
                if ( listArgument.size() > 1 )
                    return DevCommandFailure::invalidArguments();
                if ( listArgument.size() == 1 )
                {
                    float32 scale = 1.0f;
                    if ( StringUtil::parseFloat( listArgument[0], scale ) == false )
                        return DevCommandFailure::invalidArguments();
                    engine::getSubsystem<GameTimeScaleSubsystem>().set( scale );
                }
                // 정한 배율을 답한다 — 정지 요청(정지 메뉴 · 로딩 화면)이 걸려 있으면 실효 배율은 0 이라 그것을 덧붙인다.
                const GameTimeScaleSubsystem&            timeScale = engine::getSubsystem<GameTimeScaleSubsystem>();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "time scale = %#%#", timeScale.getSetting(), timeScale.isPaused() ? " (paused)" : "" );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 감시 값 `Time.ScaleSetting` — `timescale` 이 정한 배율입니다(정지 요청은 `Time.Paused` 가 따로 본다). */
            [[nodiscard]] static bool readTimeScaleSetting( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const GameTimeScaleSubsystem* const pTimeScale = engine::findSubsystem<GameTimeScaleSubsystem>();
                if ( pTimeScale == nullptr )
                    return false;
                outValue = static_cast<float64>( pTimeScale->getSetting() );
                return true;
            }

            /**
             * @brief `world.streamqueue`: 로드 큐를 보입니다. 올리려는 셀 조각(줄 차례: 우선순위 · 거리 · 단계)과 HLOD 대리 수, 텍스처 밉 줄(우선순위 · 밉)과 읽는 중 · 업로드 중 수.
             * @details 셀과 텍스처가 같은 우선순위(`Priority`)로 줄을 선다 — 둘을 한 화면에 놓아 차례가 어긋났는지 본다. 줄마다 앞 @p kMaxListedEntries 개만 적는다.
             */
            static DevCommandResult runStreamingQueue( const vector<string>& listArgument )
            {
                string           reply;
                constexpr uint32 kMaxListedEntries = 16;
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                SceneSubsystem* pManager = engine::findSubsystem<SceneSubsystem>();
                Scene*          pScene   = pManager != nullptr ? pManager->getActiveScene() : nullptr;
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                const SceneStreamingSubsystem&                  streaming = pScene->getObjectManager()->getSubsystem<SceneStreamingSubsystem>();
                vector<DevSceneStreamingAccess::LoadQueueEntry> listCell;
                DevSceneStreamingAccess::collectLoadQueue( streaming, listCell );
                StringBuilder<constant::buffer::kMax256> lineBuilder;
                lineBuilder.appendFormat( "cells: %# pending of %# (%# loaded), HLOD %# shown of %#", static_cast<uint32>( listCell.size() ), streaming.getCellCount(),
                                          streaming.getLoadedCellCount(), DevSceneStreamingAccess::getShownHLODCount( streaming ), DevSceneStreamingAccess::getHLODCount( streaming ) );
                reply = string( lineBuilder.view() );
                for ( size_t index = 0; index < listCell.size() && index < kMaxListedEntries; ++index )
                {
                    const DevSceneStreamingAccess::LoadQueueEntry& entry = listCell[index];
                    string                                         layers;
                    for ( const string& layer : entry._listDataLayer )
                    {
                        layers.append( layers.empty() ? " [" : "," ).append( layer );
                    }
                    layers.append( layers.empty() ? "" : "]" );
                    lineBuilder.clear();
                    lineBuilder.appendFormat( "\n  (%#, %#)%# %# %# m %#", entry._cell._x, entry._cell._z, layers, PriorityInfo::getName( entry._priority ), entry._distance, getEnumName( entry._state ) );
                    reply.append( lineBuilder.view() );
                }
                AssetManager* pAssets = pScene->getObjectManager()->findAssetManager();
                if ( pAssets == nullptr )
                    return DevCommandReply::ok( reply ); // 에셋 서비스가 없다(도구) — 텍스처 줄이 없다
                const TextureStreamingQueueSnapshot textures = pAssets->getAssetCache<TextureCache>().captureStreamingQueue();
                lineBuilder.clear();
                lineBuilder.appendFormat( "\ntextures: %# waiting, %# reading, %# uploading", static_cast<uint32>( textures._listWaiting.size() ), textures._readingCount,
                                          textures._uploadingCount );
                reply.append( lineBuilder.view() );
                for ( size_t index = 0; index < textures._listWaiting.size() && index < kMaxListedEntries; ++index )
                {
                    const TextureMipRequest& request = textures._listWaiting[index];
                    lineBuilder.clear();
                    lineBuilder.appendFormat( "\n  %# %# mips %#+%#", request._key, PriorityInfo::getName( request._priority ), request._firstMip, request._mipCount );
                    reply.append( lineBuilder.view() );
                }
                return DevCommandReply::ok( reply );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SceneLeakCurve, "scene.leakcurve", "scene.leakcurve <scene> [measuredRounds]",
                    "Load a scene again and again (1 warmup + N measured, default 8) and judge whether leftover memory grows (leak detection L3)",
                    &SceneCommandsInternal::runSceneLeakCurve );
    SW_DEV_COMMAND( Teleport, "teleport", "teleport <object> <x> <y> <z>", "Teleport a named object of the active scene", &SceneCommandsInternal::runTeleport );
    SW_DEV_COMMAND( Move, "move", "move <object> <x> <y> <z>", "Move a named object of the active scene without teleporting (keeps motion history)", &SceneCommandsInternal::runMove );
    SW_DEV_COMMAND( StreamingCells, "world.cells", "world.cells", "Show loaded streaming cells, or split the active scene into cells as the cooker would",
                    &SceneCommandsInternal::runStreamingCells );
    SW_DEV_COMMAND( StreamingQueue, "world.streamqueue", "world.streamqueue",
                    "Show the streaming load queue: pending cells (priority, distance, stage), HLOD proxies shown, and texture mip requests (priority) with reads in flight",
                    &SceneCommandsInternal::runStreamingQueue );
    SW_DEV_COMMAND( CameraCut, "camera.cut", "camera.cut", "Mark a cut on the active game camera so the next frame discards temporal history (TAA, motion blur, exposure)",
                    &SceneCommandsInternal::runCameraCut );
    SW_DEV_COMMAND( DataLayer, "scene.layer", "scene.layer [<name> <on|off>]", "Turn a data layer of the active scene on or off, or list the active layers", &SceneCommandsInternal::runDataLayer );
    SW_DEV_COMMAND( SubLevel, "scene.sublevel", "scene.sublevel [add <name> <scene> <x> <y> <z> [yaw] | remove <name>]",
                    "Add a scene to the active scene as a runtime sub-level at a position, remove one, or list them with their state", &SceneCommandsInternal::runSubLevel );
    SW_DEV_COMMAND( WorldOrigin, "world.origin", "world.origin [<x> <z>]", "Move the world origin of the active scene to an absolute XZ position (all root objects shift), or print it",
                    &SceneCommandsInternal::runWorldOrigin );
    SW_DEV_COMMAND( TagAdd, "tag.add", "tag.add <object> <tag>", "Add a gameplay tag to a named object of the active scene", &SceneCommandsInternal::runTagAdd );
    SW_DEV_COMMAND( TimeScale, "timescale", "timescale [scale]", "Show or set the game time scale (gv_timeScale, 0 = frozen)",
                    &SceneCommandsInternal::runTimeScale );
    SW_AUTOMATION_WATCH( timeScaleSetting, "Time.ScaleSetting", "Game time scale set by timescale or gv_timeScale (a held pause is Time.Paused)", &SceneCommandsInternal::readTimeScaleSetting,
                         Simulation );
} // namespace sw
