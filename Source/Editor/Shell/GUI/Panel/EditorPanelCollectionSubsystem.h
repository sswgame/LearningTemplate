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

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Base/EditorRefreshBudget.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelIdleCounter.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class EditorDocumentAutosaveScheduler;
    class EditorPanelTitleCache;

    /** @brief 패널의 묶음입니다. `Core` 는 Panel 메뉴에 바로 놓이고 나머지는 열거자마다 하위 메뉴 하나다(차례는 선언 순서 — 언리얼 Window 메뉴의 작업 공간 묶음). */
    ENUM()
    enum class EditorPanelCategory : uint8
    {
        Core        ENUMERATOR( Hidden ) = 0, ///< 늘 쓰는 패널(계층 · 인스펙터 · 씬 · 게임 · 로그 · 프로파일러 · 콘텐츠). 배치를 되돌리면 다시 열린다
        Level       ENUMERATOR( DisplayName = "Level" ),
        Animation   ENUMERATOR( DisplayName = "Animation" ),
        Rendering   ENUMERATOR( DisplayName = "Rendering" ),
        Physics     ENUMERATOR( DisplayName = "Physics" ),
        Audio       ENUMERATOR( DisplayName = "Audio and Haptics" ),
        SpriteUI    ENUMERATOR( DisplayName = "2D and UI" ),
        Gameplay    ENUMERATOR( DisplayName = "Gameplay" ),
        Data        ENUMERATOR( DisplayName = "Data" ),
        Online      ENUMERATOR( DisplayName = "Online" ),
        Diagnostics ENUMERATOR( DisplayName = "Diagnostics" ),
        Session     ENUMERATOR( DisplayName = "Session" ),
        Config      ENUMERATOR( DisplayName = "Settings" ),
        Count,
    };

    /**
     * @struct EditorPanelRegistration
     * @brief 패널 한 종류의 등록 항목입니다. 패널의 .cpp 가 `SW_EDITOR_PANEL` 로 둡니다. 이름 · 툴팁 · 아이콘 · 묶음 · 차례의 정본이다.
     * @details `_pID` 는 `windows.json` 의 가시성 키이자 `-gv_editorOpenPanel` 의 값이고 창 열기 명령의 id 다. `_order` 는 Panel 메뉴와 그리기 순서다 —
     *          사이에 끼우려고 10 씩 띄우고, 확장 모듈의 패널은 1000 을 쓴다. 값이 같으면 id 사전순이라 겹쳐도 차례가 정해진다(유니티 `MenuItem` 의 priority 와 같다).
     */
    struct EditorPanelRegistration : EditorExtensionRegistration
    {
        SW_EDITOR_EXTENSION_TYPE( "panel" );

        const utf8*         _pTitle;   ///< 이름의 영어 원문 — 탭 · 메뉴의 이름이자 현지화 키이고, ImGui 창 ID("###이름")다
        const utf8*         _pTooltip; ///< 무엇을 하는 창인지 한 문장(영어 원문, 현지화 키)
        EditorCommandInfo   _info;     ///< 아이콘과 창 열기 명령의 배치
        EditorPanelCategory _category;
        unique_ptr<EditorPanel> ( *_pCreate )();

        /** @brief 패널을 만들고 등록 이름을 겁니다. 패널은 이 함수로만 만든다 — 이름 없는 창이 생기지 않는다. */
        [[nodiscard]] SW_EDITOR_API unique_ptr<EditorPanel> createPanel() const;

        // 등록 줄의 마지막 칸은 아이콘 하나거나, 창 열기 명령을 메뉴 · 키에도 놓는 패널이면 명령 배치 전체다.
        static constexpr EditorCommandInfo toCommandInfo( EditorIconName icon ) { return EditorCommandInfo( "Panel", icon ); }
        static constexpr EditorCommandInfo toCommandInfo( const EditorCommandInfo& info ) { return info; }
    };

    /**
     * @class EditorPanelCollectionSubsystem
     * @brief 에디터 패널 인스턴스를 한곳에서 등록하고 관리합니다. 에디터 범위가 소유합니다.
     * @details 아래 층이 보는 패널 진입점(`IEditorPanelSubsystem`)도 이것이 구현한다. 등록 줄이 그 인터페이스로도 드러낸다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorPanelCollectionSubsystem : public IEditorPanelSubsystem
    {
    public:
        /** @brief 등록된 에디터 패널 항목의 메타데이터입니다. */
        struct Entry
        {
            string                         _id;
            string                         _title;
            unique_ptr<EditorPanel>        _pInstance;
            const EditorPanelRegistration* _pRegistration{ nullptr }; ///< 이 인스턴스를 만든 등록 항목(패널은 등록 줄로만 만든다)
            EditorPanelCategory            _category{ EditorPanelCategory::Core };
            bool                           _bOpenByDefault{ false }; ///< 만든 직후의 가시성(`windows.json` 복원 전) — 기본 배치로 되돌릴 때 핵심 패널을 이 값으로 둔다
            uint64                         _drawNanosSum{ 0 };       ///< `-gv_editorPanelTimes` 가 모으는 그리기 시간의 합(ns)
            uint64                         _drawNanosMax{ 0 };       ///< 그중 가장 긴 한 프레임의 시간(ns)
            uint64                         _gatherNanosSum{ 0 };     ///< 같은 프레임들의 `gather` 시간 합(ns — 그리기 합에 들어 있다, `EditorPanel::gatherViewState`)
            uint64                         _lastDrawNanos{ 0 };      ///< 마지막으로 잰 프레임의 그리기 시간(ns, 모으기 포함 — 감시 값 `Editor.PanelDrawUs`)
            uint64                         _lastGatherNanos{ 0 };    ///< 마지막으로 잰 프레임의 모으기 시간(ns — 감시 값 `Editor.PanelGatherUs`)
            ProfileScopeID                 _profileScopeID{};        ///< 프로파일러 구간 `GT.Editor.panel.<id>`(처음 그릴 때 등록한다)
            EditorRefreshBudget            _refreshBudget{};         ///< 조용한 동안 내용을 다시 그리는 창 예산(`EditorPanel::draw`)
        };

        /** @brief 가장 최근에 그린 미리보기 창의 재생 막대 상태입니다 — 감시 값이 읽는다(창은 RTTI 없이 찾을 수 없다). */
        struct PreviewBarRecord
        {
            float32 _timeScale{ 1.0f };
            bool    _bFloorShown{ true };
            bool    _bAxesShown{ true };
            bool    _bSkyPrefab{ false };   ///< 하늘 프리팹(HDRI)을 골랐다
            bool    _bModelSphere{ false }; ///< 대상이 기본 도형(구)이다
        };

        REFLECT_BODY( DevReflect );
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

        const vector<Entry>& getPanels() const { return _listPanel; }
        /**
         * @brief 패널 클래스로 찾습니다. 없으면 nullptr 입니다.
         * @details id 는 그 클래스의 `kPanelID` 하나에서 온다 — 등록(`SW_EDITOR_PANEL( T, … )`)도 같은 상수를 읽어, 이름을 바꿔도 조회가 조용히 nullptr 이 되지 않는다.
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
        /** @brief 애셋 종류 @p type 의 문서를 여는 패널(`EditorPanel::getDocumentType`)입니다. 없으면 nullptr 입니다. */
        EditorPanel* findDocumentPanel( const EditorAssetType& type ) const;
        /** @brief 에셋 id @p assetPath 를 여는 패널입니다(`choosePanelForDocument`). 받는 패널이 없으면 nullptr 입니다. */
        EditorPanel* findPanelForDocument( string_view assetPath ) const;
        /** @brief id(또는 창 제목)로 열거나 닫습니다. 확장 모듈의 패널과 실행 중 id 용입니다 — 코드가 아는 패널은 `setPanelOpen<T>()` 를 씁니다. */
        bool setPanelOpen( string_view panelID, bool bOpen ) const;
        void clear();
        /** @brief `SW_EDITOR_PANEL` 로 등록된 패널을 순서대로 만들어 둡니다. 이전 목록은 버립니다. */
        void registerDefaultPanels();
        /**
         * @brief 등록 목록과 맞춥니다. 새 항목은 인스턴스를 만들고(지난번에 열려 있던 id 이면 열린 채로), 사라진 항목의 인스턴스는 종료합니다.
         * @details 세대(`EditorExtensionRegistrationList::getGeneration`)가 같으면 바로 반환한다. 에디터 프레임 앞과 등록이 빠진 그 자리에서 호출한다
         *          (`EditorModuleUnloadSubsystem::syncExtensionRegistrations` — 모듈을 내리기 전, 그 코드가 살아 있을 때다). 사라진 항목이 열려 있었으면 id 로 기억해 두었다가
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
        [[nodiscard]] bool tryGetWatchedPanelTimes( uint64& outDrawNanos, uint64& outGatherNanos, uint64& outSkippedGatherCount ) const;
        /** @brief 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)입니다(감시 값 `Editor.PanelsDrawUs`). */
        uint64 getLastPanelsDrawNanoseconds() const { return _lastPanelsDrawNanos; }
        /** @brief 마지막으로 등록 목록을 맞출 때 패널을 만드는 데 든 시간(ns)입니다 — 닫힌 패널까지 모두 만든다(감시 값 `Editor.PanelCreateMs`, 지연 생성의 판정 근거). */
        uint64 getLastPanelCreateNanoseconds() const { return _lastPanelCreateNanos; }
        void   shutdownAllPanels();
        /** @brief 창 이름 표의 캐시입니다(`EditorPanelTitles` 가 읽는다). */
        EditorPanelTitleCache& getTitleCache() const { return *_pTitleCache; }
        /** @brief 문서 패널 자동 저장의 주기입니다. */
        EditorDocumentAutosaveScheduler& getDocumentAutosave() const { return *_pDocumentAutosave; }
        const PreviewBarRecord&          getPreviewBarRecord() const { return _previewBarRecord; }
        void                             setPreviewBarRecord( const PreviewBarRecord& record ) { _previewBarRecord = record; }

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

        /** @brief 등록 줄(`SW_EDITOR_PANEL`)이 함께 올리는 창 열기 명령입니다 — 팔레트 · 단축키 창 · 콘솔(`editor <패널 id>`)에 나온다. id 는 패널 id, 이름 · 툴팁은 패널의 것이다. */
        template <typename TPanel>
        [[nodiscard]] static constexpr EditorCommandRegistration makeOpenCommand( const utf8* pTitle, const utf8* pTooltip, const EditorCommandInfo& info )
        {
            return EditorCommandRegistration{
                { TPanel::kPanelID, 0 },
                pTitle,
                pTooltip,
                info,
                EditorCommandSubsystem::toAction<&EditorPanelCollectionSubsystem::runOpenCommand<TPanel>>(),
                nullptr,
                nullptr,
                EditorCommandEdit::NoScene,
                nullptr
            };
        }

    private:
        /** @brief 창 열기 명령의 동작입니다. 이미 열려 가려진 창이면 앞으로 가져온다(언리얼 `TryInvokeTab`). */
        template <typename TPanel>
        static void runOpenCommand()
        {
            openAndFocusPanel( TPanel::kPanelID );
        }
        static void openAndFocusPanel( const utf8* pPanelID );

        /**
         * @brief @p listPanel 가운데 @p assetPath 를 열 패널을 고릅니다. 포커스된 창이 받으면 그 창, 아니면 전용 창, 이미 열린 창, 받는 넓이가 좁은 창(`EditorDocumentScope`) 차례입니다.
         * @details Data 종류 하나를 여러 패널이 나눠 받아(전용 카탈로그 창 · 카탈로그 편집기 · 데이터 테이블) 종류만으로는 고를 수 없다. 언리얼은 에셋 클래스마다 편집기가 하나라 이 차례가 없다.
         *          포커스가 먼저인 까닭은 데이터 테이블에서 카탈로그 파일을 고르는 사람이 표로 보기를 원한 것이기 때문이다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static EditorPanel* choosePanelForDocument( const vector<EditorPanel*>& listPanel, string_view assetPath );

    private:
        /** @brief 아직 등록 목록과 맞춘 적이 없다는 표시값입니다. */
        static constexpr uint32 kNotSynced = constant::InvalidIndex::kUint32;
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
        vector<Entry>                               _listPanel;
        vector<string>                              _listRememberedOpenID; ///< 지운 패널 중 열려 있던 id. 다시 등록되면 연다
        unique_ptr<EditorPanelTitleCache>           _pTitleCache;
        unique_ptr<EditorDocumentAutosaveScheduler> _pDocumentAutosave;
        PreviewBarRecord                            _previewBarRecord{};
        EditorPanelIdleCounter                      _idleCounter{};             ///< 화면이 조용한지 — 급하지 않은 패널이 지난 그림을 내도 되는 프레임을 정한다
        uint32                                      _syncedGeneration;          ///< 마지막으로 맞춘 등록 세대. 맞춘 적이 없으면 kNotSynced 이다
        uint32                                      _panelTimeFrameCount;       ///< 패널 시간을 모은 프레임 수
        uint64                                      _lastPanelsDrawNanos{ 0 };  ///< 마지막으로 잰 프레임의 열린 패널 전체 그리기 시간(ns)
        uint64                                      _lastPanelCreateNanos{ 0 }; ///< 마지막 등록 맞추기에서 패널을 만든 시간(ns)
        uint8                                       _bPanelTimesReported : 1;   ///< 한 번 기록했으면 더 모으지 않는다
    };

    /**
     * @brief 패널 종류를 그 패널의 .cpp 에서 등록합니다. 탭 · Panel 메뉴 · 창 열기 명령(팔레트 · 단축키 창)이 모두 이 줄에서 나온다. 패널을 더할 때 고치는 곳은 이 줄 하나다.
     * @param TPanel   기본 생성자와 `kPanelID`(가시성 키 · 조회 · 명령 id)가 있는 `EditorPanel` 구현입니다.
     * @param pTitle   이름의 영어 원문입니다(문자열 리터럴 — 비면 컴파일되지 않는다). 현지화 키이고 수집기(`TextGatherer`)가 이 자리에서 모은다.
     * @param pTooltip 무엇을 하는 창인지 한 문장으로 적은 영어 원문입니다(문자열 리터럴 — 비면 컴파일되지 않는다).
     * @param category Panel 메뉴의 묶음입니다.
     * @param order    그리기 · 메뉴 차례입니다(`EditorPanelRegistration`).
     * @param info     아이콘(`SW_EDITOR_ICON_NAME`)이거나, 창 열기 명령을 메인 메뉴 · 기본 키에도 놓으면 `EditorCommandInfo` 전체입니다.
     * @code
     * SW_EDITOR_PANEL( AudioMixerPanel, "Audio Mixer", "Shows the bus meters and edits mute, solo and volume", EditorPanelCategory::Audio, 540, SW_EDITOR_ICON_NAME( "Faders" ) );
     * @endcode
     */
#define SW_EDITOR_PANEL( TPanel, pTitle, pTooltip, category, order, info )                                                                                                \
    static_assert( sizeof( "" pTitle "" ) > 1 && sizeof( "" pTooltip "" ) > 1, "editor panel " #TPanel ": the title and the tooltip must be non-empty string literals" ); \
    SW_EDITOR_REGISTER( EditorPanelRegistration, TPanel, { TPanel::kPanelID, order }, pTitle, pTooltip, ::sw::editor::EditorPanelRegistration::toCommandInfo( info ),     \
                        category, &::sw::editor::EditorExtensionRegistration::makeExtension<TPanel> );                                                                    \
    SW_EDITOR_REGISTER( EditorCommandRegistration, TPanel,                                                                                                                \
                        ::sw::editor::EditorPanelCollectionSubsystem::makeOpenCommand<TPanel>( pTitle, pTooltip, ::sw::editor::EditorPanelRegistration::toCommandInfo( info ) ) )
} // namespace sw::editor
