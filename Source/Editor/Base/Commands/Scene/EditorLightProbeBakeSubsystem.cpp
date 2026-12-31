#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorLightProbeBakeSubsystem.h"

#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Rendering/Graphics/Lighting/LightProbeGrid.h"
#include "Engine/Rendering/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    SW_EDITOR_SUBSYSTEM( EditorLightProbeBakeSubsystem );
    SW_EDITOR_REGISTER( EditorGameStepRegistration, LightProbeBake, { "lightProbeBake", EditorGameStepOrder::kBake }, &EditorBakeSubsystem::runFrame<EditorLightProbeBakeSubsystem> );

    SW_AUTOMATION_WATCH( editorLightProbeBakeCount, "Editor.LightProbeBakeCount", "Times a lighting.bakeProbes run finished (or was canceled) in the active scene",
                         &EditorBakeSubsystem::tryGetRunCount<EditorLightProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorLightProbeBakeRunning, "Editor.LightProbeBakeRunning", "1 while a light probe bake is running over editor frames",
                         &EditorBakeSubsystem::tryGetRunning<EditorLightProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorBakedLightProbeVolumeCount, "Editor.BakedLightProbeVolumeCount", "Light probe volumes of the active scene with usable baked data",
                         &EditorBakeSubsystem::tryGetBakedTargetCount<LightProbeVolumeComponent>, Render );

    /**
     * @brief 에디터 커맨드 "Bake Light Probes"(`lighting.bakeProbes`) — Build 메뉴와 커맨드 팔레트에서 활성 씬의 라이트 프로브 볼륨을 베이크합니다.
     * @details 선택한 오브젝트 중 볼륨이 있으면 그것만, 없으면 씬의 모든 볼륨을 베이크한다(언리얼 Build Lighting 의 선택 베이크와 같은 구분).
     *          커맨드는 베이크 세션을 시작만 한다. 베이크는 에디터 프레임에 나눠 돌고(나눠 베이크하는 규칙은 세션 헤더), 진행은 상태줄에 보인다.
     */
    SW_EDITOR_COMMAND( LightProbeBake, "lighting.bakeProbes", "Bake Light Probes", "Bakes indirect light for the selected (or every) light probe volume (.probes next to the scene)",
                       EditorCommandInfo( "Lighting", SW_EDITOR_ICON_NAME( "LightGlobal" ) ).inMenu( EditorMenuType::Build, 3310 ),
                       &EditorBakeSubsystem::requestBake<EditorLightProbeBakeSubsystem>, &EditorBakeSubsystem::isCommandEnabled, SceneUnrecorded, nullptr ); // 굽기 작업을 시작한다 — 씬 기록이 아니다

    EditorLightProbeBakeSubsystem::EditorLightProbeBakeSubsystem()
        : EditorBakeSubsystem{
              { "Bake Light Probes", "Nothing to bake - add a Light Probe Volume", "volume(s)" }
    },
        _pOccluders{},
        _job{},
        _volumeObjectID{ 0 },
        _bJobActive{ SW_FALSE }
    {
    }

    void EditorLightProbeBakeSubsystem::collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const
    {
        collectTargetsOf<LightProbeVolumeComponent>( manager, outListObjectID );
    }

    void EditorLightProbeBakeSubsystem::bakeSlice( Scene& scene )
    {
        const Stopwatch stopwatch;
        while ( isRunning() && stopwatch.getElapsed() < kFrameBudget )
        {
            if ( _bJobActive == false && beginNextVolume( scene ) == false )
                continue; // 다음 볼륨으로(이유는 끝 알림에 실린다) — 끝이면 `finish` 가 베이크를 끝낸다
            if ( _job.step( 1 ) )
                completeVolume( scene );
        }
    }

    float32 EditorLightProbeBakeSubsystem::getVolumeProgress() const
    {
        return _job.getProbeCount() > 0 ? static_cast<float32>( _job.getBakedProbeCount() ) / static_cast<float32>( _job.getProbeCount() ) : 0.0f;
    }

    bool EditorLightProbeBakeSubsystem::beginNextVolume( const Scene& scene )
    {
        if ( hasNextTarget() == false )
        {
            finish( false );
            return false;
        }
        _volumeObjectID                    = takeNextTarget();
        LightProbeVolumeComponent* pVolume = findTargetOf<LightProbeVolumeComponent>( _volumeObjectID );
        if ( pVolume == nullptr )
        {
            reportFailure( "a light probe volume was removed before it was baked" );
            return false;
        }
        LightProbeBakeInput  input{};
        const expected<void> started = LightProbeBakeInput::collectInput( scene, *pVolume, _pOccluders, input ).and_then( [&]
        { return _job.begin( pVolume->computeLayout(), input ); } );
        if ( started.has_value() == false )
        {
            reportFailure( StringUtil::toString( started.error() ) );
            return false;
        }
        _bJobActive = SW_TRUE;
        return true;
    }

    void EditorLightProbeBakeSubsystem::completeVolume( const Scene& scene )
    {
        _bJobActive                        = SW_FALSE;
        LightProbeVolumeComponent* pVolume = findTargetOf<LightProbeVolumeComponent>( _volumeObjectID );
        LightProbeGrid             grid{};
        if ( pVolume == nullptr || _job.takeGrid( grid ) == false )
        {
            reportFailure( "a light probe volume was removed while it was baked" );
            return;
        }
        const string assetPath = resolveOutputPath( scene, &pVolume->getOwner(), LightProbeGrid::kExtension );
        if ( assetPath.empty() || writeBaked( assetPath, grid ) == false )
            return;
        const uint32 probeCount = static_cast<uint32>( grid._listProbe.size() );
        if ( pVolume->applyProbeData( std::move( grid ), assetPath ) == false )
        {
            reportFailure( "the baked grid does not fit the volume" );
            return;
        }
        SW_LOG_INFO_ID( "EditorLightProbeBake.BakedLightProbesProbes", "Baked light probes '%#' (%# probes)", assetPath.c_str(), probeCount );
        recordBakedTarget();
    }

    void EditorLightProbeBakeSubsystem::onFinish()
    {
        _bJobActive = SW_FALSE;
        _job        = LightProbeBakeJob{};
        _pOccluders.reset(); // 작업이 빌리던 가림 씬 — 작업을 비운 뒤에 놓는다
    }
} // namespace sw::editor
