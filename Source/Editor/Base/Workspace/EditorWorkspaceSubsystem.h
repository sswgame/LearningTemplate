/**
 * @file EditorWorkspaceSubsystem.h
 * @brief 에디터의 선택, 애셋 포커스, 기즈모, 창 열기 요청을 모아 둡니다. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelOpenRequest.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Base/Workspace/View/GizmoOperation.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;
    class GameObject;
    class GameObjectManager;
    class Scene;
    struct SceneHandle;

    template <typename T>
    class TaskFuture;

    enum class SceneLoadType : uint8; // Engine/World/Scene/SceneSubsystem.h
} // namespace sw

namespace sw::editor
{
    class EditorAssetType;

    /** @brief 에디터 뷰포트 카메라 북마크입니다. 위치, 회전, 궤도 거리를 저장합니다. 궤도 중심은 이 셋에서 구하므로 따로 저장하지 않습니다. */
    struct CameraBookmark
    {
        string  _name;
        float3  _position{ 0.0f, 0.0f, 0.0f };
        float3  _rotation{ 0.0f, 0.0f, 0.0f };
        float32 _orbitDistance{ 5.0f };
        bool    _bValid{ false };
    };

    /**
     * @struct EditorAssetMoveEvent
     * @brief 에셋 옮김 알림 한 번의 내용입니다(`EditorWorkspaceSubsystem::notifyAssetsMoved`).
     * @details 글을 고친 참조 파일 목록도 함께 온다. 깨끗하게 열린 참조 문서는 다시 읽어야 다음 저장에서 옛 id 로 덮어쓰지 않는다.
     *          언리얼은 이름을 바꿀 때 로드된 참조자를 메모리에서 고치지만, 이 엔진은 문서마다 메모리 꼴이 달라 다시 읽기가 그 자리다.
     */
    struct EditorAssetMoveEvent
    {
        /** @brief 에셋 하나의 옮김(옛 id → 새 id)입니다. 두 id 를 한 칸에 두어 평행 목록의 길이가 어긋날 수 없다. */
        struct IDMove
        {
            string _oldID;
            string _newID;
        };

        vector<IDMove> _listMove;        ///< 옮기기마다 옛 · 새 에셋 id
        vector<string> _listRewrittenID; ///< 글을 고친 참조 파일(옮긴 뒤의 id — 함께 옮긴 참조자는 새 id)
    };
    /** @brief 에셋 옮김 알림입니다(`EditorWorkspaceSubsystem::notifyAssetsMoved`). */
    using EditorAssetsMovedDelegate = Delegate<void( const EditorAssetMoveEvent& )>;

    /** @brief UI(메뉴 · 파일 대화상자 · 콘텐츠 브라우저)가 게임 단계에 넘기는 씬 파일 요청의 종류입니다. */
    ENUM()
    enum class EditorSceneFileRequestType : uint8
    {
        Open,          ///< 씬 열기(미저장 확인을 거친다 — `EditorSceneFileCommands::tryOpenScene`)
        SaveAs,        ///< 활성 씬을 디스크 경로에 다른 이름으로 저장(`EditorSceneFileCommands::saveActiveSceneAs`)
        UnsavedChoice, ///< 미저장 확인 창의 선택을 적용(`EditorSceneFileCommands::applyUnsavedSceneChoice` — 문서 · 씬 저장, 버리기, 이어서 할 동작)
    };

    /**
     * @class EditorWorkspaceSubsystem
     * @brief 에디터의 작업 공간 상태(선택, 포커스 애셋, 기즈모, 창 요청)를 관리합니다. 에디터 범위가 소유합니다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorWorkspaceSubsystem : public EditorSubsystem
    {
    public:
        /**
         * @struct SceneFileRequest
         * @brief 씬 파일 요청 하나입니다(값만 — 경로 사본). 게임 단계 `sceneSession` 이 요청한 순서대로 실행한다.
         * @details 대화상자 결과를 받은 자리(UI 프레임)에서 씬을 읽고 쓰지 않는다 — 언리얼 Slate 가 게임 스레드에 넘기는 명령과 같은 자리.
         */
        struct SceneFileRequest
        {
            EditorSceneFileRequestType _type{ EditorSceneFileRequestType::Open };
            string                     _path;                                ///< Open: 에셋 id(디스크 경로는 받는 쪽이 `AssetPaths::toAssetID` 로 바꿔 온다), SaveAs: 디스크 절대 경로
            EditorUnsavedChoice        _choice{ EditorUnsavedChoice::None }; ///< UnsavedChoice: 확인 창에서 고른 것
        };

        REFLECT_BODY( DevReflect );
        /** @brief @p undoLimit 는 씬 문서의 메인 되돌리기 스택 한도입니다(`EditorUndoHistorySubsystem::makeConfiguredLimit`). */
        EditorWorkspaceSubsystem( EditorSelectionSubsystem& editorSelection, const UndoBufferLimit& undoLimit );
        ~EditorWorkspaceSubsystem() override = default;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorWorkspaceSubsystem", MemoryTag::Editor );
        /** @brief 씬 로드 요청 알림을 겁니다(`acceptOpenedScene`). 이미 도는 요청도 이어받는다. */
        SubsystemInitResult     initializeSubsystem() override;
        void                    resetToFreshEditor() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        // ------------------------------------------------------------------------------
        // 1) 선택: 오브젝트와 컴포넌트
        // ------------------------------------------------------------------------------
        uint64 getSelectedObjectID() const;
        /** @brief 처음 선택한 오브젝트입니다. 선택이 없거나 사라졌으면 nullptr 입니다. 이번 호출 안에서만 쓰세요. */
        GameObject* getSelectedObject() const;
        uint64      getSelectedComponentID() const { return _selectedComponentID; }
        void        setSelectedComponentID( uint64 id ) { _selectedComponentID = id; }
        string      getSelectedObjectName() const;
        void        setSelectedComponentKey( string_view key ) { _selectedComponentKey = key; }
        void        clearSelection();

        void selectGameObject( GameObject* pSelected, SelectionMode mode = SelectionMode::Replace );
        /** @brief 여러 오브젝트를 한 번에 고릅니다(`EditorSelectionSubsystem::selectObjects` — 알림 한 번). 행마다 `selectGameObject` 를 부르면 제곱이다. */
        void selectGameObjects( const vector<GameObject*>& listObject, SelectionMode mode = SelectionMode::Replace );
        void selectComponent( GameObject* pSelected, Component* pComp );
        /** @brief 편집기가 방금 쓴(저장 · 옮김) 활성 씬의 원본 파일 내용을 기준으로 적습니다. 원본이 없으면 아무것도 하지 않습니다. */
        void captureWrittenScene();
        /**
         * @brief 새로 연 활성 씬의 원본 파일을, 그 로드를 요청받았을 때(읽기 앞) 잰 내용으로 기준에 적습니다. 원본이 없으면 아무것도 하지 않습니다.
         * @details 연 뒤에 재면 로드하는 동안의 바깥 쓰기가 기준에 들어 다음 저장이 말없이 덮는다.
         */
        void acceptOpenedScene();
        /** @brief 활성 씬 원본 파일의 기준 해시입니다. 원본이나 기준이 없으면 0 입니다(다음 에디터 인스턴스에 맡긴다). */
        [[nodiscard]] uint64 getSceneBaselineHash() const;
        /** @brief 앞선 인스턴스가 맡긴 해시 @p storedHash 를 활성 씬 원본 파일의 기준으로 되살립니다. 0(맡긴 것이 없다)이면 지금 디스크를 잽니다. */
        void restoreSceneBaseline( uint64 storedHash );
        /**
         * @brief 활성 씬의 문서입니다. 메인 되돌리기 스택(범위에 `CommandStack` 으로 걸린다), 원본 파일의 읽은(쓴) 때 내용을 든 쓰기 문, 미저장 판정을 함께 든다.
         * @details 미저장은 문서 패널과 같은 판 번호 != 저장 지점 하나다. 되돌려 저장 지점에 오면 깨끗하다(Godot `EditorUndoRedoManager` 의 저장한 판 비교).
         *          언리얼은 패키지 dirty 비트를 Modify 가 세우고 되돌려도 내리지 않는다. 씬 · 문서 패널이 같은 판정을 쓰도록 Godot 쪽을 골랐다.
         */
        EditorDocument& getSceneDocument() { return _sceneDocument; }
        /** @brief 씬 오브젝트가 원래 id 로 되돌아온 뒤(Stop) 선택을 잇습니다 — 사라진 것만 빼고(여러 선택 유지), 고른 컴포넌트는 키로 다시 찾습니다. */
        void refreshSelectionAfterRestore();

        // ------------------------------------------------------------------------------
        // 2) 애셋 포커스
        // ------------------------------------------------------------------------------
        const string& getFocusedAssetPath() const { return _focusedAssetPath; }
        void          setFocusedAssetPath( const utf8* pPath );
        /**
         * @brief 에셋을 옮겼다고 알립니다(`EditorAssetFileCommands::applyAssetMoves` 가 성공 때 한 번).
         * @details 포커스 경로 · 메인 선택과 미리보기 선택의 에셋 · 활성 씬의 소스 경로를 고치고, 구독한 쪽(열린 문서 패널 — 경로를 고치고 깨끗한 참조 문서는 다시 읽는다)에 알린다(감사 P0-4).
         *          열린 문서 · 씬의 경로도 함께 갱신해 다음 저장이 원래 위치에 파일을 다시 만들거나 옮긴 문서의 편집을 놓치지 않게 한다.
         */
        void notifyAssetsMoved( const EditorAssetMoveEvent& event );
        /** @brief 에셋 옮김 알림입니다. */
        MulticastDelegate<void( const EditorAssetMoveEvent& )>& getAssetsMovedDelegate() { return _assetsMoved; }

        // ------------------------------------------------------------------------------
        // 3) 기즈모: 조작 모드와 로컬 스페이스
        // ------------------------------------------------------------------------------
        GizmoOperation getGizmoOperation() const { return _gizmoOperation; }
        void           setGizmoOperation( GizmoOperation operation ) { _gizmoOperation = operation; }

        bool isGizmoLocalSpace() const { return _bGizmoLocalSpace == SW_TRUE; }
        /** @brief 뷰포트에서 선택하지 못하게 잠갔으면 true 입니다. Hierarchy 에서는 선택할 수 있습니다. 유니티의 Pickability, 언리얼의 잠금에 해당합니다. 저장되지 않습니다. */
        bool isObjectLocked( uint64 objectID ) const;
        /** @brief 뷰포트 선택 잠금을 걸거나 풉니다. */
        void setObjectLocked( uint64 objectID, bool bLocked );
        /** @brief 조작 · 로컬 스페이스를 한 값으로 읽고 씁니다(툴바 위젯이 받고 돌려주는 값). */
        GizmoToolState getGizmoTool() const { return GizmoToolState{ _gizmoOperation, isGizmoLocalSpace() }; }
        void           setGizmoTool( const GizmoToolState& tool )
        {
            _gizmoOperation = tool._operation;
            setGizmoLocalSpace( tool._bLocalSpace );
        }

        // ------------------------------------------------------------------------------
        // 4) 창 열기 요청. 메뉴가 넣고 셸이 소비한다(`EditorMenuBar::processOpenPanelRequests`). 요청은 창 제목이 아니라 패널을 가리킨다 —
        //    제목을 키로 받으면 제목이 바뀐 패널의 요청이 말없이 버려진다. 제목은 셸이 찾은 인스턴스에서 읽고, 찾지 못하면 오류로 남긴다
        // ------------------------------------------------------------------------------
        /** @brief 패널 id 로 열기를 요청합니다. 코드가 아는 패널은 그 클래스의 `kPanelID`(등록 · `findPanel<T>()` 와 같은 상수)를 넘깁니다. */
        void requestOpenPanelByID( string_view panelID );
        /** @brief 열린 패널의 도킹을 풀어 메인 창 밖의 제 OS 창으로 띄우기를 요청합니다(개발 명령 `panel.float` — 보조 창 그리기 · 스왑체인 경로를 시나리오가 본다). */
        void requestFloatPanelByID( string_view panelID );
        /** @brief 애셋 종류 @p type 의 문서를 여는 도구 패널(`EditorPanel::getDocumentType`)을 열기를 요청합니다. */
        void requestOpenDocumentPanel( const EditorAssetType& type );
        /**
         * @brief 에셋 id @p assetPath 를 문서로 받는 패널을 열기를 요청합니다. 여러 패널이 한 종류(Data)를 나눠 받는 문서의 길이다 — 어느 패널인지는 셸이 고른다(`EditorPanelCollectionSubsystem::findPanelForDocument`).
         * @details 받는 패널이 없으면 포커스만 남는다. 문서 자체는 작업 공간 포커스로 넘기므로 부르는 쪽이 `setFocusedAssetPath` 를 먼저 부른다.
         */
        void requestOpenPanelForDocument( string_view assetPath );
        /** @brief 쌓인 열기 요청을 요청한 순서대로 @p outListRequest 에 옮깁니다. 없으면 false 입니다(씬 파일 요청과 같은 꼴 — 한 프레임에 둘이 와도 앞 것이 사라지지 않는다). */
        [[nodiscard]] bool takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outListRequest );

        // ------------------------------------------------------------------------------
        // 5) 씬 파일 요청. UI 는 요청만 남기고 게임 단계(`EditorGameStepOrder::kSceneSession`)가 요청한 순서대로 연다 · 저장한다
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

        /** @brief 마지막으로 동기화한 씬 세대입니다. */
        uint64 getObservedSceneGeneration() const { return _observedSceneGeneration; }
        void   setObservedSceneGeneration( uint64 generation ) { _observedSceneGeneration = generation; }

        /**
         * @brief @p generation 이 본 세대와 다르면(씬이 바뀌었으면) 옛 씬을 가리키던 선택 · Undo 스택을 버리고 true 입니다. 같으면 아무것도 하지 않습니다.
         * @details Undo 스택: 명령의 XML 스냅숏은 사라진 씬의 것이다. 남기면 Edit 메뉴가 Undo 를 켜 둔 채로 두고, 눌러도 아무 일도 없거나
         *          이름이 같은 새 씬의 오브젝트를 덮어쓴다.
         *          프리팹 격리 스택은 프리팹 창(`PrefabEditorPanel`)이 자기 미리보기 씬과 함께 들어 메인 씬이 바뀌어도 영향이 없다.
         *          미저장은 씬 문서의 스택이 정한다. 비운 스택의 시작이 저장 지점이라 새 씬은 깨끗하다. 플레이 중에 바뀐 씬은 편집 씬이 아니고(게임의 레벨 이동),
         *          그때 스택은 편집 씬의 내역을 맡겨 둔 채라(`CommandStack::suspendHistory`) 비워도 편집 씬의 미저장이 남는다. 지우면 Stop 뒤 종료 · 씬 열기가
         *          묻지 않고 편집을 버린다. Stop 은 되돌린 씬을 본 세대로 직접 적는다(`EditorPlaySessionSubsystem::setState`).
         */
        [[nodiscard]] bool applySceneGeneration( uint64 generation );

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

        // ------------------------------------------------------------------------------
        // 6) 스크롤 타깃과 본 계층 팝업
        // ------------------------------------------------------------------------------
        uint64 getScrollToComponentID() const { return _scrollToComponentID; }
        void   setScrollToComponentID( uint64 id ) { _scrollToComponentID = id; }

        // ------------------------------------------------------------------------------
        // 7) 프리팹 인스턴스 경로. 인스턴스 기록은 둘이다 — 씬에 놓은 인스턴스(그 오브젝트가 사는 씬의 `Scene::getGameObjectPrefabPath`)와,
        //    다른 프리팹 인스턴스가 스폰한 중첩 부품(그 씬의 `PrefabInstanceRegistrySubsystem`). "이 오브젝트는 어느 프리팹의 인스턴스인가" 는
        //    `findPrefabPath` 하나로 묻는다. 놓은 인스턴스 기록만 따로 보는 일(복사 · 중첩으로 옮기기)만 `getPlacedPrefabPath` 를 쓴다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 놓은 인스턴스의 프리팹 경로와 그것이 나온 판(`Scene::PlacedPrefab::_sourceHash`)을 오브젝트가 사는 씬(활성 씬이나 미리보기 씬)에 기록합니다. 빈 경로는 연결을 끊습니다. 어느 씬에도 없으면 기록하지 않고 오류 로그를 남깁니다.
         * @details 오브젝트 id 만 받으면 활성 씬으로 읽고 써서 미리보기 창(프리팹 창)의 인스턴스를 놓친다 — 그래서 id 가 아니라 오브젝트를 받는다.
         *          @p loadedOverrideXML 은 사본을 만들 때 원본의 `getPlacedPrefabOverrideXML` 입니다(`Scene::PlacedPrefab::_loadedOverrideXML`).
         */
        void setPlacedPrefabPath( const GameObject& object, string_view prefabPath, uint64 sourceHash, string_view loadedOverrideXML = {} );
        /** @brief 놓은 인스턴스로 기록된 프리팹 경로입니다(오브젝트가 사는 씬의 테이블). 중첩 부품은 여기 없습니다(`findPrefabPath`). 없으면 빈 문자열입니다. */
        string_view getPlacedPrefabPath( const GameObject& object ) const;
        /** @brief 놓은 인스턴스가 읽은 덮어쓰기입니다(`Scene::PlacedPrefab::_loadedOverrideXML`). 없으면 빈 문자열입니다. */
        string_view getPlacedPrefabOverrideXML( const GameObject& object ) const;
        /**
         * @brief @p pObject 가 인스턴스인 프리팹의 경로입니다 — 아직 바깥 인스턴스 아래에 붙은 중첩 부품이면 그 부품의 원본 프리팹, 아니면 놓은 인스턴스 기록입니다.
         * @details 인스펙터의 프리팹 줄 · 계층의 파란 이름 · Apply/Revert 대상 · 프리팹 격리가 모두 이 판정을 쓴다. 프리팹 인스턴스가 아니면 빈 문자열입니다.
         */
        string_view findPrefabPath( const GameObject* pObject ) const;
        /** @brief @p pObject 가 바깥 프리팹 인스턴스가 스폰한 중첩 부품(아직 그 아래에 붙음)이면 true 입니다. 부품은 연결을 따로 끊을 수 없습니다(바깥 인스턴스가 다시 스폰한다). */
        bool isNestedPrefabPart( const GameObject* pObject ) const;
        /** @brief @p object 가 나온 프리팹 파일의 판입니다(`findPrefabPath` 와 같은 기록 — 붙은 부품이면 부품 기록, 아니면 놓은 인스턴스 기록). 인스턴스가 아니거나 판을 모르면 0 입니다. */
        static uint64 findPrefabSourceHash( const GameObject& object );
        /** @brief @p object 의 내용을 프리팹의 다른 판에 맞춘 뒤(적용 · 되돌리기 · 퍼뜨리기) 그 판을 기록합니다. 프리팹 인스턴스가 아니면 아무것도 하지 않습니다. */
        static void setPrefabSourceHash( const GameObject& object, uint64 sourceHash );
        /** @brief 씬의 인스턴스에서 바로 프리팹에 적용할 때 쓰는 문입니다. 거절한 디스크 내용을 기억해야 다시 적용이 덮어쓰므로 호출마다 만들지 않는다(`EditorInspectorCommands::applyToPrefab`). */
        AssetWriter& getPrefabApplyWriter() { return _prefabApplyWriter; }

        // ------------------------------------------------------------------------------
        // 8) 뷰포트 카메라 북마크. 인덱스는 0~8이고 슬롯은 1~9다
        // ------------------------------------------------------------------------------
        void                  setCameraBookmark( uint32 slot, const CameraBookmark& bookmark );
        const CameraBookmark* getCameraBookmark( uint32 slot ) const; ///< 빈 슬롯이면 nullptr

        // ------------------------------------------------------------------------------
        // 9) 컴포넌트 복사, 붙여 넣기, 프리셋(에디터 클립보드)
        // ------------------------------------------------------------------------------
        void          copyComponent( const Component* pComp );
        bool          hasCopiedComponent() const;
        const string& getCopiedComponentTypeName() const { return _copiedComponentTypeName; }
        /** @brief 복사한 컴포넌트의 값입니다(XML — 프리셋 파일과 같은 형식 하나). 붙여 넣기는 `EditorTransformCommands::pasteCopiedComponentValues` 가 합니다. */
        const string& getCopiedComponentXML() const { return _copiedComponentXML; }

        // 붙여 넣기, 프리셋, 정렬, 분배, 바닥 스냅은 여기에 전달 함수를 두지 않는다. 로직은 EditorTransformCommands 에 있고(작업 공간은 클립보드만 보관한다),
        // 커맨드 레지스트리(transform.*)를 거친다.

        // ------------------------------------------------------------------------------
        // 10) 에셋 옮김 뒤 메모리 참조 고치기 · 창 제목 — ImGui 없이 값만 다룬다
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
        FUNCTION( TestCallable )
        void setGizmoLocalSpace( bool bLocal ) { _bGizmoLocalSpace = bLocal ? SW_TRUE : SW_FALSE; }
        /**
         * @brief @p component 의 에셋 경로 칸(`AssetRef<T>` · `DataPath` 와 그 시퀀스, 상속 칸 포함)이 @p mapOldToNew 의 옛 id 면 새 id 로 바꿉니다(감사 P0-4).
         * @details 옮김 맵(옛 id → 새 id)으로 메모리의 참조를 고친다 — 언리얼 "Fix Up Redirectors" 가 로드된 참조자를 고치는 자리다.
         *          바꾼 칸 이름을 @p outListChanged 끝에 더한다 — 부른 쪽이 `onPropertyChanged` 로 알린다(자원을 다시 잡는다). 이 함수는 알리지 않는다.
         * @return 바꾼 값 수입니다(시퀀스는 원소마다).
         */
        FUNCTION( TestCallable )
        static uint32 remapComponentAssetPaths( Component& component, const unordered_map<string, string>& mapOldToNew, vector<hashed_string>& outListChanged );
        /**
         * @brief @p scene 의 조립 기록(`Scene::remapAssetPaths` — 부모 씬 · 인스턴스 씬 · 씬 오브젝트 프리팹), 모든 오브젝트 컴포넌트(`remapComponentAssetPaths` + `onPropertyChanged`),
         *        중첩 프리팹 부품의 프리팹 경로를 고칩니다. 바꾼 참조 수입니다.
         * @details 씬을 다시 읽지 않는다 — 되돌리기 · 선택 · 플레이 상태가 그대로다. 디스크의 씬 글은 `applyAssetMoves` 가 같은 묶음으로 이미 고쳤으므로
         *          메모리를 디스크에 맞출 뿐이라 씬을 dirty 로 만들지 않는다(언리얼은 고친 참조자를 dirty 로 표시해 저장을 요구한다 — 거기서는 디스크를 아직 고치지 않았다).
         */
        FUNCTION( TestCallable )
        static uint32 remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& mapOldToNew );

    private:
        EditorSelectionSubsystem&                              _editorSelection;
        uint64                                                 _selectedComponentID;
        uint64                                                 _observedSceneGeneration;
        uint64                                                 _scrollToComponentID;
        string                                                 _selectedComponentKey;
        string                                                 _focusedAssetPath;
        MulticastDelegate<void( const EditorAssetMoveEvent& )> _assetsMoved;           ///< `notifyAssetsMoved`
        LockedSwapQueue<EditorPanelOpenRequest>                _openPanelRequestQueue; ///< 패널 열기 요청(요청 순서)
        LockedSwapQueue<SceneFileRequest>                      _sceneFileRequestQueue; ///< UI 가 넘긴 씬 파일 요청(요청 순서)
        string                                                 _pendingSceneActionPath;
        string                                                 _copiedComponentXML;
        string                                                 _copiedComponentTypeName;
        EditorDocument                                         _sceneDocument;                  ///< 활성 씬의 메인 되돌리기 스택 · 원본 파일 기준 · 미저장(`getSceneDocument`)
        optional<AssetReadBaseline>                            _requestedSceneBaseline;         ///< 마지막으로 요청된 씬 파일의 읽기 앞 내용(`acceptOpenedScene` 이 받는다)
        Subscription                                           _sceneLoadRequestedSubscription; ///< `onSceneLoadRequested`
        AssetWriter                                            _prefabApplyWriter;              ///< `getPrefabApplyWriter`
        array<CameraBookmark, 9>                               _arrCameraBookmark;
        unordered_set<uint64>                                  _uniqueLockedObjectID; ///< 뷰포트 선택을 잠근 오브젝트 id. 계층 행 · 피킹 후보마다 묻는다 — 목록이면 오브젝트 수 × 잠근 수다
        GizmoOperation                                         _gizmoOperation;
        EditorPendingSceneAction                               _pendingSceneAction;
        uint32                                                 _sceneEditSerial; ///< 씬 편집 횟수(`notifySceneEdited` — `getSceneEditSerial`)
        uint8                                                  _bGizmoLocalSpace  : 1;
        [[maybe_unused]] uint8                                 _reservedWorkspace : 6;
    };
} // namespace sw::editor
