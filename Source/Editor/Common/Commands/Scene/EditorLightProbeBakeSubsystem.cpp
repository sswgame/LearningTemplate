#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorLightProbeBakeSubsystem.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorBakeSession.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Lighting/LightProbeGrid.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Visual/Component/LightProbeVolumeComponent.h"

namespace sw::editor
{
    namespace
    {
        struct EditorLightProbeBakeSubsystemInternal
        {
            /** @brief 굽을 볼륨 — 선택한 오브젝트의 볼륨, 선택에 볼륨이 없으면 씬의 모든 볼륨입니다. */
            static void collectVolumes( GameObjectManager& manager, vector<LightProbeVolumeComponent*>& outListVolume )
            {
                outListVolume.clear();
                vector<GameObject*> listSelected;
                editor::getMainSceneSelection().getSelectedObjects( listSelected );
                for ( GameObject* pObject : listSelected )
                {
                    LightProbeVolumeComponent* pVolume = ( pObject != nullptr ) ? pObject->getComponent<LightProbeVolumeComponent>() : nullptr;
                    if ( pVolume != nullptr )
                        outListVolume.push_back( pVolume );
                }
                if ( outListVolume.empty() == false )
                    return;
                for ( LightProbeVolumeComponent* pVolume : manager.getComponentRegistry().getAll<LightProbeVolumeComponent>() )
                {
                    if ( pVolume != nullptr )
                        outListVolume.push_back( pVolume );
                }
            }

            static LightProbeVolumeComponent* findVolume( uint64 objectID )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                GameObject*        pObject  = pManager != nullptr ? pManager->findGameObjectByID( objectID ) : nullptr;
                return pObject != nullptr ? pObject->getComponent<LightProbeVolumeComponent>() : nullptr;
            }

            static void runFrame( EditorContext& /*context*/, EditorPlaySessionWriteKey key )
            {
                editor::getSubsystem<EditorLightProbeBakeSubsystem>().update( key ); // 필수 - 에디터 서브시스템이다
            }

            [[nodiscard]] static bool readBakeRunCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorLightProbeBakeSubsystem& session = editor::getSubsystem<EditorLightProbeBakeSubsystem>();
                outValue                                     = static_cast<float64>( session.getFinishedRunCount( editor::getSubsystem<SceneSubsystem>().getSceneGeneration() ) );
                return true;
            }

            [[nodiscard]] static bool readBakeRunning( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = editor::getSubsystem<EditorLightProbeBakeSubsystem>().isRunning() ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readBakedVolumeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                uint32             count{ 0 };
                if ( pManager != nullptr )
                {
                    for ( const LightProbeVolumeComponent* pVolume : pManager->getComponentRegistry().getAll<LightProbeVolumeComponent>() )
                    {
                        if ( pVolume != nullptr && pVolume->findProbeData() != nullptr )
                            ++count;
                    }
                }
                outValue = static_cast<float64>( count );
                return true;
            }
        };
    } // namespace

    SW_EDITOR_SUBSYSTEM( EditorLightProbeBakeSubsystem, 9100 );
    SW_EDITOR_GAME_STEP( LightProbeBake, "lightProbeBake", EditorGameStepOrder::kBake, &EditorLightProbeBakeSubsystemInternal::runFrame );

    SW_AUTOMATION_WATCH( editorLightProbeBakeCount, "Editor.LightProbeBakeCount", "Times a lighting.bakeProbes run finished (or was canceled) in the active scene",
                         &EditorLightProbeBakeSubsystemInternal::readBakeRunCount );
    SW_AUTOMATION_WATCH( editorLightProbeBakeRunning, "Editor.LightProbeBakeRunning", "1 while a light probe bake is running over editor frames",
                         &EditorLightProbeBakeSubsystemInternal::readBakeRunning );
    SW_AUTOMATION_WATCH( editorBakedLightProbeVolumeCount, "Editor.BakedLightProbeVolumeCount", "Light probe volumes of the active scene with usable baked data",
                         &EditorLightProbeBakeSubsystemInternal::readBakedVolumeCount );

    EditorLightProbeBakeSubsystem::EditorLightProbeBakeSubsystem()
        : _listObjectID{}
        , _pOccluders{}
        , _job{}
        , _lastError{}
        , _run{}
        , _nextVolumeIndex{ 0 }
        , _bakedCount{ 0 }
        , _startRequested{ false }
        , _bJobActive{ SW_FALSE }
    {
    }

    void EditorLightProbeBakeSubsystem::start( EditorPlaySessionWriteKey key )
    {
        Scene*             pScene       = editor::getActiveScene();
        GameObjectManager* pManager     = editor::getActiveObjectManager();
        SceneSubsystem&    sceneManager = editor::getSubsystem<SceneSubsystem>();
        if ( pScene == nullptr || pManager == nullptr )
        {
            SW_LOG_WARNING_ID( "EditorLightProbeBake.LightProbeBakeRefused", "Light probe bake refused: there is no active scene" );
            return;
        }
        if ( _run.isRunning() )
            return; // 이미 도는 중 - 명령이 꺼져 있어야 하는 경우라 조용히 둔다
        vector<LightProbeVolumeComponent*> listVolume;
        EditorLightProbeBakeSubsystemInternal::collectVolumes( *pManager, listVolume );
        _listObjectID.clear();
        for ( const LightProbeVolumeComponent* pVolume : listVolume )
        {
            if ( pVolume->getOwner() != nullptr )
                _listObjectID.push_back( pVolume->getOwner()->getObjectID() );
        }
        _nextVolumeIndex = 0;
        _bakedCount      = 0;
        _lastError.clear();
        _bJobActive = SW_FALSE;
        _run.begin( key, sceneManager.getSceneGeneration() );
        if ( _listObjectID.empty() )
            finish( false );
    }

    void EditorLightProbeBakeSubsystem::cancel( const utf8* pReason )
    {
        if ( _run.isRunning() == false )
            return;
        _lastError = pReason;
        finish( true );
    }

    void EditorLightProbeBakeSubsystem::resetToFreshEditor()
    {
        _startRequested.store( false, std::memory_order_release );
        cancel( "the editor was reset" );
        _lastError.clear();
    }

    void EditorLightProbeBakeSubsystem::update( EditorPlaySessionWriteKey key )
    {
        if ( _startRequested.exchange( false, std::memory_order_acq_rel ) )
            start( key ); // UI 명령이 남긴 시작 요청 — 씬을 읽고 편집을 막는 일은 게임 스레드가 한다
        if ( _run.isRunning() == false )
            return;
        const utf8* pStopReason = _run.findStopReason();
        if ( pStopReason != nullptr )
        {
            cancel( pStopReason );
            return;
        }
        Scene*          pScene = editor::getActiveScene(); // 멈출 이유가 없으면 활성 씬이 있다
        const Stopwatch stopwatch;
        while ( _run.isRunning() && stopwatch.getElapsedMilliseconds() < EditorBakeSession::kFrameBudgetMilliseconds )
        {
            if ( _bJobActive == false && beginNextVolume( *pScene ) == false )
                continue; // 다음 볼륨으로(이유는 `_lastError`) — 끝이면 `finish` 가 `_run` 을 끝낸다
            if ( _job.step( 1 ) )
                completeVolume( *pScene );
        }
    }

    float32 EditorLightProbeBakeSubsystem::getVolumeProgress() const
    {
        return _job.getProbeCount() > 0 ? static_cast<float32>( _job.getBakedProbeCount() ) / static_cast<float32>( _job.getProbeCount() ) : 0.0f;
    }

    bool EditorLightProbeBakeSubsystem::beginNextVolume( const Scene& scene )
    {
        if ( _nextVolumeIndex >= _listObjectID.size() )
        {
            finish( false );
            return false;
        }
        LightProbeVolumeComponent* pVolume = EditorLightProbeBakeSubsystemInternal::findVolume( _listObjectID[_nextVolumeIndex] );
        ++_nextVolumeIndex;
        if ( pVolume == nullptr )
        {
            reportFailure( "a light probe volume was removed before it was baked" );
            return false;
        }
        LightProbeBakeInput  input{};
        const expected<void> started = LightProbeBakeInput::collectInput( scene, *pVolume, _pOccluders, input ).and_then( [&]()
        { return _job.begin( pVolume->computeLayout(), input ); } );
        if ( started.has_value() == false )
        {
            reportFailure( string( started.error().message() ) );
            return false;
        }
        _bJobActive = SW_TRUE;
        return true;
    }

    void EditorLightProbeBakeSubsystem::completeVolume( const Scene& scene )
    {
        _bJobActive                        = SW_FALSE;
        LightProbeVolumeComponent* pVolume = EditorLightProbeBakeSubsystemInternal::findVolume( _listObjectID[getVolumeIndex()] );
        LightProbeGrid             grid{};
        if ( pVolume == nullptr || _job.takeGrid( grid ) == false )
        {
            reportFailure( "a light probe volume was removed while it was baked" );
            return;
        }
        // 출력 경로 규칙(`<씬>.<오브젝트 이름>.probes`)은 반사 프로브 베이크와 같은 함수 하나다.
        const string& sceneAssetID = scene.getSourcePath(); // 씬의 소스는 늘 에셋 id 다(`SceneSubsystem::saveActiveSceneAs`)
        if ( sceneAssetID.empty() )
        {
            reportFailure( "the scene has never been saved - save it before baking light probes" );
            return;
        }
        const string assetPath = pVolume->getOwner() != nullptr ? makeSceneBakeAssetPath( sceneAssetID, pVolume->getOwner()->getName().view(), LightProbeGrid::kExtension ) : string{};
        if ( assetPath.empty() )
        {
            StringBuilder<constant::buffer::kMax512> failureBuilder;
            failureBuilder.appendFormat( "no bake output for scene '%#' - it must be a .scene.xml resource and the volume needs a named owner", sceneAssetID );
            reportFailure( string( failureBuilder.view() ) );
            return;
        }
        const optional<DiskPath> gridPath = editor::getSubsystem<AssetPaths>().toDiskPath( assetPath );
        AssetWriter              writer;
        const AssetWriteResult   written = gridPath.has_value() ? writer.saveAsset( *gridPath, grid ) : AssetWriteResult::Failed;
        if ( written != AssetWriteResult::Written )
        {
            StringBuilder<constant::buffer::kMax512> failureBuilder;
            failureBuilder.appendFormat( "could not write %#", assetPath );
            if ( written == AssetWriteResult::Refused )
                _lastError = string( failureBuilder.view() ); // 문이 이미 경고로 알렸다 — 끝 알림에만 싣는다
            else
                reportFailure( string( failureBuilder.view() ) );
            return;
        }
        const uint32 probeCount = static_cast<uint32>( grid._listProbe.size() );
        if ( pVolume->applyProbeData( std::move( grid ), assetPath ) == false )
        {
            reportFailure( "the baked grid does not fit the volume" );
            return;
        }
        SW_LOG_INFO_ID( "EditorLightProbeBake.BakedLightProbesProbes", "Baked light probes '%#' (%# probes)", assetPath.c_str(), probeCount );
        ++_bakedCount; // 씬 dirty 는 잠금을 푼 뒤 `finish` 가 표시한다(잠긴 동안의 표시는 잠금을 지나친 편집으로 센다)
    }

    void EditorLightProbeBakeSubsystem::reportFailure( const string& error )
    {
        SW_LOG_ERROR_ID( "EditorLightProbeBake.LightProbeBakeFailed", "Light probe bake failed: %#", error.c_str() );
        _lastError = error;
    }

    void EditorLightProbeBakeSubsystem::finish( bool bCanceled )
    {
        _bJobActive = SW_FALSE;
        _job        = LightProbeBakeJob{};
        _pOccluders.reset(); // 작업이 빌리던 가림 씬 — 작업을 비운 뒤에 놓는다
        _run.end();
        EditorContext& editorContext = editor::getSubsystem<EditorContext>();
        if ( _bakedCount > 0 )
            editorContext.getSubsystem<EditorWorkspaceSubsystem>().markSceneDirty(); // 볼륨의 경로가 바뀌었다 — 저장해야 남는다
        EditorNotificationSubsystem& notification = editorContext.getSubsystem<EditorNotificationSubsystem>();
        const uint32                 volumeCount  = getVolumeCount();
        utf8                         arrMessage[constant::buffer::kMax512];
        if ( volumeCount == 0 )
        {
            notification.push( "Bake Light Probes", "Nothing to bake - add a Light Probe Volume", NotificationKind::Warning );
        }
        else if ( bCanceled || _bakedCount < volumeCount )
        {
            formatstring( arrMessage, constant::buffer::kMax512, "Baked %# of %# volume(s) - %#", _bakedCount, volumeCount, _lastError.c_str() );
            notification.push( "Bake Light Probes", arrMessage, bCanceled ? NotificationKind::Warning : NotificationKind::Error );
        }
        else
        {
            formatstring( arrMessage, constant::buffer::kMax512, "Baked %# volume(s) - save the scene to keep the paths", _bakedCount );
            notification.push( "Bake Light Probes", arrMessage, NotificationKind::Success );
        }
    }

    /**
     * @brief 에디터 커맨드 "Bake Light Probes"(`lighting.bakeProbes`) — Build 메뉴와 커맨드 팔레트에서 활성 씬의 라이트 프로브 볼륨을 베이크합니다.
     * @details 선택한 오브젝트 중 볼륨이 있으면 그것만, 없으면 씬의 모든 볼륨을 베이크한다(언리얼 Build Lighting 의 선택 베이크와 같은 구분).
     *          커맨드는 베이크 세션(`EditorLightProbeBakeSubsystem`)을 시작만 한다 — 베이크는 에디터 프레임에 나눠 돌고(나눠 베이크하는 규칙은 그 헤더), 진행은 상태줄에 보인다.
     */
    namespace
    {
        struct EditorLightProbeBakeCommandInternal
        {
            static void runBake()
            {
                editor::getSubsystem<EditorLightProbeBakeSubsystem>().requestStart(); // 필수 - 에디터 서브시스템이다
            }

            /** @brief 씬이 있을 때 켠다. 편집 허용 답(플레이 중 · 베이크 중이면 꺼진다)은 레지스트리가 함께 묻는다(`EditorCommandEdit::SceneUnrecorded`). */
            static bool isEnabled() { return editor::getActiveObjectManager() != nullptr; }
        };
    } // namespace

    SW_EDITOR_COMMAND( LightProbeBake, "lighting.bakeProbes", &EditorLightProbeBakeCommandInternal::runBake, &EditorLightProbeBakeCommandInternal::isEnabled, SceneUnrecorded ); // 굽기 작업을 시작한다 — 씬 기록이 아니다
} // namespace sw::editor
