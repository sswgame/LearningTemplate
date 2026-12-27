/**
 * @file EditorPanelCollectionSubsystem.h
 * @brief 에디터 패널 인스턴스를 한곳에서 등록하고 관리합니다. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorExtensionRegistration.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/Workspace/IEditorPanelSubsystem.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class EditorDocumentAutosaveScheduler;
    class EditorPanelTitleCache;

    /** @brief 에디터 패널의 카테고리입니다. */
    ENUM()
    enum class EditorPanelCategory : uint8
    {
        Core = 0, // Hierarchy, Inspector, Scene, Game, Console, Profiler, ContentBrowser
        Tool,     // Sequencer, AnimationGraph, DialogueGraph, Prefab, TileMap, SpriteClip
        Custom,   // 게임/플러그인 커스텀 패널
    };

    /**
     * @brief Panel 메뉴와 그리기 차례입니다. 에디터 패널마다 열거자 하나이고, 위에서부터 앞이다. 값을 적지 않아 두 패널이 한 자리를 손 번호로 겹칠 수 없다.
     * @details 확장 모듈의 패널은 `Extension`(맨 뒤)이나 이웃 에디터 패널의 열거자를 쓴다. 값이 같은 패널끼리는 id 사전순이다(`EditorExtensionRegistration::_order`).
     *          언리얼 탭 스포너는 메뉴 그룹 안 등록 차례, 유니티 `MenuItem` 은 손 번호(priority)다. 여기는 에디터 패널 차례를 한 표로 둔다.
     */
    enum class EditorPanelOrder : int32
    {
        Hierarchy,
        Inspector,
        SceneView,
        GameView,
        OutputLog,
        Profiler,
        ContentBrowser,
        History,
        GlobalVariables,
        RenderTarget,
        RenderDebugger,
        VolumetricFog,
        UIPreview,
        Sequencer,
        SequenceDebugger,
        AnimationGraph,
        DialogueGraph,
        Material,
        MaterialGraph,
        VFXPreview,
        LensFlare,
        MeshPreview,
        TexturePreview,
        AnimationClipPreview,
        Facial,
        RagdollPreview,
        DestructionPreview,
        CollisionResponse,
        PrefabOverrides,
        PrefabEditor,
        TileMap,
        TileSet,
        SpriteClip,
        SpriteLibrary,
        AnimationRewind,
        RigDebug,
        DataTable,
        Catalog,
        InputMap,
        UserSettings,
        Preferences,
        ProjectSettings,
        Shortcuts,
        Modules,
        TestRunner,
        Multiplayer,
        MapCheck,
        StreamingCells,
        DataLayers,
        BugReport,
        RecoveredScene,
        Memory,
        SourceControlChanges,
        Packaging,
        AudioMixer,
        AudioEventBrowser,
        AudioGraph,
        HapticEffect,
        Extension, ///< 확장 모듈 패널(같은 값끼리 id 사전순)
    };

    struct EditorPanelRegistration;

    /** @brief 등록된 에디터 패널 항목의 메타데이터입니다. */
    struct EditorPanelEntry
    {
        string                         _id;
        string                         _title;
        EditorPanelCategory            _category{ EditorPanelCategory::Core };
        unique_ptr<EditorPanel>        _pInstance;
        const EditorPanelRegistration* _pRegistration{ nullptr }; ///< 이 인스턴스를 만든 등록 항목(패널은 등록 줄로만 만든다)
        bool                           _bOpenByDefault{ false };  ///< 만든 직후의 가시성(`windows.json` 복원 전) — 기본 배치로 되돌릴 때 핵심 패널을 이 값으로 둔다
        uint64                         _drawNanosSum{ 0 };        ///< `-gv_editorPanelTimes` 가 모으는 그리기 시간의 합(ns)
        uint64                         _drawNanosMax{ 0 };        ///< 그중 가장 긴 한 프레임의 시간(ns)
        uint64                         _gatherNanosSum{ 0 };      ///< 같은 프레임들의 `gather` 시간 합(ns — 그리기 합에 들어 있다, `EditorPanel::gatherViewState`)
        uint64                         _lastDrawNanos{ 0 };       ///< 마지막으로 잰 프레임의 그리기 시간(ns, 모으기 포함 — 감시 값 `Editor.PanelDrawUs`)
        uint64                         _lastGatherNanos{ 0 };     ///< 마지막으로 잰 프레임의 모으기 시간(ns — 감시 값 `Editor.PanelGatherUs`)
        ProfileScopeID                 _profileScopeID{};         ///< 프로파일러 구간 `GT.Editor.panel.<id>`(처음 그릴 때 등록한다)
    };

    /** @brief 가장 최근에 그린 미리보기 창의 재생 막대 상태입니다 — 감시 값이 읽는다(창은 RTTI 없이 찾을 수 없다). */
    struct EditorPreviewBarRecord
    {
        float32 _timeScale{ 1.0f };
        bool    _bFloorShown{ true };
        bool    _bAxesShown{ true };
        bool    _bSkyPrefab{ false };   ///< 하늘 프리팹(HDRI)을 골랐다
        bool    _bModelSphere{ false }; ///< 대상이 기본 도형(구)이다
    };

    /**
     * @struct EditorPanelRegistration
     * @brief 패널 한 종류의 등록 항목입니다. 패널의 .cpp 가 `SW_EDITOR_PANEL` 로 둡니다.
     * @details `_pID` 는 `windows.json` 의 가시성 키이자 `-gv_editorOpenPanel` 의 값이다. `_order` 는 Panel 메뉴와 그리기 순서이고,
     *          카테고리는 Panel 메뉴의 Panels 와 Tools 그룹을 정한다.
     */
    struct EditorPanelRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_KIND( "panel" );

        EditorPanelCategory _category;
        unique_ptr<EditorPanel> ( *_pCreate )();
    };

    /**
     * @class EditorPanelCollectionSubsystem
     * @brief 에디터 패널 인스턴스를 한곳에서 등록하고 관리합니다. 에디터 범위가 소유합니다.
     * @details 아래 층이 보는 패널 진입점(`IEditorPanelSubsystem`)도 이것이 구현한다. 에디터 범위가 그 인터페이스로도 드러낸다(`EditorBuiltinSubsystems::install`).
     */
    class SW_EDITOR_API EditorPanelCollectionSubsystem : public IEditorPanelSubsystem
    {
    public:
        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorPanelCollectionSubsystem", MemoryTag::Editor );
        /** @brief Shift+Space 최대화와 플레이 때 최대화가 함께 쓰는 임시 레이아웃 이름입니다(에디터 상태 폴더의 `Temp`). */
        static constexpr const utf8* kMaximizeLayoutName = "maximize-restore";
        EditorPanelCollectionSubsystem();
        ~EditorPanelCollectionSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 창 이름 표 · 미리보기 막대 기록 · 문서 자동 저장 주기를 새로 만듭니다. 패널은 하위 객체를 모두 되돌린 뒤 `resetAllPanels` 가 새로 만든다 — 새 패널이 되돌린 값을 읽는다. */
        void resetToFreshEditor() override;
        EditorPanelCollectionSubsystem( const EditorPanelCollectionSubsystem& )            = delete;
        EditorPanelCollectionSubsystem& operator=( const EditorPanelCollectionSubsystem& ) = delete;

        const vector<EditorPanelEntry>& getPanels() const { return _listPanel; }
        /**
         * @brief 패널 클래스로 찾습니다. 없으면 nullptr 입니다.
         * @details id 는 그 클래스의 `kPanelID` 하나에서 온다 — 등록(`SW_EDITOR_PANEL( T, T::kPanelID, … )`)도 같은 상수라, 이름을 바꿔도 조회가 조용히 nullptr 이 되지 않는다.
         *          코드가 아는 패널은 이것으로만 찾는다. 문자열 id 조회는 실행 중에 들어온 글(콘솔 인자 · `-gv_` · 창 배치 파일)용 `findPanelByID` 다.
         */
        template <typename TPanel>
        TPanel* findPanel() const
        {
            return static_cast<TPanel*>( findPanelByID( TPanel::kPanelID ) );
        }
        /** @brief 패널 클래스로 열거나 닫습니다. 그 패널이 없으면 false 입니다(`findPanel` 과 같은 상수로 찾는다). */
        template <typename TPanel>
        bool setPanelOpen( bool bOpen )
        {
            return setPanelOpen( TPanel::kPanelID, bOpen );
        }
        /** @brief 실행 중에 들어온 id(콘솔 인자 · `-gv_` · 창 배치 파일 · 등록 목록)나 창 제목으로 찾습니다. 코드가 아는 패널은 `findPanel<T>()` 로 찾습니다. */
        EditorPanel* findPanelByID( string_view panelID ) const;
        /** @brief 애셋 종류 @p kind 의 문서를 여는 패널(`EditorPanel::getDocumentKind`)입니다. 없으면 nullptr 입니다. */
        EditorPanel* findDocumentPanel( const EditorAssetType& kind ) const;
        /** @brief 에셋 id @p assetPath 를 여는 패널입니다(`choosePanelForDocument`). 받는 패널이 없으면 nullptr 입니다. */
        EditorPanel* findPanelForDocument( string_view assetPath ) const;
        /**
         * @brief @p listPanel 가운데 @p assetPath 를 열 패널을 고릅니다. 포커스된 창이 받으면 그 창, 아니면 전용 창, 이미 열린 창, 받는 넓이가 좁은 창(`EditorDocumentScope`) 차례입니다.
         * @details Data 종류 하나를 여러 패널이 나눠 받아(전용 카탈로그 창 · 카탈로그 편집기 · 데이터 테이블) 종류만으로는 고를 수 없다. 언리얼은 에셋 클래스마다 편집기가 하나라 이 차례가 없다.
         *          포커스가 먼저인 까닭은 데이터 테이블에서 카탈로그 파일을 고르는 사람이 표로 보기를 원한 것이기 때문이다.
         */
        [[nodiscard]] static EditorPanel* choosePanelForDocument( const vector<EditorPanel*>& listPanel, string_view assetPath );
        /** @brief id(또는 창 제목)로 열거나 닫습니다. 확장 모듈의 패널과 실행 중 id 용입니다 — 코드가 아는 패널은 `setPanelOpen<T>()` 를 씁니다. */
        bool setPanelOpen( string_view panelID, bool bOpen ) const;
        void clear();
        /** @brief `SW_EDITOR_PANEL` 로 등록된 패널을 순서대로 만들어 둡니다. 이전 목록은 버립니다. */
        void registerDefaultPanels();
        /**
         * @brief 등록 목록과 맞춥니다. 새 항목은 인스턴스를 만들고(지난번에 열려 있던 id 이면 열린 채로), 사라진 항목의 인스턴스는 종료합니다.
         *        새 항목의 제목이 비었거나 패널 이름 표(`EditorPanelTitles`)에 줄이 없으면 치명 오류로 멈춥니다.
         * @details 세대(`EditorExtensionRegistrationList::getGeneration`)가 같으면 바로 반환한다. 에디터 프레임 앞과 등록이 빠진 그 자리에서 호출한다
         *          (`EditorBuiltinSubsystems::syncExtensionRegistrations` — 모듈을 내리기 전, 그 코드가 살아 있을 때다). 사라진 항목이 열려 있었으면 id 로 기억해 두었다가
         *          같은 id 가 다시 등록되면 연 채로 만든다. 저장하지 않은 문서는 경고하고 버린다.
         */
        void syncWithRegistry();
        /**
         * @brief 핵심(Core)이 아닌 패널(도구 · 커스텀 · 확장)을 닫고 등록 줄로 새 인스턴스를 만듭니다 — 새 에디터 세션과 같은 상태입니다. 바꾼 수를 반환합니다.
         * @details 연 문서 · 그래프 · 맵 · 최근 목록 같은 패널 상태는 인스턴스가 소유하므로, 다시 만드는 것이 초기화다(패널마다 초기화 함수를 두지 않는다).
         *          저장하지 않은 편집은 버린다.
         */
        uint32 resetOptionalPanels();
        /**
         * @brief 핵심 패널까지 모두 등록 줄로 새 인스턴스를 만들고 만든 직후의 가시성으로 둡니다 — 새 에디터 프로세스와 같은 패널 상태입니다. 바꾼 수를 반환합니다.
         * @details 체인의 다음 단계 앞(`EditorAutomationScenarioReset`)에서 쓴다. 핵심 패널이 쥔 상태(검색 칸 · 필터 · 뷰포트 토글)도 앞 단계의 것이 남지 않는다.
         */
        uint32 resetAllPanels();
        /**
         * @brief 핵심(Core) 패널의 가시성을 만든 직후의 값으로 되돌립니다(기본 배치로 되돌리기 — 언리얼 Reset Layout 이 기본 탭을 되살리는 것과 같다).
         * @details 도구 · 커스텀 패널은 그대로 둔다 — 열려 있으면 기본 배치의 제자리에 붙는다. 도크 트리만 되돌리면 닫힌 Hierarchy · Inspector 가 닫힌 채 남았다.
         */
        void restoreCorePanelVisibility();
        void drawOpenPanels();
        /** @brief 감시 대상 패널(`-gv_editorWatchPanel` 의 id)의 마지막 그리기 · 모으기 시간(ns)과 열린 패널 전체의 그리기 합입니다. 재지 않았거나 그 패널이 없으면 false 입니다. */
        [[nodiscard]] bool findWatchedPanelTimes( uint64& outDrawNanos, uint64& outGatherNanos, uint64& outSkippedGatherCount ) const;
        /** @brief 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)입니다(감시 값 `Editor.PanelsDrawUs`). */
        uint64 getLastPanelsDrawNanoseconds() const { return _lastPanelsDrawNanos; }
        /** @brief 마지막으로 등록 목록을 맞출 때 패널을 만드는 데 든 시간(ns)입니다 — 닫힌 패널까지 모두 만든다(감시 값 `Editor.PanelCreateMs`, 지연 생성의 판정 근거). */
        uint64 getLastPanelCreateNanoseconds() const { return _lastPanelCreateNanos; }
        void   shutdownAllPanels();
        /** @brief 창 이름 표의 캐시입니다(`EditorPanelTitles` 가 읽는다). */
        EditorPanelTitleCache& getTitleCache() const { return *_pTitleCache; }
        /** @brief 문서 패널 자동 저장의 주기입니다. */
        EditorDocumentAutosaveScheduler& getDocumentAutosave() const { return *_pDocumentAutosave; }
        const EditorPreviewBarRecord&    getPreviewBarRecord() const { return _previewBarRecord; }
        void                             setPreviewBarRecord( const EditorPreviewBarRecord& record ) { _previewBarRecord = record; }

        // IEditorPanelSubsystem
        bool               focusPanel( EditorPanelID panelID ) override;
        [[nodiscard]] bool maximizePanel( EditorPanelID keepPanelID ) override;
        [[nodiscard]] bool restoreMaximizedLayout() override;
        /** @brief @p scope 안의 dirty 도구 문서를 저장합니다. Focused 는 열려 있고 포커스된 패널만 보고 하나를 저장하면 멈추며, All 은 닫힌 패널까지 모두 저장합니다. */
        [[nodiscard]] EditorDocumentSaveResult saveDirtyDocuments( EditorDocumentSaveScope scope ) override;
        /** @brief 열린 패널과 닫힌 패널을 모두 포함한 dirty 문서 개수를 반환합니다. */
        uint32 countDirtyDocuments() const override;
        /** @brief 모든 dirty 도구 문서를 저장하지 않고 버립니다. */
        void discardAllDirtyDocuments() override;
        void collectOpenDocuments( vector<EditorOpenDocument>& outList ) const override;
        void collectPanelCommandStacks( uint32& outFocusedWindowID, vector<EditorPanelCommandStack>& outList ) const override;

        /** @brief 창 열기 명령의 동작입니다(`SW_EDITOR_PANEL_OPEN_COMMAND`). 모델을 바꾸지 않고 창만 연다. */
        template <typename TPanel>
        static void runOpenCommand()
        {
            EditorPanelCollectionSubsystem* pPanels = findInEditorScope<EditorPanelCollectionSubsystem>();
            if ( pPanels != nullptr )
                (void)pPanels->setPanelOpen<TPanel>( true );
        }

    private:
        /** @brief 아직 등록 목록과 맞춘 적이 없다는 표시값입니다. */
        static constexpr uint32 kNotSynced = constant::invalid_index::kUint32;
        /** @brief `resetOptionalPanels` · `resetAllPanels` 의 몸통입니다. @p bIncludeCore 면 핵심 패널도 다시 만든다. */
        uint32 resetPanels( bool bIncludeCore );

        /**
         * @brief 그린 뒤 Ctrl+Z 가 갈 스택을 포커스 창의 답(`EditorPanel::findPanelCommandStack`)으로 겁니다. 포커스 창이 없거나 겨눈 스택을 보여 주는 창(History)이면 그대로 둔다.
         *        닫힌 패널의 스택을 겨누고 있으면 메인으로 돌린다 — 닫는 길마다 풀지 않아도 된다.
         */
        void updateFocusedCommandStack();
        /** @brief `-gv_editorPanelTimes=N` 이 모은 패널별 시간을 큰 순서로 한 번 로그에 남깁니다(`EditorPanelTime|<id>|avg … us|max … us`). */
        void reportPanelTimes();

    private:
        vector<EditorPanelEntry>                    _listPanel;
        vector<string>                              _listRememberedOpenID; ///< 지운 패널 중 열려 있던 id. 다시 등록되면 연다
        unique_ptr<EditorPanelTitleCache>           _pTitleCache;
        unique_ptr<EditorDocumentAutosaveScheduler> _pDocumentAutosave;
        EditorPreviewBarRecord                      _previewBarRecord{};
        uint32                                      _syncedGeneration;          ///< 마지막으로 맞춘 등록 세대. 맞춘 적이 없으면 kNotSynced 이다
        uint32                                      _panelTimeFrameCount;       ///< 패널 시간을 모은 프레임 수
        uint64                                      _lastPanelsDrawNanos{ 0 };  ///< 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)
        uint64                                      _lastPanelCreateNanos{ 0 }; ///< 마지막 등록 맞추기에서 패널을 만든 시간(ns)
        uint8                                       _bPanelTimesReported : 1;   ///< 한 번 기록했으면 더 모으지 않는다
    };

    /**
     * @brief 패널 종류를 그 패널의 .cpp 에서 등록합니다. 예: `SW_EDITOR_PANEL( HierarchyPanel, HierarchyPanel::kPanelID, EditorPanelCategory::Core, Hierarchy );`
     * @param TPanel   기본 생성자가 있는 `EditorPanel` 구현입니다.
     * @param pID      가시성을 저장하는 키입니다. 패널 클래스의 `kPanelID` 를 넘긴다 — 조회(`findPanel<T>()`)가 같은 상수를 쓴다. 종류 안에서 유일해야 합니다.
     * @param category Panel 메뉴의 그룹입니다.
     * @param order    Panel 메뉴와 그리기 순서 `EditorPanelOrder` 의 열거자 이름입니다(앞 이름공간 없이). 수는 받지 않는다.
     */
#define SW_EDITOR_PANEL( TPanel, pID, category, order )                                                                                                          \
    SW_EDITOR_REGISTER( ::sw::editor::EditorPanelRegistration, Panel_##TPanel, { pID, static_cast<::int32>( ::sw::editor::EditorPanelOrder::order ) }, category, \
                        []() -> ::sw::unique_ptr<::sw::editor::EditorPanel> { return ::sw::make_unique<TPanel>(); } )
} // namespace sw::editor

/**
 * @brief 창 @p TPanel 을 여는 명령(`window.*`)을 등록합니다. 모델을 바꾸지 않으므로 패널 등록(`SW_EDITOR_PANEL`) 옆 View 에 둔다.
 * @code SW_EDITOR_PANEL_OPEN_COMMAND( AudioMixerOpen, "window.audioMixer", AudioMixerPanel ); @endcode
 */
// `TPanel` 은 형식 이름이라 괄호로 감싸면 `runOpenCommand<(TPanel)>` 이 되어 문법이 깨진다. 검사기는 `<TPanel>>` 를 식으로 본다.
// 매크로 본문은 줄 연결이라 중간에 주석을 넣을 수 없어 정의 전체를 범위로 덮는다.
// NOLINTBEGIN(bugprone-macro-parentheses)
#define SW_EDITOR_PANEL_OPEN_COMMAND( name, pID, TPanel )                                                                                                          \
    SW_EDITOR_REGISTER( ::sw::editor::EditorCommandRegistration, Command_##name, { pID, 0 },                                                                       \
                        ::sw::editor::EditorCommandSubsystem::toAction<&::sw::editor::EditorPanelCollectionSubsystem::runOpenCommand<TPanel>>(), nullptr, nullptr, \
                        ::sw::editor::EditorCommandEdit::NoScene, nullptr )
// NOLINTEND(bugprone-macro-parentheses)
