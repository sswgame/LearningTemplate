#include "pch.h"

#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct EditorPlaySessionSubsystemInternal
        {
            /** @brief 맡긴 세션 상태 바이트(`ScenePlaySnapshot::_carriedSessionState`)의 형식 판입니다. */
            static constexpr FormatDesc kCarryFormat{ "EDPS" };

            /**
             * @brief 월드의 플레이 상태를 바꿉니다. 활성 씬의 시작과 끝은 `SceneSubsystem` 가 처리하며, 플레이 중에 씬을 바꾸면 새 씬도 시작합니다.
             * @details 활성 씬의 매니저에 직접 `beginPlay` 와 `endPlay` 를 호출하지 않는다. 그러면 플레이 중에 연 씬이 시작하지 않는다.
             */
            static void setScenePlaying( bool bPlaying )
            {
                editor::EditorSubsystem::getSubsystem<SceneSubsystem>().setScenePlaying( bPlaying ); // 플레이는 에디터가 떠 있을 때만 시작한다 - SceneSubsystem 는 필수
            }

            [[nodiscard]] static bool capturePlaySnapshot( PlaySessionData& data, PlaySessionData::SnapshotSaveFunction pfnSave )
            {
                data._snapshot._listSnapshot.clear();
                data._snapshot._listStartObjectID.clear();
                data._snapshot._bHasSnapshot         = SW_FALSE;
                data._snapshot._bStartedWithoutScene = SW_FALSE;

                // 선택: 씬이 없는 상태에서도 플레이를 누를 수 있다. 플레이 전 상태는 "씬 없음" 이다 — Stop 이 플레이가 연 씬을 내린다.
                Scene* pScene = editor::EditorSceneUtil::getActiveScene();
                if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
                {
                    data._snapshot._bStartedWithoutScene = SW_TRUE;
                    return true;
                }

                // Stop 할 때 활성 씬이 이 씬인지 알아보려고 세대를 기록하고, 아니면 다시 만들려고 이름과 소스 경로를 기록한다.
                data._snapshot._sceneGeneration = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
                data._snapshot._sceneName       = pScene->getName();
                data._snapshot._sceneSourcePath = pScene->getSourcePath();
                data._snapshot._sceneAssembly   = pScene->captureAssembly();

                GameObjectManager*  pObjects = pScene->getObjectManager();
                vector<GameObject*> listAllObject;
                pObjects->getAllGameObjects( DevSceneIterationAccess::getKey(), listAllObject );
                data._snapshot._listSnapshot.reserve( listAllObject.size() );
                data._snapshot._listStartObjectID.reserve( listAllObject.size() );

                for ( GameObject* pGameObject : listAllObject )
                {
                    if ( pGameObject == nullptr )
                        continue;

                    data._snapshot._listStartObjectID.push_back( pGameObject->getObjectID() );
                    ScenePlaySnapshot::ObjectSnapshot entry;
                    entry._identity                    = ObjectStateSerializer::captureIdentity( pGameObject );
                    entry._name                        = pGameObject->getName().c_str();
                    const Scene::PlacedPrefab* pPlaced = pScene->findGameObjectPrefab( entry._identity._objectID );
                    if ( pPlaced != nullptr )
                        entry._placedPrefab = *pPlaced;
                    const PrefabNestedPart* pPart = pGameObject->getMutableManager()->getSubsystem<PrefabInstanceRegistrySubsystem>().findNestedPart( entry._identity._objectID );
                    if ( pPart != nullptr )
                    {
                        entry._nestedPart  = *pPart;
                        entry._bNestedPart = true;
                    }
                    const TerrainComponent* pTerrain      = pGameObject->getComponent<TerrainComponent>();
                    const bool              bTerrainSaved = pTerrain == nullptr || pTerrain->hasWrittenEdits() == false || StateIO::writeBytes( *pTerrain, entry._listTerrainEdit );

                    // 한 오브젝트라도 못 찍으면 Play 를 거절한다. Stop 이 그 오브젝트를 되돌릴 수 없다(언리얼 PIE 도 월드 복제가 지면 시작하지 않는다). 지형 편집 바이트도 같다.
                    const bool bSaved = bTerrainSaved && ( pfnSave != nullptr ? pfnSave( pGameObject, entry._bytes )
                                                                              : ObjectStateSerializer::save( pGameObject, entry._bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) );
                    if ( bSaved == false )
                    {
                        SW_LOG_ERROR_ID( "EditorPlaySessionSubsystem.PlaySnapshotObjectFailed", "Play refused: could not snapshot '%#' - Stop would not be able to restore it", entry._name.c_str() );
                        data._snapshot = ScenePlaySnapshot{};
                        return false;
                    }
                    data._snapshot._listSnapshot.push_back( std::move( entry ) );
                }
                VectorUtil::sort( data._snapshot._listStartObjectID );

                data._snapshot._bHasSnapshot = SW_TRUE;
                SW_LOG_TRACE_ID( "EditorPlaySessionSubsystem.PlaySnapshotCapturedObjects", "Play snapshot captured (%# objects).",
                                 static_cast<uint32>( data._snapshot._listSnapshot.size() ) );
                return true;
            }

            /** @brief 되돌리기 1 단계: 시작 때 없던 오브젝트(플레이 도중 생성된 것)를 파괴합니다. */
            static void destroySpawnedDuringPlay( const PlaySessionData& data, GameObjectManager& objects )
            {
                const vector<uint64>& listStartID = data._snapshot._listStartObjectID;

                vector<GameObject*> listAllObject;
                objects.getAllGameObjects( DevSceneIterationAccess::getKey(), listAllObject );

                vector<GameObject*> listToDestroy;
                for ( GameObject* pGameObject : listAllObject )
                {
                    if ( pGameObject != nullptr && std::binary_search( listStartID.begin(), listStartID.end(), pGameObject->getObjectID() ) == false )
                        listToDestroy.push_back( pGameObject );
                }
                for ( GameObject* pGameObject : listToDestroy )
                {
                    EditorObjectRemoval::remove( objects, pGameObject );
                }
            }

            /**
             * @brief 되돌리기 2 단계: 기존 오브젝트의 상태를 복구하고 삭제된 오브젝트를 원래 id 로 다시 만듭니다.
             * @details 계층은 @p inoutBatch 에 모아 두고 부르는 쪽이 모두 읽은 뒤 한꺼번에 연결합니다.
             */
            static void restoreSnapshotObjects( const PlaySessionData& data, Scene* pScene, GameObjectManager& objects, ObjectStateBatch& inoutBatch )
            {
                for ( const ScenePlaySnapshot::ObjectSnapshot& snap : data._snapshot._listSnapshot )
                {
                    GameObject* pGameObject = objects.findGameObjectByID( snap._identity._objectID );

                    // 플레이 중에 사라진 오브젝트는 원래 id 로 복원한다. 플레이 전에 보관하던 핸들이 이어지게 하기 위해서다.
                    if ( pGameObject == nullptr )
                    {
                        pGameObject = objects.createGameObjectWithID( hashed_string( snap._name.c_str() ), snap._identity._objectID );
                        if ( pGameObject == nullptr )
                        {
                            SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.FailedRecreatePlaySnapshot", "Failed to recreate '%#' from play snapshot.", snap._name.c_str() );
                            continue;
                        }
                    }

                    if ( snap._placedPrefab._path.empty() == false && pScene != nullptr )
                        pScene->setGameObjectPrefab( pGameObject->getObjectID(), snap._placedPrefab );
                    if ( snap._bNestedPart )
                        objects.getSubsystem<PrefabInstanceRegistrySubsystem>().restoreNestedPart( pGameObject->getObjectID(), snap._nestedPart );

                    ObjectLoadContext context{ SerializePurpose::Snapshot };
                    context._pIdentity = &snap._identity;
                    context._pBatch    = &inoutBatch;
                    if ( ObjectStateSerializer::load( pGameObject, snap._bytes.data(), snap._bytes.size(), context ) == 0 )
                        SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.FailedRestoreBinaryPlay", "Failed to restore '%#' from binary play snapshot.", snap._name.c_str() );
                }
            }

            static void restorePlaySnapshot( PlaySessionData& data )
            {
                // 진행 중인 로드는 늘 취소한다 — 플레이가 건 이동이 아직 끝나지 않았으면 씬 세대는 그대로이고, Stop 뒤에 끝나며 편집 씬을 저장 확인 없이 바꿔 끼웠다.
                SceneSubsystem& sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();
                sceneManager.cancelPendingAsyncLoads();
                if ( data._snapshot._bStartedWithoutScene == SW_TRUE )
                {
                    // 남기면 게임이 연 씬이 플레이 상태 그대로 편집 씬이 되고, 저장하면 그 레벨 파일을 덮는다.
                    data._snapshot._bStartedWithoutScene = SW_FALSE;
                    sceneManager.closeLoadedScenes();
                    return;
                }
                if ( data._snapshot._bHasSnapshot == SW_FALSE )
                    return;

                // 플레이 중에 활성 씬이 바뀌었으면(게임 코드가 다음 레벨을 열었거나 씬 로드가 끝났다) 스냅샷은 현재 씬의 것이 아니다. 그 씬에
                // 그대로 되돌리면 두 씬의 오브젝트가 섞이고, 활성 씬이 플레이 중에 연 씬의 소스 경로를 가진 채라 저장하면 그 씬 파일을
                // 덮어쓴다. 편집하던 씬을 빈 씬으로 다시 만들고(이름과 소스 경로 복원) 거기에 되돌린다. 오브젝트는 원래 id 로 복원되므로 프리팹 연결도 id 로 다시 연결한다(아래 2).
                if ( sceneManager.getSceneGeneration() != data._snapshot._sceneGeneration )
                {
                    Scene* pRebuilt = sceneManager.createEmptyActiveScene( data._snapshot._sceneName );
                    if ( pRebuilt != nullptr )
                        pRebuilt->setSourcePath( data._snapshot._sceneSourcePath );
                    SW_LOG_INFO_ID( "EditorPlaySessionSubsystem.ActiveSceneChangedDuring", "The active scene changed during play - restoring the edited scene '%#'.", data._snapshot._sceneName.c_str() );
                }

                Scene*             pScene   = editor::EditorSceneUtil::getActiveScene();
                GameObjectManager* pObjects = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pObjects == nullptr )
                {
                    data._snapshot._listSnapshot.clear();
                    data._snapshot._bHasSnapshot = SW_FALSE;
                    return;
                }

                // 지연 파괴를 먼저 끝낸다 — 마지막 프레임 · onEndPlay · 일시정지 중 삭제로 파괴가 예약된 오브젝트는 아직 원래 id 로 등록돼 있어, 그대로 다시 만들면
                // 스토어가 새 id 를 주고 되돌리기 기록 · 선택의 핸들이 끊긴다(되돌리기의 `ObjectSnapshot` 재생성과 같은 규칙).
                editor::EditorObjectDestruction::finishPendingDestruction( *pObjects );

                // 1. 플레이 도중 생성된 오브젝트를 파괴한다
                destroySpawnedDuringPlay( data, *pObjects );

                // 2. 기존 오브젝트의 상태를 복구하고 삭제된 오브젝트를 다시 만든다. 계층은 모두 읽은 뒤 한꺼번에 연결한다(아래 3).
                ObjectStateBatch batch( ObjectIDSpace::Live );
                restoreSnapshotObjects( data, pScene, *pObjects, batch );
                if ( pScene != nullptr )
                    pScene->restoreAssembly( std::move( data._snapshot._sceneAssembly ) );

                // 3. 계층을 다시 연결한다. 모두 읽은 뒤에 부모의 원래 id 로 연결해야 한다. 읽으면서 바로 연결하면, 플레이 중에 부모도 지워졌고 자식이
                // 스냅샷에서 먼저 나올 때 부모가 아직 없어 루트로 남는다. 이름으로 찾으면 플레이 중에 이름을 바꾼 오브젝트(A 가 B 의
                // 이름을 가져간 경우)의 자식이 엉뚱한 쪽에 붙는다. 씬 로드(`Scene::instantiate`)와 같은 방식이다.
                batch.finishLive();

                // 4. 플레이 전에 칠한 지형 편집을 되돌려 쓴다. 다시 만든 지형 컴포넌트는 디스크 에셋을 읽은 상태다.
                for ( ScenePlaySnapshot::ObjectSnapshot& snap : data._snapshot._listSnapshot )
                {
                    if ( snap._listTerrainEdit.empty() )
                        continue;
                    GameObject*       pGameObject = pObjects->findGameObjectByID( snap._identity._objectID );
                    TerrainComponent* pTerrain    = pGameObject != nullptr ? pGameObject->getComponent<TerrainComponent>() : nullptr;
                    if ( pTerrain != nullptr )
                        ComponentStateCodec::restoreComponent( *pTerrain, std::move( snap._listTerrainEdit ) );
                }

                SW_LOG_TRACE_ID( "EditorPlaySessionSubsystem.PlaySnapshotRestoredObjects", "Play snapshot restored (%# objects).",
                                 static_cast<uint32>( data._snapshot._listSnapshot.size() ) );

                data._snapshot._listSnapshot.clear();
                data._snapshot._bHasSnapshot = SW_FALSE;
            }

            /**
             * @brief Keep Simulation Changes 로 저장한 상태를 편집 씬의 같은 id 오브젝트에 적용하고 되돌리기 한 번으로 기록합니다.
             * @details 스냅샷을 되돌리고 편집 내역을 되찾은 뒤에 호출한다. 그래야 기록이 편집 내역에 들어가고, Ctrl+Z 가 플레이 전 값으로 돌린다.
             */
            static void applyKeptStates( PlaySessionData& data, EditorTransaction& transaction )
            {
                GameObjectManager* pObjects = editor::EditorSceneUtil::getActiveObjectManager();
                if ( data._snapshot._listKept.empty() || pObjects == nullptr )
                {
                    data._snapshot._listKept.clear();
                    return;
                }

                for ( const ScenePlaySnapshot::ObjectSnapshot& kept : data._snapshot._listKept )
                {
                    GameObject* pGameObject = pObjects->findGameObjectByID( kept._identity._objectID );
                    if ( pGameObject == nullptr )
                    {
                        SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.KeepSimulationChangesDoes", "Keep Simulation Changes: '%#' does not exist after Stop (created during play?)", kept._name.c_str() );
                        continue;
                    }
                    const bool bApplied = transaction.modify( pGameObject, "Keep Simulation Changes", [pGameObject, &kept]
                    {
                        ObjectStateBatch  batch( ObjectIDSpace::Live );
                        ObjectLoadContext context{ SerializePurpose::Authoring };
                        context._pIdentity = &kept._identity;
                        context._pBatch    = &batch;
                        if ( ObjectStateSerializer::load( pGameObject, kept._bytes.data(), kept._bytes.size(), context ) == 0 )
                            return false;
                        batch.finishLive();
                        return true;
                    } );
                    if ( bApplied == false )
                        SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.KeepSimulationChangesFailed", "Keep Simulation Changes: failed to apply the play state of '%#'", kept._name.c_str() );
                }
                SW_LOG_INFO_ID( "EditorPlaySessionSubsystem.KeptPlayStateObject", "Kept the play state of %# object(s).", static_cast<uint32>( data._snapshot._listKept.size() ) );
                data._snapshot._listKept.clear();
            }

            /**
             * @brief 시작 위치로 선택한 오브젝트를 순간이동합니다. 옮길 것이 없으면 경고만 남깁니다.
             * @return 옮겼으면 true 입니다.
             */
            [[nodiscard]] static bool moveToStartPosition( const PlaySessionData& data )
            {
                Scene*             pScene   = editor::EditorSceneUtil::getActiveScene();
                GameObjectManager* pObjects = Scene::findObjectManager( pScene );
                if ( pObjects == nullptr )
                    return false;
                GameObject*     pTarget = EditorPlaySessionSubsystemInternal::findStartObject( *pObjects, pScene->getActiveGameCamera() );
                SceneComponent* pRoot   = pTarget != nullptr ? pTarget->getComponent<SceneComponent>() : nullptr;
                if ( pRoot == nullptr )
                {
                    SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.StartCameraNoObject", "Start at camera: no object tagged '%#' and no game camera to move.", EditorPlaySessionSubsystem::kPlayerStartTag._pName );
                    return false;
                }
                pRoot->teleportTo( data._startPosition );
                return true;
            }

            /** @brief `play` 와 `simulate` 의 본체입니다. @p bSimulate 가 세션 종류를 정하고 상태를 플레이로 바꿉니다. */
            static void startSession( PlaySessionData& data, bool bSimulate )
            {
                // 세션 종류는 실행 중에도 바꿀 수 있다. Simulate 로 지켜보다가 Play 로 조종할 수 있다. 그래서 상태 전환과 따로 둔다.
                data._bSimulate = bSimulate ? SW_TRUE : SW_FALSE;
                EditorPlaySessionSubsystem::setState( data, PlaySessionState::Playing );
            }

            /** @brief `stepFrames` 의 본체입니다. 0 은 무시하고 `kMaxStepFrameCount` 로 자릅니다. */
            static void stepFrames( PlaySessionData& data, uint32 frameCount )
            {
                if ( frameCount == 0 )
                    return;
                if ( data._state == PlaySessionState::Stopped )
                {
                    EditorPlaySessionSubsystem::setState( data, PlaySessionState::Playing );
                    if ( data._state == PlaySessionState::Stopped ) // 시작을 미뤘다. 씬을 여는 중이며, 로드가 끝나면 플레이로 시작한다
                        return;
                }
                data._pendingStepCount = frameCount < EditorPlaySessionSubsystem::kMaxStepFrameCount ? frameCount : EditorPlaySessionSubsystem::kMaxStepFrameCount;
            }

            /** @brief `consumePendingStep` 의 본체입니다. */
            static void consumePendingStep( PlaySessionData& data )
            {
                if ( data._pendingStepCount == 0 )
                    return;
                --data._pendingStepCount;
                if ( data._pendingStepCount == 0 && data._state == PlaySessionState::Playing )
                    data._state = PlaySessionState::Paused;
            }

            /**
             * @brief 시작 위치로 옮길 오브젝트를 고릅니다. `kPlayerStartTag` 태그를 가진 오브젝트를 먼저 찾고, 없으면 게임 카메라를 가진 오브젝트의 최상위 조상을 고릅니다.
             * @return 찾은 오브젝트입니다. 없으면 nullptr 입니다.
             */
            static GameObject* findStartObject( GameObjectManager& manager, CameraComponent* pGameCamera )
            {
                const TagID playerTag = TagRegistry::requireNative( EditorPlaySessionSubsystem::kPlayerStartTag );
                GameObject* pTagged   = nullptr;
                manager.forEachGameObject( DevSceneIterationAccess::getKey(), [&pTagged, playerTag]( GameObject* pGameObject )
                {
                    const bool bFirstTaggedPlayer = pTagged == nullptr && pGameObject != nullptr && pGameObject->isPendingDestroy() == false && pGameObject->getTags().hasTag( playerTag, TagMatch::Exact );
                    if ( bFirstTaggedPlayer )
                        pTagged = pGameObject;
                } );
                if ( pTagged != nullptr )
                    return pTagged;

                // 태그가 없으면 게임 카메라를 가진 오브젝트를 쓴다. 1인칭에서는 그것이 플레이어다. 카메라가 자식이면 최상위 조상을 옮겨서 몸째 이동한다.
                GameObject* pOwner = pGameCamera != nullptr ? &pGameCamera->getOwner() : nullptr;
                while ( pOwner != nullptr && pOwner->getParent() != nullptr )
                {
                    pOwner = pOwner->getParent();
                }
                return pOwner;
            }
        };
    } // namespace

    bool EditorPlaySessionSubsystem::StateSnapshot::allowsSceneEdits() const
    {
        return EditorSessionPolicy::allowsSceneEdits( isStopped(), _bSceneEditsHeld == SW_TRUE );
    }

    EditorPlaySessionSubsystem::StateSnapshot EditorPlaySessionSubsystem::getUIState()
    {
        const EditorPlaySessionSubsystem* const pSession = EditorSubsystem::findSubsystem<EditorPlaySessionSubsystem>();
        return pSession != nullptr ? pSession->_uiState : StateSnapshot{};
    }

    void EditorPlaySessionSubsystem::publishState( const EditorPlaySessionWriteKey& /*key*/ )
    {
        EditorPlaySessionSubsystem* const pSession = EditorSubsystem::findSubsystem<EditorPlaySessionSubsystem>();
        if ( pSession == nullptr )
            return;
        const StateSnapshot state = makeStateSnapshot( pSession->_data );
        ScopedLock<mutex>   lock{ pSession->_stateMutex };
        pSession->_publishedState = state;
    }

    void EditorPlaySessionSubsystem::beginUIFrame()
    {
        EditorPlaySessionSubsystem* const pSession = EditorSubsystem::findSubsystem<EditorPlaySessionSubsystem>();
        if ( pSession == nullptr )
            return;
        ScopedLock<mutex> lock{ pSession->_stateMutex };
        pSession->_uiState = pSession->_publishedState;
    }

    EditorPlaySessionSubsystem::StateSnapshot EditorPlaySessionSubsystem::makeStateSnapshot( const PlaySessionData& data )
    {
        StateSnapshot state;
        state._state           = data._state;
        state._bSimulate       = data._bSimulate == SW_TRUE ? SW_TRUE : SW_FALSE;
        state._bPendingStep    = data._pendingStepCount > 0 ? SW_TRUE : SW_FALSE;
        state._bEjected        = data._bEjected == SW_TRUE ? SW_TRUE : SW_FALSE;
        state._bPlayQueued     = data._bStartQueued != SW_FALSE ? SW_TRUE : SW_FALSE;
        state._bSceneEditsHeld = data._sceneEditHoldCount > 0 ? SW_TRUE : SW_FALSE;
        return state;
    }

    EditorPlaySessionSubsystem::StateSnapshot EditorPlaySessionSubsystem::getLiveState()
    {
        const PlaySessionData* pData = findDataInternal();
        return pData != nullptr ? makeStateSnapshot( *pData ) : StateSnapshot{};
    }

    PlaySessionState EditorPlaySessionSubsystem::getState()
    {
        return getLiveState()._state;
    }

    bool EditorPlaySessionSubsystem::isPlaying()
    {
        return getLiveState().isPlaying();
    }

    bool EditorPlaySessionSubsystem::isPaused()
    {
        return getLiveState().isPaused();
    }

    bool EditorPlaySessionSubsystem::isStopped()
    {
        return getLiveState().isStopped();
    }

    bool EditorPlaySessionSubsystem::allowsSceneEdits()
    {
        return getLiveState().allowsSceneEdits();
    }

    bool EditorPlaySessionSubsystem::validateSceneEdit( const utf8* pAction )
    {
        PlaySessionData* pData = findDataInternal();
        if ( allowsSceneEdits() )
        {
            if ( pData != nullptr )
                pData->_lastRefusedAction.clear(); // 다시 허용되면 다음 거절은 새로 남긴다
            return true;
        }
        // 서비스가 없으면 "정지" 이고 막는 작업도 없어 위에서 허용으로 반환했다. 여기에 오면 거절 상태(플레이 중이거나 막는 작업)가 있으니 서비스가 있다.
        SW_ASSERT( pData != nullptr );
        const bool bHeld = isSceneEditLocked();
        // 매 프레임 부르는 경로(기즈모 드래그 등)가 줄마다 경고를 쏟지 않게, 같은 편집이 같은 이유로 연속 거절되면 첫 한 번만 남긴다.
        const bool bSameAsLast = pData->_lastRefusedAction == pAction && ( pData->_bLastRefusedByHold == SW_TRUE ) == bHeld;
        if ( bSameAsLast )
            return false;
        pData->_lastRefusedAction  = pAction;
        pData->_bLastRefusedByHold = bHeld ? SW_TRUE : SW_FALSE;
        const utf8* pReason        = bHeld ? "a long-running task (light probe bake) holds scene edits" : "the play session is not stopped";
        SW_LOG_WARNING_ID( "Editor.SceneEditRefused", "%# refused: scene edits are not allowed - %#", pAction, pReason );
        return false;
    }

    EditorSceneEditRoute EditorPlaySessionSubsystem::routeSceneEdit( const utf8* pAction )
    {
        const EditorSceneEditRoute route = chooseSceneEditRoute( isStopped(), isSceneEditLocked() );
        if ( route == EditorSceneEditRoute::Refused )
            (void)validateSceneEdit( pAction ); // 거절 이유를 남긴다
        return route;
    }

    void ScopedSceneEditLock::release()
    {
        if ( _bHeld == SW_FALSE )
            return;
        _bHeld = SW_FALSE;
        EditorPlaySessionSubsystem::unlockSceneEdits();
    }

    ScopedSceneEditLock EditorPlaySessionSubsystem::lockSceneEdits( const EditorPlaySessionWriteKey& /*key*/ )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData == nullptr )
            return ScopedSceneEditLock{};
        ++pData->_sceneEditHoldCount;
        return ScopedSceneEditLock{ true };
    }

    void EditorPlaySessionSubsystem::unlockSceneEdits()
    {
        PlaySessionData* pData = findDataInternal();
        SW_ASSERT( pData == nullptr || pData->_sceneEditHoldCount > 0 );
        if ( pData != nullptr && pData->_sceneEditHoldCount > 0 )
            --pData->_sceneEditHoldCount;
    }

    bool EditorPlaySessionSubsystem::isSceneEditLocked()
    {
        return getLiveState()._bSceneEditsHeld == SW_TRUE;
    }

    void EditorPlaySessionSubsystem::recordSceneEditWhileHeld()
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            ++pData->_heldSceneEditCount;
    }

    uint32 EditorPlaySessionSubsystem::getHeldSceneEditCount()
    {
        const PlaySessionData* pData = findDataInternal();
        return pData != nullptr ? pData->_heldSceneEditCount : 0u;
    }

    bool EditorPlaySessionSubsystem::hasPendingStep()
    {
        return getLiveState()._bPendingStep == SW_TRUE;
    }

    bool EditorPlaySessionSubsystem::isSimulating()
    {
        return getLiveState().isSimulating();
    }

    bool EditorPlaySessionSubsystem::isPlayerActive()
    {
        return getLiveState().isPlayerActive();
    }

    void EditorPlaySessionSubsystem::play( const EditorPlaySessionWriteKey& /*key*/ )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            EditorPlaySessionSubsystemInternal::startSession( *pData, false );
    }

    void EditorPlaySessionSubsystem::simulate( const EditorPlaySessionWriteKey& /*key*/ )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            EditorPlaySessionSubsystemInternal::startSession( *pData, true );
    }

    PlaySessionData* EditorPlaySessionSubsystem::findData( const EditorPlaySessionWriteKey& /*key*/ )
    {
        return findDataInternal();
    }

    PlaySessionData* EditorPlaySessionSubsystem::findDataInternal()
    {
        // 선택 조회(필수 아님): 에디터 셸이 아직 만들어지지 않았거나 이미 종료된 시점에도 정적 함수가 불릴 수 있다(패널 정리 경로). 그때는 "정지" 로 응답한다.
        EditorPlaySessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorPlaySessionSubsystem>();
        return pSession != nullptr ? &pSession->_data : nullptr;
    }

    void EditorPlaySessionSubsystem::setStartPosition( PlaySessionData& data, const float3& position )
    {
        data._startPosition    = position;
        data._bStartAtPosition = SW_TRUE;
    }

    void EditorPlaySessionSubsystem::clearStartPosition( PlaySessionData& data )
    {
        data._bStartAtPosition  = SW_FALSE;
        data._bStartMovePending = SW_FALSE;
    }

    void EditorPlaySessionSubsystem::stepFrames( const EditorPlaySessionWriteKey& /*key*/, uint32 frameCount )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            EditorPlaySessionSubsystemInternal::stepFrames( *pData, frameCount );
    }

    void EditorPlaySessionSubsystem::consumePendingStep( const EditorPlaySessionWriteKey& /*key*/ )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            EditorPlaySessionSubsystemInternal::consumePendingStep( *pData );
    }

    void EditorPlaySessionSubsystem::setState( const EditorPlaySessionWriteKey& /*key*/, PlaySessionState state )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            setState( *pData, state );
    }

    void EditorPlaySessionSubsystem::update( const EditorPlaySessionWriteKey& /*key*/ )
    {
        PlaySessionData* pData = findDataInternal();
        if ( pData != nullptr )
            update( *pData );
    }

    void EditorPlaySessionSubsystem::update( PlaySessionData& data )
    {
        // 첫 프레임이 지났다. 첫 틱에 스폰 위치로 되돌리는 게임이 있으므로 한 번 더 옮긴다.
        if ( data._bStartMovePending == SW_TRUE && data._state != PlaySessionState::Stopped )
        {
            data._bStartMovePending = SW_FALSE;
            (void)EditorPlaySessionSubsystemInternal::moveToStartPosition( data ); // 옮길 것이 없으면 시작할 때 이미 경고했다
        }
        if ( data._bStartQueued == SW_FALSE )
            return;
        if ( editor::EditorSubsystem::getSubsystem<SceneSubsystem>().isTransitioning() )
            return;
        data._bStartQueued = SW_FALSE;
        setState( data, data._queuedState );
    }

    void EditorPlaySessionSubsystem::setState( PlaySessionData& data, PlaySessionState state )
    {
        // Stop 은 미룬 시작도 취소한다. 로드가 끝난 뒤 사용자가 멈춘 플레이가 저절로 시작하면 안 된다.
        if ( state == PlaySessionState::Stopped )
            data._bStartQueued = SW_FALSE;
        if ( data._state == state )
            return;

        // 씬을 여는 중이면 시작을 미룬다. 언리얼의 RequestPlaySession 처럼 요청을 등록해 두고 로드가 끝난 프레임에 update 가 시작한다. 지금 시작하면
        // 스냅샷은 곧 언로드될 씬을 찍고, 플레이 중에 로드가 끝나 씬이 바뀐다. 그러면 Stop 이 되돌릴 씬이 사용자가 막 연 씬이 아니게 된다.
        if ( data._state == PlaySessionState::Stopped && editor::EditorSubsystem::getSubsystem<SceneSubsystem>().isTransitioning() )
        {
            if ( data._bStartQueued == SW_FALSE )
                SW_LOG_INFO_ID( "EditorPlaySessionSubsystem.OpeningScenePlayStarts", "Opening the scene - play starts when loading finishes." );
            data._bStartQueued = SW_TRUE;
            data._queuedState  = state;
            return;
        }
        data._bStartQueued = SW_FALSE;

        PlaySessionData* pData          = &data;
        pData->_pendingStepCount        = 0;
        const PlaySessionState previous = pData->_state;
        pData->_state                   = state;
        pData->_lastRefusedAction.clear(); // 상태가 바뀌면 거절 기록을 비운다. Stop 뒤 다음 플레이의 첫 같은 거절도 로그로 남아야 한다

        // 편집 내역은 Play 동안 맡겨 두고 Stop 뒤에 되찾는다(아래 분기). 플레이 중의 씬 편집은 Stop 이 스냅샷으로 되돌리므로 그동안의 기록은 버린다.
        // 에셋 파일 편집은 Stop 이 되돌리지 않아 처음부터 맡긴 내역에 오른다(`CommandStack::pushAssetEdit`).
        // 플레이와 일시정지 사이에서는 비우기만 한다.
        // 선택 조회(②): 이 상태 전환은 에디터 범위 없이 테스트하므로 스택이 없을 수 있다. 스택이 없으면 맡길 편집 내역도 없다.
        CommandStack* pCommandStack            = editor::EditorSubsystem::findSubsystem<CommandStack>();
        const bool    bShouldClearCommandStack = pCommandStack != nullptr && previous != PlaySessionState::Stopped && state != PlaySessionState::Stopped;
        if ( bShouldClearCommandStack )
            pCommandStack->clear();

        // 정지 상태를 떠날 때와 정지 상태로 돌아올 때로 나눈다. 목표 상태가 무엇이든 같다. Stopped 에서 Playing 으로 갈 때만 월드를 켜면, 정지에서
        // 일시정지를 누른 뒤 Play 할 때 스냅샷도 onBeginPlay 도 없이 플레이가 돌고 Stop 이 편집 씬을 되돌리지 못한다.
        // 정지에서 일시정지로 가면 일시정지 상태로 플레이를 시작한다. 스냅샷과 시작은 하고 씬은 틱하지 않는다.
        if ( previous == PlaySessionState::Stopped )
        {
            pData->_snapshot._listKept.clear();
            if ( captureSnapshot( *pData ) == false )
            {
                pData->_state = PlaySessionState::Stopped; // 거절했다(위 로그). 스냅샷 없이 시작하면 Stop 이 편집 씬을 되돌리지 못한다
                return;
            }
            if ( pCommandStack != nullptr )
                pCommandStack->suspendHistory();
            engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Starting );
            EditorPlaySessionSubsystemInternal::setScenePlaying( true );
            // 카메라 위치에서 시작은 플레이어가 조종하는 세션만 해당한다. 월드가 시작한 뒤, 즉 onBeginPlay 가 스폰 위치를 정한 뒤에 옮긴다.
            if ( pData->_bStartAtPosition == SW_TRUE && pData->_bSimulate == SW_FALSE )
                pData->_bStartMovePending = EditorPlaySessionSubsystemInternal::moveToStartPosition( *pData ) ? SW_TRUE : SW_FALSE;
        }
        else if ( state == PlaySessionState::Stopped )
        {
            pData->_bStartMovePending = SW_FALSE;
            pData->_bEjected          = SW_FALSE; // 다음 세션은 조종으로 시작한다
            EditorPlaySessionSubsystemInternal::setScenePlaying( false );
            restoreSnapshot( *pData );
            engine::EngineScopeUtil::notifyGameInstanceBoundary( GameInstanceBoundary::Ended ); // 게임 인스턴스는 에디터가 이어 쓰지만 하던 게임은 끝났다
            // 스냅샷이 오브젝트를 원래 id 로 되돌린 뒤이므로 맡긴 명령의 대상(id)이 다시 맞는다.
            if ( pCommandStack != nullptr )
                pCommandStack->resumeHistory();
            // 씬을 다시 만들었어도 편집하던 그 씬이다 — 워크스페이스가 "새 씬" 으로 여겨 미저장 표시 · 방금 되찾은 편집 내역을 버리지 않게 하고, 선택은 원래 id 로 잇는다.
            // 선택 조회(②): 컨텍스트 없는 테스트에는 작업 공간이 없다.
            EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
            if ( pWorkspace != nullptr )
            {
                pWorkspace->setObservedSceneGeneration( editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration() );
                pWorkspace->refreshSelectionAfterRestore();
            }
            EditorTransaction keepTransaction{ "Keep Simulation Changes" }; // 남긴 오브젝트 모두가 되돌리기 한 단계다
            EditorPlaySessionSubsystemInternal::applyKeptStates( *pData, keepTransaction );
        }
    }

    bool EditorPlaySessionSubsystem::keepObjectState( PlaySessionData& data, const GameObject* pObject )
    {
        if ( data._state == PlaySessionState::Stopped || pObject == nullptr )
            return false;
        ScenePlaySnapshot::ObjectSnapshot entry;
        entry._identity = ObjectStateSerializer::captureIdentity( pObject );
        entry._name     = pObject->getName().c_str();
        if ( ObjectStateSerializer::save( pObject, entry._bytes, ObjectSaveParams{ SerializePurpose::Authoring } ) == false )
            return false;
        for ( ScenePlaySnapshot::ObjectSnapshot& kept : data._snapshot._listKept )
        {
            if ( kept._identity._objectID == entry._identity._objectID )
            {
                kept = std::move( entry );
                return true;
            }
        }
        data._snapshot._listKept.push_back( std::move( entry ) );
        return true;
    }

    SubsystemInitResult EditorPlaySessionSubsystem::initializeSubsystem()
    {
        // 선택 조회(②): 에디터 범위만 세우는 테스트 · 도구에는 씬 관리자가 없다. 그때는 정지 상태로 시작한다.
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        const bool            bResumed      = pSceneManager != nullptr && restoreSessionState( _data, pSceneManager->takePlaySnapshot() ) && _data._state != PlaySessionState::Stopped;
        if ( bResumed )
            SW_LOG_INFO_ID( "EditorPlaySessionSubsystem.ResumedPlaySession", "Resumed the play session across the editor reload (%#).", _data._bSimulate == SW_TRUE ? "simulate" : "play" );
        return SubsystemInitResult::Succeeded;
    }

    void EditorPlaySessionSubsystem::shutdownSubsystem()
    {
        // 선택 조회(②): 종료 경로라 호스트가 서비스 결합을 먼저 풀었을 수 있다. 그때는 다음 인스턴스가 이어받을 세션도 없다.
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return;
        pSceneManager->stashPlaySnapshot( saveSessionState( _data ) );
    }

    unique_ptr<ScenePlaySnapshot> EditorPlaySessionSubsystem::saveSessionState( PlaySessionData& data )
    {
        Archive archive;
        archive.writeFormatHeader( EditorPlaySessionSubsystemInternal::kCarryFormat );
        archive << static_cast<uint8>( data._state ) << static_cast<uint8>( data._queuedState ) << data._pendingStepCount
                << data._heldSceneEditCount << data._startPosition << ( data._bStartQueued == SW_TRUE ) << ( data._bSimulate == SW_TRUE ) << ( data._bStartAtPosition == SW_TRUE )
                << ( data._bStartMovePending == SW_TRUE ) << ( data._bEjected == SW_TRUE );
        unique_ptr<ScenePlaySnapshot> snapshot = make_unique<ScenePlaySnapshot>( std::move( data._snapshot ) );
        archive.writeData( snapshot->_carriedSessionState );
        data = PlaySessionData{};
        return snapshot;
    }

    bool EditorPlaySessionSubsystem::restoreSessionState( PlaySessionData& data, unique_ptr<ScenePlaySnapshot> snapshot )
    {
        if ( snapshot == nullptr )
            return false;
        vector<uint8> bytes = std::move( snapshot->_carriedSessionState );
        snapshot->_carriedSessionState.clear();
        Archive    archive( bytes.data(), bytes.size() );
        uint8      state{ 0 };
        uint8      queuedState{ 0 };
        uint32     pendingStepCount{ 0 };
        uint32     heldSceneEditCount{ 0 };
        float3     startPosition{};
        bool       bStartQueued{ false };
        bool       bSimulate{ false };
        bool       bStartAtPosition{ false };
        bool       bStartMovePending{ false };
        bool       bEjected{ false };
        const bool bHead = archive.validateFormatHeader( EditorPlaySessionSubsystemInternal::kCarryFormat ).has_value();
        archive >> state >> queuedState >> pendingStepCount >> heldSceneEditCount >> startPosition >> bStartQueued >> bSimulate >> bStartAtPosition >> bStartMovePending >> bEjected;
        constexpr uint8 kMaxState    = static_cast<uint8>( PlaySessionState::Paused );
        const bool      bFullyRead   = bHead && archive.isOk();
        const bool      bKnownStates = state <= kMaxState && queuedState <= kMaxState;
        if ( bFullyRead == false || bKnownStates == false )
        {
            SW_LOG_WARNING_ID( "EditorPlaySessionSubsystem.CarriedPlaySessionUnreadable", "The play session from the previous editor instance could not be read - starting stopped" );
            return false;
        }
        data._state              = static_cast<PlaySessionState>( state );
        data._queuedState        = static_cast<PlaySessionState>( queuedState );
        data._pendingStepCount   = pendingStepCount;
        data._heldSceneEditCount = heldSceneEditCount;
        data._startPosition      = startPosition;
        data._bStartQueued       = bStartQueued ? SW_TRUE : SW_FALSE;
        data._bSimulate          = bSimulate ? SW_TRUE : SW_FALSE;
        data._bStartAtPosition   = bStartAtPosition ? SW_TRUE : SW_FALSE;
        data._bStartMovePending  = bStartMovePending ? SW_TRUE : SW_FALSE;
        data._bEjected           = bEjected ? SW_TRUE : SW_FALSE;
        data._snapshot           = std::move( *snapshot );
        return true;
    }

    bool EditorPlaySessionSubsystem::captureSnapshot( PlaySessionData& data )
    {
        return EditorPlaySessionSubsystemInternal::capturePlaySnapshot( data, data._pfnSnapshotSaveForTest );
    }

    void EditorPlaySessionSubsystem::restoreSnapshot( PlaySessionData& data )
    {
        EditorPlaySessionSubsystemInternal::restorePlaySnapshot( data );
    }
} // namespace sw::editor
