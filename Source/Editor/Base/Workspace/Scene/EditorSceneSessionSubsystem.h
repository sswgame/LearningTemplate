/**
 * @file EditorSceneSessionSubsystem.h
 * @brief 편집 중인 씬의 문서 세션입니다 — 메인 되돌리기 스택 · 원본 파일 기준 · 미저장 · 본 씬 세대 · 씬 파일 요청. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct SceneHandle;

    template <typename T>
    class TaskFuture;

    enum class SceneLoadType : uint8; // Engine/World/Scene/SceneSubsystem.h
} // namespace sw

namespace sw::editor
{
    class EditorSelectionSubsystem;

    /** @brief UI(메뉴 · 파일 대화상자 · 콘텐츠 브라우저)가 게임 단계에 넘기는 씬 파일 요청의 종류입니다. */
    ENUM()
    enum class EditorSceneFileRequestType : uint8
    {
        Open,          ///< 씬 열기(미저장 확인을 거친다 — `EditorSceneFileCommands::tryOpenScene`)
        SaveAs,        ///< 활성 씬을 디스크 경로에 다른 이름으로 저장(`EditorSceneFileCommands::saveActiveSceneAs`)
        UnsavedChoice, ///< 미저장 확인 창의 선택을 적용(`EditorSceneFileCommands::applyUnsavedSceneChoice` — 문서 · 씬 저장, 버리기, 이어서 할 동작)
    };

    /**
     * @class EditorSceneSessionSubsystem
     * @brief 활성 씬을 여닫고 저장하는 편집 세션의 상태를 관리합니다. 에디터 범위가 소유합니다.
     * @details 셸이 인스턴스를 내릴 때 `storeEditSession` 으로 호스트에 맡기고 다음 인스턴스가 `restoreEditSession` 으로 되찾아, 모듈 리로드 · 백엔드 교체 뒤에도 미저장과 선택이 이어진다.
     */
    class SW_EDITOR_API EditorSceneSessionSubsystem final : public EditorSubsystem
    {
    public:
        /**
         * @struct SceneFileRequest
         * @brief 씬 파일 요청 하나입니다(값만 — 경로 사본). 게임 단계 `sceneSession` 이 요청한 순서대로 실행한다.
         * @details 대화상자 결과를 받은 자리(UI 프레임)에서 씬을 읽고 쓰지 않는다 — 언리얼 Slate 가 게임 스레드에 넘기는 명령과 같은 자리.
         */
        struct SceneFileRequest
        {
            string                     _path; ///< Open: 에셋 id(디스크 경로는 받는 쪽이 `AssetPaths::toAssetID` 로 바꿔 온다), SaveAs: 디스크 절대 경로
            EditorSceneFileRequestType _type{ EditorSceneFileRequestType::Open };
            EditorUnsavedChoice        _choice{ EditorUnsavedChoice::None }; ///< UnsavedChoice: 확인 창에서 고른 것
        };

        /** @brief @p undoLimit 는 씬 문서의 메인 되돌리기 스택 한도입니다(`EditorUndoHistorySubsystem::makeConfiguredLimit`). */
        EditorSceneSessionSubsystem( EditorSelectionSubsystem& selection, const UndoBufferLimit& undoLimit );

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorSceneSessionSubsystem", MemoryTag::Editor );
        /** @brief 씬 로드 요청 알림을 겁니다(`acceptOpenedScene`). 이미 도는 요청도 이어받는다. */
        SubsystemInitResult     initializeSubsystem() override;
        void                    resetToFreshEditor() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        // ------------------------------------------------------------------------------
        // 1) 씬 문서: 되돌리기 스택 · 원본 파일 기준 · 미저장
        // ------------------------------------------------------------------------------
        /**
         * @brief 활성 씬의 문서입니다. 메인 되돌리기 스택(범위에 `CommandStack` 으로 걸린다), 원본 파일의 읽은(쓴) 때 내용을 든 쓰기 문, 미저장 판정을 함께 든다.
         * @details 미저장은 문서 패널과 같은 판 번호 != 저장 지점 하나다. 되돌려 저장 지점에 오면 깨끗하다(Godot `EditorUndoRedoManager` 의 저장한 판 비교).
         *          언리얼은 패키지 dirty 비트를 Modify 가 세우고 되돌려도 내리지 않는다. 씬 · 문서 패널이 같은 판정을 쓰도록 Godot 쪽을 골랐다.
         */
        EditorDocument& getSceneDocument() { return _sceneDocument; }
        /** @brief 편집기가 방금 쓴(저장 · 옮김) 활성 씬의 원본 파일 내용을 기준으로 적습니다. 원본이 없으면 아무것도 하지 않습니다. */
        void captureWrittenScene();
        /**
         * @brief 새로 연 활성 씬의 원본 파일을, 그 로드를 요청받았을 때(읽기 앞) 잰 내용으로 기준에 적습니다. 원본이 없으면 아무것도 하지 않습니다.
         * @details 연 뒤에 재면 로드하는 동안의 바깥 쓰기가 기준에 들어 다음 저장이 말없이 덮는다.
         */
        void acceptOpenedScene();
        /**
         * @brief 활성 씬이 바뀌었다고 알립니다. 씬을 바꾼 모든 편집이 지나는 한 곳이다(기록 · 되돌리기 · 개발 명령). 미저장은 씬 문서의 판 번호가 정한다.
         * @details 편집을 막는 작업(`EditorPlaySessionSubsystem::lockSceneEdits`) 중에 오면 편집 허용 답을 묻지 않은 경로가 씬을 바꾼 것이다. 오류를 남기고 그 작업이
         *          알게 한다(`EditorPlaySessionSubsystem::recordSceneEditWhileHeld`, 베이크는 결과를 버리고 멈춘다). 막는 작업 자신은 잠금을 푼 뒤에 알린다.
         */
        void notifySceneEdited();
        /** @brief 되돌리기 기록 없이 씬을 바꿨습니다(굽기 결과 경로 · 자동 저장 복원 · 개발 명령). `notifySceneEdited` 에 더해 다음 저장까지 미저장이다(`EditorDocument::markUnsaved`). */
        void markSceneUnsaved();
        /** @brief 지금 씬을 저장한 상태로 삼습니다. 저장에 성공했거나 편집을 버리기로 했을 때 부릅니다(`EditorDocument::markSaved`). */
        void markSceneSaved() { _sceneDocument.markSaved(); }
        /** @brief 저장하지 않은 씬 변경이 있으면 true 입니다(`EditorDocument::isUnsaved`). */
        bool isSceneUnsaved() const { return _sceneDocument.isUnsaved(); }
        /** @brief 씬을 바꾼 편집(`notifySceneEdited`)마다 하나씩 오르는 번호입니다. 자동 저장이 지난 사본 뒤 편집이 있었는지 본다. */
        uint32 getSceneEditSerial() const { return _sceneEditSerial; }
        /** @brief 씬의 인스턴스에서 바로 프리팹에 적용할 때 쓰는 문입니다. 거절한 디스크 내용을 기억해야 다시 적용이 덮어쓰므로 호출마다 만들지 않는다(`EditorInspectorCommands::applyToPrefab`). */
        AssetWriter& getPrefabApplyWriter() { return _prefabApplyWriter; }

        // ------------------------------------------------------------------------------
        // 2) 씬 세대와 인스턴스 사이의 세션
        // ------------------------------------------------------------------------------
        /** @brief 씬 세대 @p generation 을 이미 본 것으로 적습니다. 선택 · 되돌리기 기록은 그대로다(Stop 이 되돌린 씬). */
        void setObservedSceneGeneration( uint64 generation ) { _observedSceneGeneration = generation; }
        /**
         * @brief @p generation 이 본 세대와 다르면(씬이 바뀌었으면) 옛 씬을 가리키던 선택 · Undo 스택을 버리고 true 입니다. 같으면 아무것도 하지 않습니다.
         * @details Undo 스택: 명령의 XML 스냅숏은 사라진 씬의 것이다. 남기면 Edit 메뉴가 Undo 를 켜 둔 채로 두고, 눌러도 아무 일도 없거나
         *          이름이 같은 새 씬의 오브젝트를 덮어쓴다.
         *          프리팹 격리 스택은 프리팹 창(`PrefabEditorPanel`)이 자기 미리보기 씬과 함께 들어 메인 씬이 바뀌어도 영향이 없다.
         *          미저장은 씬 문서의 스택이 정한다. 비운 스택의 시작이 저장 지점이라 새 씬은 깨끗하다. 플레이 중에 바뀐 씬은 편집 씬이 아니고(게임의 레벨 이동),
         *          그때 스택은 편집 씬의 내역을 맡겨 둔 채라(`CommandStack::suspendHistory`) 비워도 편집 씬의 미저장이 남는다. 지우면 Stop 뒤 종료 · 씬 열기가
         *          묻지 않고 편집을 버린다. Stop 은 되돌린 씬을 본 세대로 직접 적는다(`EditorPlaySessionSubsystem::applyState`).
         */
        [[nodiscard]] bool applySceneGeneration( uint64 generation );
        /** @brief 인스턴스가 종료하기 전에 선택 · 미저장 표시 · 씬 파일의 디스크 기준을 호스트의 맡김 칸에 맡깁니다. 다음 인스턴스가 `restoreEditSession` 으로 찾아갑니다. */
        void storeEditSession() const;
        /**
         * @brief 앞선 인스턴스가 맡긴 선택 · 미저장 표시를 되찾습니다. 앞선 인스턴스가 있었으면 true 입니다(씬이 그 뒤에 바뀌었으면 값은 버리지만 true).
         * @details 지금 씬 세대를 이미 본 것으로 둔다 — 새 인스턴스가 지금 씬을 "새 씬" 으로 여겨 되돌리기 기록을 비우지 않게 한다(`applySceneGeneration`).
         *          씬 오브젝트는 같은 id 로 이어지므로(게임 상태 복원 · 같은 씬) 선택 id 와 되돌리기 명령이 그대로 맞는다.
         */
        [[nodiscard]] bool restoreEditSession();

        // ------------------------------------------------------------------------------
        // 3) 씬 파일 요청. UI 는 요청만 남기고 게임 단계(`EditorGameStepOrder::kSceneSession`)가 요청한 순서대로 연다 · 저장한다
        // ------------------------------------------------------------------------------
        /** @brief 에셋 id @p path 의 씬 열기를 요청합니다(미저장 확인은 게임 단계의 `tryOpenScene` 이 띄운다). */
        void requestLoadScene( string_view path );
        /** @brief 활성 씬을 디스크 절대 경로 @p absPath 에 다른 이름으로 저장하기를 요청합니다(Save As 대화상자 결과). */
        void requestSaveSceneAs( string_view absPath );
        /** @brief 미저장 확인 창(View)의 선택 @p choice 를 요청합니다 — 저장 · 버리기 · 이어서 할 동작은 게임 단계가 한다. */
        void requestUnsavedSceneChoice( EditorUnsavedChoice choice );
        /** @brief 쌓인 씬 파일 요청을 요청한 순서대로 @p outListRequest 에 옮깁니다(게임 단계 쪽). 없으면 false 입니다. */
        [[nodiscard]] bool takeSceneFileRequests( vector<SceneFileRequest>& outListRequest );

        /** @brief 미저장 확인 뒤에 이어서 할 씬 동작을 등록합니다. */
        void                     setPendingSceneAction( EditorPendingSceneAction action, string_view loadPath = {} );
        EditorPendingSceneAction getPendingSceneAction() const { return _pendingSceneAction; }
        const string&            getPendingSceneActionPath() const { return _pendingSceneActionPath; }
        void                     clearPendingSceneAction();

        // ------------------------------------------------------------------------------
        // 4) 창 제목 — ImGui 없이 값만 다룬다
        // ------------------------------------------------------------------------------
        /**
         * @brief 에디터 창 제목 `<게임> — <씬>[*] — SW Editor` 를 씁니다. 씬이 없으면 `<게임> — (no scene) — SW Editor`(언리얼 `MyGame - Lvl_Main* - Unreal Editor`, 유니티 `MyGame - Main.unity* - Unity` 에 해당).
         * @details ImGui 없이 글자만 만든다. 셸(`ImGuiEditor::updateUI`)이 프레임마다 `MainWindowSubsystem::setBaseTitle` 에 건다(창에 거는 일은 엔진 추적기가 실행 정보를 붙여 한다).
         * @param gameName 팩 설정의 창 제목(`PackEngineSettings::_windowTitle`)
         * @param scenePath 활성 씬의 소스 경로(저장한 적 없는 씬이면 씬 이름). 마지막 조각에서 `.scene.xml` 을 제거한 이름을 쓴다
         * @param bDirty 씬 또는 열린 문서 중 미저장이 있으면 true — 씬 이름 뒤에 `*`
         * @param pPlayState Play · Simulate 중이면 "Playing" · "Simulating" 같은 글을 끝에 괄호로 붙인다. 편집 중이면 nullptr
         */
        static string makeWindowTitle( string_view gameName, string_view scenePath, bool bDirty, const utf8* pPlayState );
        /** @brief 제목이 미저장 표시(`*`)를 달고 있으면 true 입니다(감시 값 `Editor.WindowTitleDirty`). */
        static bool isDirtyWindowTitle( string_view title );

    private:
        /** @brief 씬 로드 요청을 받아 그 파일의 지금 내용을 재어 둡니다. 플레이 중의 이동은 편집 씬이 아니라 재지 않습니다. */
        void onSceneLoadRequested( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future );
        /** @brief 활성 씬 원본 파일의 디스크 자리입니다. 씬이나 원본이 없으면 빈 값입니다. */
        [[nodiscard]] static optional<DiskPath> findActiveSceneFile();
        /** @brief 활성 씬 원본 파일의 기준 해시입니다. 원본이나 기준이 없으면 0 입니다(다음 에디터 인스턴스에 맡긴다). */
        [[nodiscard]] uint64 getSceneBaselineHash() const;
        /** @brief 앞선 인스턴스가 맡긴 해시 @p storedHash 를 활성 씬 원본 파일의 기준으로 되살립니다. 0(맡긴 것이 없다)이면 지금 디스크를 잽니다. */
        void restoreSceneBaseline( uint64 storedHash );

    private:
        EditorSelectionSubsystem&         _selection;
        uint64                            _observedSceneGeneration;
        LockedSwapQueue<SceneFileRequest> _sceneFileRequestQueue; ///< UI 가 넘긴 씬 파일 요청(요청 순서)
        string                            _pendingSceneActionPath;
        EditorDocument                    _sceneDocument;                  ///< 활성 씬의 메인 되돌리기 스택 · 원본 파일 기준 · 미저장(`getSceneDocument`)
        optional<AssetReadBaseline>       _requestedSceneBaseline;         ///< 마지막으로 요청된 씬 파일의 읽기 앞 내용(`acceptOpenedScene` 이 받는다)
        Subscription                      _sceneLoadRequestedSubscription; ///< `onSceneLoadRequested`
        AssetWriter                       _prefabApplyWriter;              ///< `getPrefabApplyWriter`
        uint32                            _sceneEditSerial;                ///< 씬 편집 횟수(`notifySceneEdited` — `getSceneEditSerial`)
        EditorPendingSceneAction          _pendingSceneAction;
    };
} // namespace sw::editor
