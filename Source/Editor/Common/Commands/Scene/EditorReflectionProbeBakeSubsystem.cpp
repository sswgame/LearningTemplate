#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"

#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/ReflectionProbeBaker.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Job/EditorBackgroundJob.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Renderer/RenderThread.h"
#include "Engine/Renderer/RenderThreadSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Visual/Component/ReflectionProbeComponent.h"

namespace sw::editor
{
    namespace
    {
        struct EditorReflectionProbeBakeSubsystemInternal
        {
            /** @brief "could not write <경로>" 입니다. */
            static string makeWriteError( const string& assetPath )
            {
                utf8 arrMessage[constant::buffer::kMax512];
                formatTruncated( arrMessage, constant::buffer::kMax512, "could not write %#", assetPath.c_str() );
                return string{ arrMessage };
            }
        };
    } // namespace

    /** @brief 접기 · 쓰기 잡의 입력입니다. UI 스레드가 만든다 - 워커는 찍은 면(읽기만)과 경로 사본만 본다. */
    struct EditorReflectionProbeFilterInput
    {
        shared_ptr<const ReflectionProbeCapture> _pCapture{};
        optional<DiskPath>                       _dataPath{}; ///< 쓸 파일(UI 스레드가 `AssetPaths` 로 정했다)
        string                                   _assetPath{};
        uint64                                   _objectID{ 0 };
    };

    /** @brief 접기 · 쓰기 잡의 결과입니다. */
    struct EditorReflectionProbeFilterResult
    {
        ReflectionProbeAsset _data{};
        string               _error{};
        string               _assetPath{};
        uint64               _objectID{ 0 };
        bool                 _bSucceeded{ false };
        bool                 _bWriteRefused{ false }; ///< 쓰기 문이 거절했다(경고는 이미 남았다) — 알림에만 까닭을 싣는다
    };

    /**
     * @class EditorReflectionProbeFilterJob
     * @brief 찍은 면을 풀고(half → float) 접고 거르고 `.reflprobe` 로 쓰는 에디터 백그라운드 잡입니다. 프로브에 넘기기(컴포넌트)는 결과를 받은 UI 스레드가 한다.
     */
    class EditorReflectionProbeFilterJob final : public EditorBackgroundJob<EditorReflectionProbeFilterInput, EditorReflectionProbeFilterResult>
    {
    public:
        /** @brief 잡을 냅니다(UI 스레드). */
        void request( EditorReflectionProbeFilterInput input )
        {
            const uint32 generation = beginRequest( std::move( input ) );
            submitJob( "EditorReflectionProbeFilter", SW_DELEGATE_FUNCTION( TaskArgsDelegate, EditorReflectionProbeFilterJob::runJob ),
                       MakeTaskArgs( _pState, generation ) );
        }

    private:
        static void runJob( const TaskArgs& args )
        {
            const shared_ptr<State>          pState     = args.get<shared_ptr<State>>( 0 );
            const uint32                     generation = args.get<uint32>( 1 );
            EditorReflectionProbeFilterInput input;
            if ( readInput( pState, generation, input ) == false )
                return;
            EditorReflectionProbeFilterResult result;
            result._assetPath         = input._assetPath;
            result._objectID          = input._objectID;
            const expected<void> made = ReflectionProbeBaker::makeProbeData( *input._pCapture, result._data );
            result._bSucceeded        = made.has_value();
            if ( made.has_value() == false )
                result._error = string( made.error().message() );
            if ( result._bSucceeded && result._data._listTexel.empty() )
            {
                result._bSucceeded = false;
                result._error      = "the baker produced no reflection data";
            }
            AssetWriter      writer;
            AssetWriteResult written = AssetWriteResult::Written; // 접기가 졌으면 쓰지 않는다 — 까닭은 위에서 정했다
            if ( result._bSucceeded )
                written = input._dataPath.has_value() ? writer.saveAsset( *input._dataPath, result._data ) : AssetWriteResult::Failed;
            if ( written != AssetWriteResult::Written )
            {
                result._bSucceeded    = false;
                result._bWriteRefused = written == AssetWriteResult::Refused;
                result._error         = EditorReflectionProbeBakeSubsystemInternal::makeWriteError( input._assetPath );
            }
            publish( pState, generation, std::move( result ) );
        }
    };

    SW_EDITOR_SUBSYSTEM( EditorReflectionProbeBakeSubsystem, 9110 );
    SW_EDITOR_GAME_STEP( ReflectionProbeBake, "reflectionProbeBake", EditorGameStepOrder::kBake + 1, &EditorBakeSubsystem::runFrame<EditorReflectionProbeBakeSubsystem> );

    SW_AUTOMATION_WATCH( editorReflectionProbeBakeCount, "Editor.ReflectionProbeBakeCount", "Times a lighting.bakeReflectionProbes run finished (or was canceled) in the active scene",
                         &EditorBakeSubsystem::tryGetRunCount<EditorReflectionProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorReflectionProbeBakeRunning, "Editor.ReflectionProbeBakeRunning", "1 while a reflection probe bake is running over editor frames",
                         &EditorBakeSubsystem::tryGetRunning<EditorReflectionProbeBakeSubsystem>, Render );
    SW_AUTOMATION_WATCH( editorBakedReflectionProbeCount, "Editor.BakedReflectionProbeCount", "Reflection probes of the active scene with usable baked data",
                         &EditorBakeSubsystem::tryGetBakedTargetCount<ReflectionProbeComponent>, Render );

    /**
     * @brief 에디터 커맨드 "Bake Reflection Probes"(`lighting.bakeReflectionProbes`) — Build 메뉴와 커맨드 팔레트에서 활성 씬의 반사 프로브를 GPU 로 베이크합니다.
     * @details 선택한 오브젝트 중 반사 프로브가 있으면 그것만, 없으면 씬의 모든 반사 프로브를 베이크한다(`lighting.bakeProbes` 와 같은 나눔).
     *          커맨드는 베이크 세션을 시작만 한다. 베이크는 에디터 프레임에 프로브 단위로 나눠 돌고(그 규칙은 세션 헤더), 진행은 상태줄에 보인다.
     *          편집 상태에서만 켜진다(레지스트리가 묻는 편집 허용 답). 플레이 중에 구우면 플레이가 움직인 오브젝트를 찍는다.
     */
    SW_EDITOR_COMMAND( ReflectionProbeBake, "lighting.bakeReflectionProbes", &EditorBakeSubsystem::requestBake<EditorReflectionProbeBakeSubsystem>, &EditorBakeSubsystem::isCommandEnabled,
                       SceneUnrecorded, nullptr ); // 굽기 작업을 시작한다 — 씬 기록이 아니다

    EditorReflectionProbeBakeSubsystem::EditorReflectionProbeBakeSubsystem()
        : EditorBakeSubsystem{
              { "Bake Reflection Probes", "Nothing to bake - add a Reflection Probe", "probe(s)" }
    },
        _pFilterJob{ make_unique<EditorReflectionProbeFilterJob>() }
    {
    }

    EditorReflectionProbeBakeSubsystem::~EditorReflectionProbeBakeSubsystem() = default; // 잡의 상태는 shared_ptr 라 도는 워커가 있어도 이 객체보다 오래 산다

    void EditorReflectionProbeBakeSubsystem::collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const
    {
        collectTargetsOf<ReflectionProbeComponent>( manager, outListObjectID );
    }

    const utf8* EditorReflectionProbeBakeSubsystem::findStartBlocker() const
    {
        // 취소한 베이크의 접기 · 쓰기가 아직 돈다 - 같은 파일을 겹쳐 쓰지 않게 끝난 뒤에 받는다.
        return _pFilterJob->isPending() ? "the previous bake is still writing a probe - try again in a moment" : nullptr;
    }

    void EditorReflectionProbeBakeSubsystem::bakeSlice( Scene& scene )
    {
        // 앞 프로브의 접기 · 쓰기(워커)가 끝났으면 넘기고, 아직이면 이 프레임은 기다린다 - 잡은 한 번에 하나다.
        EditorReflectionProbeFilterResult result;
        const EditorJobPoll               poll = _pFilterJob->take( result );
        if ( poll == EditorJobPoll::Running )
            return;
        if ( poll == EditorJobPoll::Ready )
            applyResult( result );
        if ( hasNextTarget() == false )
        {
            finish( false );
            return;
        }
        // 찍기(GPU)는 프레임마다 하나다. 그 프로브의 접기는 다음 프레임들에 워커가 한다.
        captureNextProbe( scene );
    }

    void EditorReflectionProbeBakeSubsystem::applyResult( EditorReflectionProbeFilterResult& result )
    {
        if ( result._bSucceeded == false )
        {
            if ( result._bWriteRefused )
                recordReportedFailure( result._error ); // 문이 이미 경고로 알렸다
            else
                reportFailure( result._error );
            return;
        }
        ReflectionProbeComponent* pProbe = findTargetOf<ReflectionProbeComponent>( result._objectID );
        if ( pProbe == nullptr )
        {
            reportFailure( "a reflection probe was removed before its bake finished" );
            return;
        }
        const uint32 resolution = result._data._resolution;
        if ( pProbe->applyProbeData( std::move( result._data ), result._assetPath ) == false )
        {
            reportFailure( "the baked reflection does not fit the probe" );
            return;
        }
        SW_LOG_INFO_ID( "EditorReflectionProbeBake.BakedReflectionProbeX", "Baked reflection probe '%#' (%#x%# octahedral)", result._assetPath.c_str(), resolution, resolution );
        recordBakedTarget();
    }

    void EditorReflectionProbeBakeSubsystem::captureNextProbe( Scene& scene )
    {
        const uint64              objectID = takeNextTarget();
        ReflectionProbeComponent* pProbe   = findTargetOf<ReflectionProbeComponent>( objectID );
        if ( pProbe == nullptr )
        {
            reportFailure( "a reflection probe was removed before it was baked" );
            return;
        }
        // 찍기는 렌더 스레드가 명령으로 한다 — 장치가 붙은 렌더 스레드가 없으면(헤드리스) 찍지 않는다.
        RenderThreadSubsystem* pRenderThreadSubsystem = editor::findSubsystem<RenderThreadSubsystem>();
        RenderThread*          pRenderThread          = pRenderThreadSubsystem != nullptr ? pRenderThreadSubsystem->findRenderThread() : nullptr;
        if ( pRenderThread == nullptr || pRenderThread->getDevice() == nullptr )
        {
            reportFailure( "no render thread with a graphics device" );
            return;
        }
        // 쓸 경로는 찍기 전에 정한다 - 씬 · 서비스는 이 스레드에서만 본다(워커는 경로 사본을 받는다). 저장 안 한 씬이면 찍지 않는다.
        const string& sceneAssetID = scene.getSourcePath(); // 씬의 소스는 늘 에셋 id 다(`SceneSubsystem::saveActiveSceneAs`)
        if ( sceneAssetID.empty() )
        {
            reportFailure( "the scene has never been saved - save it before baking reflection probes" );
            return;
        }
        const string assetPath = pProbe->getOwner() != nullptr ? makeSceneBakeAssetPath( sceneAssetID, pProbe->getOwner()->getName().view(), ReflectionProbeAsset::kExtension ) : string{};
        if ( assetPath.empty() )
        {
            StringBuilder<constant::buffer::kMax512> failureBuilder;
            failureBuilder.appendFormat( "no bake output for scene '%#' - it must be a .scene.xml resource and the probe needs a named owner", sceneAssetID );
            reportFailure( string( failureBuilder.view() ) );
            return;
        }
        optional<DiskPath> dataPath = editor::getSubsystem<AssetPaths>().toDiskPath( assetPath );
        if ( dataPath.has_value() == false )
        {
            reportFailure( EditorReflectionProbeBakeSubsystemInternal::makeWriteError( assetPath ) );
            return;
        }
        // 프로브 하나씩 찍는다 — 씬 → 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 명령으로 한다(`ReflectionProbeBaker`).
        vector<ReflectionProbeComponent*> listProbe;
        listProbe.push_back( pProbe );
        vector<ReflectionProbeCapture> listCapture;
        const expected<void>           captured = ReflectionProbeBaker::captureProbes( *pRenderThread, scene, listProbe, listCapture );
        if ( captured.has_value() == false || listCapture.empty() )
        {
            reportFailure( captured.has_value() ? string( "the baker captured nothing" ) : string( captured.error().message() ) );
            return;
        }
        EditorReflectionProbeFilterInput input;
        input._pCapture  = make_shared<const ReflectionProbeCapture>( std::move( listCapture[0] ) );
        input._dataPath  = std::move( dataPath );
        input._assetPath = assetPath;
        input._objectID  = objectID;
        _pFilterJob->request( std::move( input ) );
    }
} // namespace sw::editor
