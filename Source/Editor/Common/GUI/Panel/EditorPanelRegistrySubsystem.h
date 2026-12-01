/**
 * @file EditorPanelRegistrySubsystem.h
 * @brief 에디터 패널 인스턴스를 한곳에서 등록하고 관리합니다. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/EditorExtensionRegistry.h"
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
} // namespace sw

namespace sw::editor
{
    enum class EditorDocumentSaveScope : uint8;  // IEditorPanelSubsystem.h
    enum class EditorDocumentSaveResult : uint8; // IEditorPanelSubsystem.h

    /** @brief 에디터 패널의 카테고리입니다. */
    ENUM()
    enum class EditorPanelCategory : uint8
    {
        Core = 0, // Hierarchy, Inspector, Scene, Game, Console, Profiler, ContentBrowser
        Tool,     // Sequencer, AnimationGraph, DialogueGraph, Prefab, TileMap, SpriteClip
        Custom    // 게임/플러그인 커스텀 패널
    };

    struct EditorPanelRegistration;

    /** @brief 등록된 에디터 패널 항목의 메타데이터입니다. */
    struct EditorPanelEntry
    {
        string                         _id;
        string                         _title;
        EditorPanelCategory            _category{ EditorPanelCategory::Core };
        unique_ptr<EditorPanel>        _pInstance;
        const EditorPanelRegistration* _pRegistration{ nullptr }; ///< 이 인스턴스를 만든 등록 항목. 직접 registerPanel 한 것은 nullptr 이다
        bool                           _bOpenByDefault{ false };  ///< 만든 직후의 가시성(`windows.json` 복원 전) — 기본 배치로 되돌릴 때 핵심 패널을 이 값으로 둔다
        uint64                         _drawNanosSum{ 0 };        ///< `-gv_editorPanelTimes` 가 모으는 그리기 시간의 합(ns)
        uint64                         _drawNanosMax{ 0 };        ///< 그중 가장 긴 한 프레임의 시간(ns)
        uint64                         _gatherNanosSum{ 0 };      ///< 같은 프레임들의 `gather` 시간 합(ns — 그리기 합에 들어 있다, `EditorPanel::gatherViewState`)
        uint64                         _lastDrawNanos{ 0 };       ///< 마지막으로 잰 프레임의 그리기 시간(ns, 모으기 포함 — 감시 값 `Editor.PanelDrawUs`)
        uint64                         _lastGatherNanos{ 0 };     ///< 마지막으로 잰 프레임의 모으기 시간(ns — 감시 값 `Editor.PanelGatherUs`)
    };
} // namespace sw::editor

namespace sw::editor
{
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
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 등록 항목이 가리키는 패널 생성 함수입니다. */
    template <typename TPanel>
    unique_ptr<EditorPanel> createEditorPanel()
    {
        return make_unique<TPanel>();
    }

    /**
     * @class EditorPanelRegistrySubsystem
     * @brief 에디터 패널 인스턴스를 한곳에서 등록하고 관리합니다. 에디터 범위가 소유합니다.
     */
    class SW_EDITOR_API EditorPanelRegistrySubsystem : public EditorSubsystem
    {
    public:
        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "EditorPanelRegistrySubsystem";
        EditorPanelRegistrySubsystem();
        ~EditorPanelRegistrySubsystem() override;
        const utf8* getSubsystemName() const override { return kSubsystemName; }
        void        resetToFreshEditor() override {} // 패널은 하위 객체를 모두 되돌린 뒤 `resetAllPanels` 가 새로 만든다 — 새 패널이 되돌린 값을 읽는다
        EditorPanelRegistrySubsystem( const EditorPanelRegistrySubsystem& )            = delete;
        EditorPanelRegistrySubsystem& operator=( const EditorPanelRegistrySubsystem& ) = delete;

        /** @brief 패널을 등록합니다. 메뉴에 보이는 이름은 패널의 `getPanelTitle()` 입니다. */
        /**
         * @brief 지금 에디터 범위의 패널 관리자입니다. 컨텍스트가 없으면(에디터 밖 테스트 · 종료 뒤) nullptr 입니다.
         * @details 패널 View 가 자기 패널을 찾는 길(감시 값 · 개발 명령)이다 — View 는 작업 공간 헤더(`EditorSubsystems.h`)를 보지 않는다(`docs/agents/EditorUI.md` MVVM 계약).
         */
        [[nodiscard]] static EditorPanelRegistrySubsystem* findInEditorScope();
        /** @brief 지금 에디터 범위의 패널 관리자입니다. 에디터가 서 있을 때만 부른다(명령 표의 실행 함수) — 없으면 멈춘다. */
        [[nodiscard]] static EditorPanelRegistrySubsystem& getInEditorScope();

        void registerPanel( unique_ptr<EditorPanel> pPanel,
                            string_view             panelID,
                            EditorPanelCategory     category = EditorPanelCategory::Core );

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
        /**
         * @brief 지금 에디터 범위의 패널을 클래스로 찾습니다. 컨텍스트(`findInEditorScope`)나 그 패널이 없으면 nullptr 입니다.
         * @details 패널 View 의 감시 값 · 개발 명령 · 명령 켜짐 판정이 자기 패널을 찾는 한 줄이다 — 예전에는 파일마다 "관리자 찾기 → null 검사 → `findPanel`" 을 손으로 적었다.
         */
        template <typename TPanel>
        [[nodiscard]] static TPanel* findPanelInEditorScope()
        {
            const EditorPanelRegistrySubsystem* pPanels = findInEditorScope();
            return pPanels != nullptr ? pPanels->findPanel<TPanel>() : nullptr;
        }
        /** @brief `findPanelInEditorScope` 와 같되 창이 열려 있을 때만 돌려줍니다(`EditorPanel::isOpen`). 닫힌 창의 값을 감시 값으로 내지 않는 자리가 쓴다. */
        template <typename TPanel>
        [[nodiscard]] static TPanel* findOpenPanelInEditorScope()
        {
            TPanel* pPanel = findPanelInEditorScope<TPanel>();
            return pPanel != nullptr && pPanel->isOpen() ? pPanel : nullptr;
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
        /** @brief id(또는 창 제목)로 열거나 닫습니다. 확장 모듈의 패널과 실행 중 id 용입니다 — 코드가 아는 패널은 `setPanelOpen<T>()` 를 씁니다. */
        bool setPanelOpen( string_view panelID, bool bOpen ) const;
        void clear();
        /** @brief `SW_EDITOR_PANEL` 로 등록된 패널을 순서대로 만들어 둡니다. 이전 목록은 버립니다. */
        void registerDefaultPanels();
        /**
         * @brief 등록 목록과 맞춥니다. 새 항목은 인스턴스를 만들고(지난번에 열려 있던 id 이면 열린 채로), 사라진 항목의 인스턴스는 종료합니다.
         * @details 세대(`EditorExtensionRegistrationList::getGeneration`)가 같으면 바로 반환한다. 에디터 프레임 앞과 등록이 빠진 그 자리에서 호출한다
         *          (`EditorBuiltinSubsystems::syncExtensionRegistrations` — 모듈을 내리기 전, 그 코드가 살아 있을 때다). 사라진 항목이 열려 있었으면 id 로 기억해 두었다가
         *          같은 id 가 다시 등록되면 연 채로 만든다. 저장하지 않은 문서는 경고하고 버린다.
         */
        void syncWithRegistry();
        /**
         * @brief 핵심(Core)이 아닌 패널(도구 · 커스텀 · 확장)을 닫고 등록 줄로 새 인스턴스를 만듭니다 — 새 에디터 세션과 같은 상태입니다. 바꾼 수를 반환합니다.
         * @details 연 문서 · 그래프 · 맵 · 최근 목록 같은 패널 상태는 인스턴스가 소유하므로, 다시 만드는 것이 초기화다(패널마다 초기화 함수를 두지 않는다).
         *          저장하지 않은 편집은 버린다. 등록 줄 없이 직접 넣은 패널(`registerPanel`)은 만들 함수가 없어 닫기만 한다.
         */
        uint32 resetOptionalPanels();
        /**
         * @brief 핵심 패널까지 모두 등록 줄로 새 인스턴스를 만들고 만든 직후의 가시성으로 둡니다 — 새 에디터 프로세스와 같은 패널 상태입니다. 바꾼 수를 반환합니다.
         * @details 체인의 다음 단계 앞(`EditorAutomationStageReset`)에서 쓴다. 핵심 패널이 쥔 상태(검색 칸 · 필터 · 뷰포트 토글)도 앞 단계의 것이 남지 않는다.
         */
        uint32 resetAllPanels();
        /**
         * @brief 핵심(Core) 패널의 가시성을 만든 직후의 값으로 되돌립니다(기본 배치로 되돌리기 — 언리얼 Reset Layout 이 기본 탭을 되살리는 것과 같다).
         * @details 도구 · 커스텀 패널은 그대로 둔다 — 열려 있으면 기본 배치의 제자리에 붙는다. 도크 트리만 되돌리면 닫힌 Hierarchy · Inspector 가 닫힌 채 남았다.
         */
        void restoreCorePanelVisibility();
        void drawOpenPanels();
        /**
         * @brief 프레임마다 열린 패널의 그리기 · 모으기 시간을 잴지 정합니다. 감시 값을 내는 개발 모듈(EditorDev)이 감시 대상 패널이 있는 동안 켠다.
         * @details 패널 관리자는 개발 모듈의 시나리오 변수를 읽지 않고 켜기만 받는다(EditorDev → Editor 한 방향).
         */
        void setDrawTimed( bool bTimed ) { _bDrawTimed = bTimed ? SW_TRUE : SW_FALSE; }
        /** @brief 패널 @p panelID 의 마지막으로 잰 그리기 · 모으기 시간(ns)과 건너뛴 모으기 수입니다. 재지 않았거나 그 패널이 닫혔거나 없으면 false 입니다. */
        [[nodiscard]] bool findPanelTimes( string_view panelID, uint64& outDrawNanos, uint64& outGatherNanos, uint64& outSkippedGatherCount ) const;
        /** @brief 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)입니다(감시 값 `Editor.PanelsDrawUs`). */
        uint64 getLastPanelsDrawNanoseconds() const { return _lastPanelsDrawNanos; }
        /** @brief 마지막으로 등록 목록을 맞출 때 패널을 만드는 데 든 시간(ns)입니다 — 닫힌 패널까지 모두 만든다(감시 값 `Editor.PanelCreateMs`, 지연 생성의 판정 근거). */
        uint64 getLastPanelCreateNanoseconds() const { return _lastPanelCreateNanos; }
        void   shutdownAllPanels();
        /** @brief @p scope 안의 dirty 도구 문서를 저장합니다. Focused 는 열려 있고 포커스된 패널만 보고 하나를 저장하면 멈추며, All 은 닫힌 패널까지 모두 저장합니다. */
        [[nodiscard]] EditorDocumentSaveResult saveDirtyDocuments( EditorDocumentSaveScope scope );
        /** @brief 열린 패널과 닫힌 패널을 모두 포함한 dirty 문서 개수를 반환합니다. */
        uint32 countDirtyDocuments() const;
        /** @brief 모든 dirty 도구 문서를 저장하지 않고 버립니다. */
        void discardAllDirtyDocuments();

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
        vector<EditorPanelEntry> _listPanel;
        vector<string>           _listRememberedOpenID;      ///< 지운 패널 중 열려 있던 id. 다시 등록되면 연다
        uint32                   _syncedGeneration;          ///< 마지막으로 맞춘 등록 세대. 맞춘 적이 없으면 kNotSynced 이다
        uint32                   _panelTimeFrameCount;       ///< 패널 시간을 모은 프레임 수
        uint64                   _lastPanelsDrawNanos{ 0 };  ///< 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)
        uint64                   _lastPanelCreateNanos{ 0 }; ///< 마지막 등록 맞추기에서 패널을 만든 시간(ns)
        uint8                    _bPanelTimesReported : 1;   ///< 한 번 기록했으면 더 모으지 않는다
        uint8                    _bDrawTimed          : 1;   ///< 감시 값이 패널 시간을 읽는 동안 켠다(`setDrawTimed`)
    };
} // namespace sw::editor

/**
 * @brief 패널 종류를 그 패널의 .cpp 에서 등록합니다. 예: `SW_EDITOR_PANEL( HierarchyPanel, HierarchyPanel::kPanelID, EditorPanelCategory::Core, 100 );`
 * @param TPanel   기본 생성자가 있는 `EditorPanel` 구현입니다.
 * @param pID      가시성을 저장하는 키입니다. 패널 클래스의 `kPanelID` 를 넘긴다 — 조회(`findPanel<T>()`)가 같은 상수를 쓴다. 종류 안에서 유일해야 합니다.
 * @param category Panel 메뉴의 그룹입니다.
 * @param order    Panel 메뉴와 그리기 순서입니다. 작을수록 앞입니다.
 */
#define SW_EDITOR_PANEL( TPanel, pID, category, order ) \
    SW_EDITOR_REGISTER( ::sw::editor::EditorPanelRegistration, Panel_##TPanel, { pID, order }, category, &::sw::editor::createEditorPanel<TPanel> )

namespace sw::editor
{
    /** @brief 창 열기 명령의 동작입니다(`SW_EDITOR_PANEL_OPEN_COMMAND`). 모델을 바꾸지 않고 창만 연다. */
    template <typename TPanel>
    void openEditorPanelCommand()
    {
        EditorPanelRegistrySubsystem* pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
        if ( pPanels != nullptr )
            (void)pPanels->setPanelOpen<TPanel>( true );
    }
} // namespace sw::editor

/**
 * @brief 창 @p TPanel 을 여는 명령(`window.*`)을 등록합니다. 모델을 바꾸지 않으므로 패널 등록(`SW_EDITOR_PANEL`) 옆 View 에 둔다.
 * @code SW_EDITOR_PANEL_OPEN_COMMAND( AudioMixerOpen, "window.audioMixer", AudioMixerPanel ); @endcode
 */
#define SW_EDITOR_PANEL_OPEN_COMMAND( name, pID, TPanel )                                                                                  \
    SW_EDITOR_REGISTER( ::sw::editor::EditorCommandRegistration, Command_##name, { pID, 0 },                                               \
                        ::sw::editor::EditorCommandSubsystem::toAction<&::sw::editor::openEditorPanelCommand<TPanel>>(), nullptr, nullptr, \
                        ::sw::editor::EditorCommandEdit::NoScene, nullptr )
