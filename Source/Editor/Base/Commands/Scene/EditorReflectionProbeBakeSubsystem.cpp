#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"

#include "Core/Math/PackedValues.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/ReflectionProbeCapture.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    /** @brief 접기 잡의 결과입니다. */
    struct EditorReflectionProbeFilterResult
    {
        ReflectionProbeAsset _data{};
        string               _error{};
        string               _assetPath{};
        uint64               _objectID{ 0 };
        bool                 _bSucceeded{ false };
    };

    /**
     * @brief 접기 잡의 입력입니다. UI 스레드가 만든다. 워커는 찍은 면(읽기만)과 글 사본만 본다.
     * @details 쓸 경로를 주지 않는다. 파일 쓰기 문(`AssetWriter`)은 알림 · 에디터 서비스를 찾으므로 UI 스레드에서만 부른다(`editor::EditorSubsystem::findSubsystem` 은 다른 스레드에서 멈춘다).
     */
    struct EditorReflectionProbeFilterInput
    {
        shared_ptr<const ReflectionProbeFaceSet> _pFaceSet{};
        string                                   _assetPath{};
        uint64                                   _objectID{ 0 };

        /**
         * @brief 워커 본문(`EditorBackgroundJob::start`): 찍은 면을 풀고(half → float) 접고 거릅니다. `.reflprobe` 쓰기와 프로브에 넘기기는 결과를 받은 UI 스레드가 한다.
         * @details 종료 신호를 보지 않고 늘 싣는다(프로브 하나라 짧다).
         */
        static optional<EditorReflectionProbeFilterResult> filter( const EditorReflectionProbeFilterInput& input, const StopToken& /*stopToken*/ )
        {
            EditorReflectionProbeFilterResult result;
            result._assetPath         = input._assetPath;
            result._objectID          = input._objectID;
            const expected<void> made = input._pFaceSet->makeProbeData( result._data );
            result._bSucceeded        = made.has_value();
            if ( made.has_value() == false )
                result._error = StringUtil::toString( made.error() );
            if ( result._bSucceeded && result._data._listTexel.empty() )
            {
                result._bSucceeded = false;
                result._error      = "the baker produced no reflection data";
            }
            return result;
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
        _pFilterJob{ make_unique<EditorBackgroundJob<EditorReflectionProbeFilterInput, EditorReflectionProbeFilterResult>>() }
    {
    }

    EditorReflectionProbeBakeSubsystem::~EditorReflectionProbeBakeSubsystem() = default; // 잡의 상태는 shared_ptr 라 도는 워커가 있어도 이 객체보다 오래 산다

    void EditorReflectionProbeBakeSubsystem::collectTargets( GameObjectManager& manager, vector<uint64>& outListObjectID ) const
    {
        collectTargetsOf<ReflectionProbeComponent>( manager, outListObjectID );
    }

    const utf8* EditorReflectionProbeBakeSubsystem::findStartBlocker() const
    {
        // 버린 요청(`onFinish`)은 대기가 아니다 — 도는 워커가 남아도 그 결과는 세대가 버리므로 새 베이크를 막지 않는다.
        return _pFilterJob->isPending() ? "the previous bake is still filtering a probe - try again in a moment" : nullptr;
    }

    void EditorReflectionProbeBakeSubsystem::bakeSlice( Scene& scene )
    {
        // 앞 프로브의 접기(워커)가 끝났으면 쓰고 넘기고, 아직이면 이 프레임은 기다린다 - 잡은 한 번에 하나다.
        EditorReflectionProbeFilterResult result;
        const AsyncLoadState              poll = _pFilterJob->take( result );
        if ( poll == AsyncLoadState::Pending )
            return;
        if ( poll == AsyncLoadState::Ready )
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
            reportFailure( result._error );
            return;
        }
        ReflectionProbeComponent* pProbe = findTargetOf<ReflectionProbeComponent>( result._objectID );
        if ( pProbe == nullptr )
        {
            reportFailure( "a reflection probe was removed before its bake finished" );
            return;
        }
        // 파일은 넘기기 직전에 쓴다. 취소 · 사라진 프로브의 결과는 여기까지 오지 않아 파일을 남기지 않는다.
        if ( writeBaked( result._assetPath, result._data ) == false )
            return;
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
        RenderThreadSubsystem* pRenderThreadSubsystem = editor::EditorSubsystem::findSubsystem<RenderThreadSubsystem>();
        RenderThread*          pRenderThread          = pRenderThreadSubsystem != nullptr ? pRenderThreadSubsystem->findRenderThread() : nullptr;
        if ( pRenderThread == nullptr || pRenderThread->getDevice() == nullptr )
        {
            reportFailure( "no render thread with a graphics device" );
            return;
        }
        // 쓸 경로는 찍기 전에 정한다(워커는 경로 사본을 받는다). 쓸 자리가 없으면 찍지 않는다.
        const string assetPath = resolveOutputPath( scene, &pProbe->getOwner(), ReflectionProbeAsset::kExtension );
        if ( assetPath.empty() )
            return;
        // 프로브 하나씩 찍는다 — 씬 → 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 명령으로 한다(`ReflectionProbeCapture::captureProbes`).
        vector<ReflectionProbeComponent*> listProbe;
        listProbe.push_back( pProbe );
        vector<ReflectionProbeFaceSet> listFaceSet;
        const expected<void>           captured = ReflectionProbeCapture::captureProbes( *pRenderThread, scene, listProbe, listFaceSet );
        if ( captured.has_value() == false || listFaceSet.empty() )
        {
            reportFailure( captured.has_value() ? string( "the baker captured nothing" ) : StringUtil::toString( captured.error() ) );
            return;
        }
        EditorReflectionProbeFilterInput input;
        input._pFaceSet  = make_shared<const ReflectionProbeFaceSet>( std::move( listFaceSet[0] ) );
        input._assetPath = assetPath;
        input._objectID  = objectID;
        _pFilterJob->start<&EditorReflectionProbeFilterInput::filter>( "EditorReflectionProbeFilter", std::move( input ) );
    }

    void EditorReflectionProbeBakeSubsystem::onFinish()
    {
        _pFilterJob->discard(); // 끝난 결과는 지우고 아직 도는 접기의 결과는 세대가 버린다
    }
} // namespace sw::editor
