/**
 * @file EditorPanel.h
 * @brief 도킹할 수 있는 에디터 패널의 인터페이스입니다. 셸 크롬은 draw() 가, 내용은 drawContent() 가 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/IClock.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <type_traits>
#include <utility>

namespace sw
{
    class CommandStack;
    class FrameTimeBudget;
} // namespace sw

namespace sw::editor
{
    class EditorAssetType; // `getDocumentType` 의 반환형에만 쓴다. 부르는 쪽이 EditorAssetType.h 를 include 한다
    class EditorDocumentPanelBase;
    // 창 틀 값의 정의는 View 헤더(EditorChrome.h)에 있다. 나눈 패널의 Model 반쪽이 이 헤더를 거쳐 View 를 받지 않게 앞 선언만 둔다(언리얼 SDockTab 인자 · 유니티 EditorStyles 자리).
    enum class EditorPanelFlags : uint8;

    /**
     * @brief 기본 도킹 배치(`EditorDockLayout::applyDefaultDockLayout`)에서 패널이 붙는 영역입니다. 패널이 스스로 밝힙니다.
     * @details Godot 의 도크 기본 슬롯, 언리얼 탭 스포너의 기본 레이아웃과 같다. 배치가 패널 제목을 문자열로 따로 적어 두면
     *          제목이 바뀐 패널이 말없이 떠 있는 창이 된다(프리팹 오버라이드 도구가 큰 창으로 씬 뷰를 덮었다). 그래서 배치는 등록된 패널의 제목만 쓴다.
     */
    ENUM()
    enum class EditorDockSlot : uint8
    {
        Floating = 0, ///< 도킹하지 않고 떠 있는 창으로 연다
        Left,
        Right,
        Center,
        CenterFront, ///< 가운데 영역의 앞 탭(Scene). 한 패널만 쓴다
        Bottom,
        BottomFront, ///< 아래 영역의 앞 탭(Output Log). 한 패널만 쓴다 - 정하지 않으면 직전에 포커스를 받은 탭이 남아 배치 초기화가 새 프로세스와 달랐다
    };

    /**
     * @struct EditorTextExtent
     * @brief 글자 너비(숫자 "0" 의 폭)의 배수와 글자 줄 높이(`GetTextLineHeightWithSpacing`)의 배수로 적은 창 크기입니다.
     * @details 픽셀 값으로는 만들 수 없다(생성자가 `ofText` 뿐이다). 픽셀 리터럴로 정한 창은 글꼴 크기 · UI 배율이 바뀌면 내용과 어긋나고
     *          창 높이와도 무관해서 낮은 창에서 본문이 한두 줄만 남았다. 픽셀로 바꾸는 곳은 `EditorChrome::resolveTextExtent` 하나이고,
     *          거기서 주 뷰포트 작업 영역의 일정 비율로 자른다. 칸 또는 줄이 0 이하이면 그 축은 정하지 않는다(내용 크기를 따른다).
     */
    struct SW_EDITOR_API EditorTextExtent
    {
        /** @brief 글자 칸 수 @p columns 와 줄 수 @p lines 로 크기를 적습니다. */
        [[nodiscard]] static constexpr EditorTextExtent ofText( float32 columns, float32 lines ) { return EditorTextExtent{ columns, lines }; }

        float32 _columns;
        float32 _lines;

    private:
        constexpr EditorTextExtent( float32 columns, float32 lines )
            : _columns{ columns }
            , _lines{ lines }
        {
        }
    };

    /** @brief 패널을 만든 직후의 열림 상태입니다. 필요할 때 여는 도구는 `Closed` 입니다. */
    ENUM()
    enum class EditorPanelOpenState : uint8
    {
        Open,
        Closed,
    };

    /**
     * @class EditorPanel
     * @brief 도킹 가능한 ImGui 패널입니다. 파생 클래스는 drawContent() 만 구현합니다.
     */
    class SW_EDITOR_API EditorPanel
    {
    public:
        /**
         * @brief ViewModel 이 "건너뛰기 세대"(`uint64 getGatherGeneration() const`)를 내는지입니다 — 내는 ViewModel 은 세대가 같은 프레임에 `gather` 를 건너뛴다(`EditorPanel::gatherViewState`).
         * @details 즉시 모드는 바뀜 알림이 없어 매 프레임 값을 다시 모은다. 유니티 `SerializedObject.UpdateIfRequiredOrScript` · 언리얼 디테일 뷰의 구조 바뀜 재구성처럼, 모델이 세대를 내면
         *          같은 세대에서 지난 프레임의 ViewState 를 그대로 그린다. 세대는 모델(스냅숏 · 스택)이 정하고, 스크롤 · 클립처럼 View 가 매 프레임 넘기는 입력이 있는 `gather` 는 내지 않는다.
         */
        template <typename TViewModel, typename = void>
        struct HasGatherGeneration : std::false_type
        {
        };
        template <typename TViewModel>
        struct HasGatherGeneration<TViewModel, std::void_t<decltype( std::declval<const TViewModel&>().getGatherGeneration() )>> : std::true_type
        {
        };

        // ------------------------------------------------------------------------------
        // 1) 수명 주기. GPU 리소스를 쓰는 파생 클래스는 shutdown 을 재정의한다
        // ------------------------------------------------------------------------------
        /** @brief 파생 패널이 리소스를 해제할 수 있도록 소멸을 가상으로 둡니다. */
        virtual ~EditorPanel()                       = default;
        EditorPanel( const EditorPanel& )            = delete;
        EditorPanel& operator=( const EditorPanel& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) EditorPanel: 이름, 크롬, 내용
        //    shutdown 은 GPU 리소스가 있는 패널만 재정의한다(렌더 전 패널 훅은 두지 않는다 — 재정의가 없는데 매 프레임 가상 호출로 돌았다)
        //    처음 열림 · 처음 크기는 생성자 인자가 정한다(필요할 때 여는 도구는 `EditorPanelOpenState::Closed`)
        // ------------------------------------------------------------------------------
        /** @brief 등록 줄(`SW_EDITOR_PANEL`)의 이름입니다. 창 ID 이고 언어와 무관하다. 등록 없이 만든 패널(테스트)은 빈 글이다. */
        const utf8* getPanelTitle() const { return _pPanelTitle; }
        /** @brief 이름을 겁니다. 패널을 만드는 `EditorPanelRegistration::createPanel` 이 한 번 부른다. @p pTitle 은 리터럴이어야 한다. */
        void setPanelTitle( const utf8* pTitle ) { _pPanelTitle = pTitle; }
        /**
         * @brief 패널 크롬을 열고 drawContent() 를 호출합니다.
         * @param pRefreshBudget 조용한 프레임(`EditorPanelIdleCounter::canKeepContent`)에만 받는 이 패널의 창 예산입니다(`EditorRefreshBudget::refillOnce`). 다 찼으면 급하지 않은 패널(`canDeferRefresh`)은
         *        지난 그림을 그대로 낸다. nullptr 이면 이번 프레임은 반드시 다시 그린다.
         */
        void draw( FrameTimeBudget* pRefreshBudget );
        /** @brief 패널을 종료할 때 리소스를 정리합니다. */
        virtual void shutdown() {}
        /** @brief 기본 배치에서 붙을 영역입니다. 기본은 떠 있는 창입니다. */
        virtual EditorDockSlot getDefaultDockSlot() const { return EditorDockSlot::Floating; }
        /**
         * @brief 이 패널이 여는 문서의 애셋 종류입니다. 문서 패널이 아니면 알 수 없음(빈 값)입니다.
         * @details 경로와 애셋 종류로 여는 요청(`EditorPanelRequestSubsystem::requestOpenDocumentPanel`)이 이것으로 패널을 찾는다. 패널 이름으로 찾지 않는다.
         */
        virtual EditorAssetType getDocumentType() const;
        /** @brief 마지막 draw 에서 이 패널 창에 포커스가 있었으면 true 입니다. */
        bool isWindowFocused() const { return _bWindowFocused; }
        /** @brief 이 패널 창의 ImGui 창 id 입니다(그린 적이 없으면 0). Ctrl+Z 가 처리하는 순간의 포커스 창과 맞춘다(`IEditorPanelSubsystem::collectPanelCommandStacks`). */
        uint32 getWindowID() const { return _windowID; }
        /** @brief 마지막 draw 에서 내용 영역에 글자 줄(`GetTextLineHeightWithSpacing`)이 몇 줄 들어갔는지입니다. 기본 배치의 크기 점검(감시 값 `Editor.PanelContentLines`)이 읽습니다. */
        float32 getContentLineCount() const { return _contentLineCount; }
        /** @brief 마지막 draw 에서 내용 영역에 숫자 "0" 이 몇 칸 들어갔는지입니다(감시 값 `Editor.PanelContentColumns`). */
        float32 getContentColumnCount() const { return _contentColumnCount; }
        /** @brief 내용을 한 번이라도 그렸으면 true 입니다. 접히거나 가려진 채면 false 라서 `getContentLineCount` 가 낡은 값을 낼 일이 없습니다. */
        bool hasDrawnContent() const { return _bContentDrawn; }

        // ------------------------------------------------------------------------------
        // 3) 문서. 문서를 가진 패널만 `EditorDocumentPanelBase` 을 상속한다 — 미저장 비트 · 저장 · 되돌리기 · 닫기 확인이 거기에만 있다
        // ------------------------------------------------------------------------------
        /** @brief 문서 패널이면 그 문서 쪽(`EditorDocumentPanelBase`), 아니면 nullptr 입니다. 패널 관리자가 저장 · 종료 확인에 이것만 쓴다. */
        virtual EditorDocumentPanelBase*       asDocumentPanel() { return nullptr; }
        virtual const EditorDocumentPanelBase* asDocumentPanel() const { return nullptr; }
        /** @brief 저장되지 않은 편집이 있으면 true 입니다(문서 없는 패널은 늘 false). */
        bool hasUnsavedDocument() const;
        /**
         * @brief 이 창에 포커스가 오면 Ctrl+Z 가 갈 스택입니다. nullptr 이면 메인 스택이다(씬 뷰 · 계층 · 인스펙터 …). 문서 패널은 자기 문서의 스택을 답한다(감사 E-3).
         * @details 패널 관리자가 그린 뒤 한 곳(`EditorPanelCollectionSubsystem::updateFocusedCommandStack`)에서 포커스 창의 답을 건다 — 패널마다 걸고 풀지 않는다.
         */
        virtual CommandStack* findPanelCommandStack() { return nullptr; }
        /** @brief 이 창에 포커스가 와도 Ctrl+Z 의 스택을 바꾸지 않으면 true 입니다. 지금 겨눈 스택을 보여 주는 창(History)만 true — 누르는 순간 메인으로 돌아가면 문서 기록을 볼 수 없다. */
        virtual bool shouldKeepFocusedCommandStack() const { return false; }

        // ------------------------------------------------------------------------------
        // 4) 열림 상태. ImGui Begin 의 p_open
        //    닫는 경로는 `requestClose` 하나다. X, 패널 메뉴 토글, 프리팹 창의 Close 단추, 레이아웃 불러오기, 최대화가 모두 이것을 거친다.
        //    미저장 편집이 있으면 닫지 않고 Save / Don't Save / Cancel 확인을 기다린다. 경로마다 확인을 직접 부르게 두면 새 경로가 확인을 빼먹는다.
        // ------------------------------------------------------------------------------
        /** @brief 패널이 열려 있으면 true 입니다. 닫기 확인을 기다리는 동안에도 true 입니다. */
        bool isOpen() const { return _bOpen == SW_TRUE; }
        /**
         * @brief true 면 엽니다. false 면 `requestClose` 를 부릅니다. 미저장 편집이 있으면 바로 닫히지 않으므로 부른 뒤에도 `isOpen()` 이 true 일 수 있습니다.
         * @details 확인 없이 닫는 입구는 없다. 편집을 버리고 닫으려면 문서 쪽 `applyCloseChoice( EditorUnsavedChoice::Discard )` 로 명시한다.
         */
        void setOpen( bool bOpen )
        {
            if ( bOpen )
                _bOpen = SW_TRUE;
            else
                requestClose();
        }

        /** @brief 다음 `draw()` 의 `gather` 시간을 잴지 정합니다(패널 매니저 — `-gv_editorPanelTimes` · 감시 값 `Editor.PanelGatherUs`). */
        void setGatherTimed( bool bTimed ) { _bGatherTimed = bTimed ? SW_TRUE : SW_FALSE; }
        /** @brief 지난 `setGatherTimed` 뒤 `gatherViewState` 로 잰 시간(ns)을 꺼내고 0 으로 돌립니다. `gatherViewState` 를 쓰지 않는 패널은 0 이다(그리기에 들어 있다). */
        uint64 takeGatherNanoseconds()
        {
            const uint64 nanoseconds = _gatherNanoseconds;
            _gatherNanoseconds       = 0;
            return nanoseconds;
        }
        /** @brief 세대가 같아 건너뛴 `gather` 의 누적 수입니다(감시 값 `Editor.GatherSkipCount`). */
        uint64 getSkippedGatherCount() const { return _skippedGatherCount; }

    protected:
        /**
         * @brief ViewModel 의 `gather` 를 부르는 한 입구입니다(`drawContent` 맨 위 한 번 — `docs/agents/EditorUI.md` MVVM).
         * @details 패널 매니저가 켰으면 시간을 잰다(그리기와 모으기를 나눠 본다). ViewModel 이 건너뛰기 세대(`HasGatherGeneration`)를 내고 지난 모으기와 같으면 부르지 않는다 —
         *          지난 프레임의 ViewState 가 그대로 맞다. 한 패널이 세대 있는 ViewModel 을 둘 이상 모으면 세대 칸을 함께 쓰니 하나만 이 길로 건너뛴다.
         */
        template <typename TViewModel, typename... TArgs>
        void gatherViewState( TViewModel& viewModel, TArgs&&... args )
        {
            if constexpr ( HasGatherGeneration<TViewModel>::value )
            {
                const uint64 generation = viewModel.getGatherGeneration();
                if ( _bGatherGenerationValid == SW_TRUE && generation == _lastGatherGeneration )
                {
                    ++_skippedGatherCount;
                    return;
                }
                _lastGatherGeneration   = generation;
                _bGatherGenerationValid = SW_TRUE;
            }
            if ( _bGatherTimed == SW_FALSE )
            {
                viewModel.gather( std::forward<TArgs>( args )... );
                return;
            }
            const MonotonicNanoseconds start = ClockReference::realTime().now();
            viewModel.gather( std::forward<TArgs>( args )... );
            _gatherNanoseconds += static_cast<uint64>( ( ClockReference::realTime().now() - start ).toNanoseconds() );
        }

        /**
         * @brief 떠 있는 창으로 처음 열 때의 기본 크기입니다. 크기를 정하지 않은 도구 창이 내용 크기로 열리면 표의 높이나 값 입력란의 폭이 0 에 가까워진다.
         * @details 도킹된 창에는 적용되지 않는다. 다른 크기는 패널이 생성자에 넘긴다(언리얼 `SDockTab` 의 초기 크기 · 유니티 `EditorWindow.position` 자리).
         */
        static constexpr EditorTextExtent kDefaultSize = EditorTextExtent::ofText( 85.0f, 22.0f );

        /** @brief 에디터 패널을 만듭니다. 기본은 열린 채, 크기를 정하지 않은 기본 창 크기입니다. */
        explicit EditorPanel( EditorPanelOpenState openState = EditorPanelOpenState::Open, EditorTextExtent initialSize = kDefaultSize )
            : _pPanelTitle{ "" }
            , _initialSize{ initialSize }
            , _bOpen{ openState == EditorPanelOpenState::Open ? SW_TRUE : SW_FALSE }
            , _bWindowFocused{ SW_FALSE }
            , _bContentDrawn{ SW_FALSE }
            , _bOpenedNotified{ SW_FALSE }
            , _bDrawing{ SW_FALSE }
            , _bClosedWhileDrawing{ SW_FALSE }
            , _bGatherTimed{ SW_FALSE }
            , _bGatherGenerationValid{ SW_FALSE }
            , _contentLineCount{ 0.0f }
            , _gatherNanoseconds{ 0 }
            , _lastGatherGeneration{ 0 }
            , _skippedGatherCount{ 0 }
            , _contentColumnCount{ 0.0f }
            , _windowID{ 0 }
        {
        }

        /** @brief 패널 본문을 그립니다. Begin 과 End 는 draw() 가 처리합니다. */
        virtual void drawContent() = 0;
        /**
         * @brief 조용한 동안 `drawContent` 를 매 프레임 부르지 않고 창(`EditorRefreshBudget`, 초당 10 번)마다 한 번만 불러도 되면 true 입니다.
         * @details 값을 보여 주기만 하는 패널이 켠다. `drawContent` 에서 프레임마다 할 일(뷰 요청 · 표본 모으기 · 플레이 전이 반응)이 있는 패널은 켜지 않는다.
         */
        virtual bool canDeferRefresh() const { return false; }
        /**
         * @brief 패널 전체가 빈 상태일 때의 안내입니다 — 이 패널의 아이콘(등록 줄 `SW_EDITOR_PANEL`)을 크게 두고 그 아래에 왜 비었고 다음에 무엇을 할지 한 문장(@p pText)을 놓는다.
         * @details 남은 영역이 좁으면 글만 그린다(`EditorWidgets::drawEmptyState`). 목록 · 절 안의 한 줄 안내는 `EditorWidgets::drawEmptyHint` 를 그대로 쓰고,
         *          다음 할 일 단추가 있는 빈 상태는 `EditorWidgets::drawEmptyState` 에 아이콘을 직접 넘긴다.
         */
        void drawEmptyState( const utf8* pText ) const;
        /** @brief 패널이 접히거나 탭이 숨겨졌을 때 호출합니다. */
        virtual void onPanelCollapsed() {}
        /**
         * @brief 패널이 열린 뒤 첫 `draw()` 에서 내용보다 먼저 한 번 부릅니다(처음부터 열린 패널은 첫 그리기, 닫혔다 다시 열리면 그 첫 그리기).
         * @details 무거운 준비(파일 스캔 · 색인 · 카탈로그 읽기)는 여기서 비동기 잡을 내기만 하고, View 는 결과가 오기 전에 뼈대(빈 목록 · "찾는 중")를 그린다 —
         *          첫 `drawContent` 에서 동기로 준비하면 패널이 처음 열리는 프레임이 그만큼 멈춘다. 여는 경로(메뉴 · 레이아웃 · `setOpen` · 기본 열림)가 여럿이라 훅은 `draw()` 한 곳이 부른다.
         *          언리얼 `SDockTab::OnTabActivated` · 유니티 `EditorWindow.OnEnable` 자리다.
         */
        virtual void onPanelOpened() {}
        /**
         * @brief 패널이 닫힌 순간 한 번 부릅니다. `requestClose` 와 문서의 `applyCloseChoice` 가 닫는 모든 경로에서 부릅니다.
         * @details 닫힌 패널은 `draw()` 가 돌지 않으므로, 창이 가지고 있던 전역 상태(초점 씬, Undo 스택)와 무거운 자원(미리보기 씬 · 렌더 타깃)은 여기서 해제해야 한다.
         *          그 패널의 `draw()` 안에서 닫히면(X, 창 안의 Close 단추) 그 `draw()` 가 끝난 뒤에 부른다 — 같은 그리기의 남은 내용이 해제한 자원을 보거나 다시 만들지 않게.
         */
        virtual void onPanelClosed() {}
        /**
         * @brief 다음 프레임을 곧 그리게 합니다(`EditorRenderViewSubsystem::requestAnimationFrame`) — 재생 · 애니메이션 중인 창이 에디터 유휴로 들지 않게 한다.
         * @details 패널 View 가 작업 공간 헤더(`EditorSubsystems.h` · `EditorRenderViewSubsystem`)를 보지 않게 기반이 창구를 둔다(`docs/agents/EditorUI.md` MVVM 계약). 에디터가 서 있을 때(그리기)만 부른다.
         */
        static void requestAnimationFrame();
        /**
         * @brief 내용 대신 "읽는 중" 한 줄을 그리고 다음 프레임을 청합니다(`EditorRenderViewSubsystem::requestPreparationFrame`). 준비 단계 하나를 한 프레임이 부른다.
         * @details 읽기 · 씬 만들기 · 첫 그리기를 한 프레임에 몰지 않는다. 자동화의 정지 판정은 이 프레임을 정지로 보지 않는다.
         */
        static void drawPreparingContent();
        /** @brief 지금 씬을 고쳐도 되면 true 입니다(플레이가 멈췄고 편집을 붙잡지 않았다 — `EditorPlaySessionSubsystem::StateSnapshot::allowsSceneEdits`). 프레임마다 묻는 UI 잠금용이다. View 가 플레이 세션 헤더를 보지 않게 여기를 지난다. */
        static bool allowsSceneEdits();

        /** @brief 열림 표시를 끄고 `onPanelClosed` 를 부릅니다. 패널을 닫는 유일한 위치입니다(문서 쪽 닫기 확인도 이것으로 닫는다). */
        void closeNow()
        {
            _bOpen           = SW_FALSE;
            _bOpenedNotified = SW_FALSE; // 다시 열면 첫 draw 가 `onPanelOpened` 를 다시 부른다
            if ( _bDrawing )
            {
                _bClosedWhileDrawing = SW_TRUE; // `draw()` 끝에서 부른다
                return;
            }
            onPanelClosed();
        }

    private:
        /**
         * @brief 패널을 닫으려 합니다. 깨끗하면(또는 `shouldAskBeforeClose` 가 false 면) 바로 닫고, 미저장 편집이 있으면 열어 둔 채 확인을 기다립니다.
         * @details 이미 닫힌 패널이면 아무 일도 하지 않는다. 그려지지 않는 패널이 확인 대기 상태로 남지 않게 하기 위해서다.
         */
        void requestClose();

        /**
         * @brief ImGui 가 X 로 내린 열림 표시를 닫기 요청으로 바꿉니다. `draw()` 가 창을 연 직후 부릅니다.
         * @details ImGui 는 X 를 누르면 그 프레임에 `p_open` 만 false 로 만든다. 그대로 두면 미저장 편집이 확인 없이 닫힌다.
         */
        void absorbCloseButton()
        {
            if ( _bOpen == SW_TRUE )
                return;
            _bOpen = SW_TRUE;
            requestClose();
        }

    private:
        const utf8*      _pPanelTitle; ///< 등록 줄의 이름
        EditorTextExtent _initialSize; ///< 떠 있는 창으로 처음 열 때의 크기(`draw` 가 `EditorChrome::setNextPanelSize` 로 넘긴다)
        uint8            _bOpen                  : 1;
        uint8            _bWindowFocused         : 1;
        uint8            _bContentDrawn          : 1; ///< 마지막 draw 에서 내용을 그렸다(접히거나 가려지지 않았다)
        uint8            _bOpenedNotified        : 1; ///< 이번 열림에 `onPanelOpened` 를 불렀다(`closeNow` 가 내린다)
        uint8            _bDrawing               : 1; ///< `draw()` 안이다 — 여기서 닫히면 `onPanelClosed` 를 그 끝으로 미룬다
        uint8            _bClosedWhileDrawing    : 1; ///< 이번 `draw()` 안에서 닫혔다
        uint8            _bGatherTimed           : 1; ///< 이번 `draw()` 의 `gatherViewState` 시간을 잰다(`setGatherTimed`)
        uint8            _bGatherGenerationValid : 1; ///< `_lastGatherGeneration` 이 한 번 이상 채워졌다
        float32          _contentLineCount;           ///< 마지막으로 그린 draw 의 내용 영역 높이 / 글자 줄 높이
        uint64           _gatherNanoseconds;          ///< `gatherViewState` 로 잰 시간(ns, `takeGatherNanoseconds` 가 비운다)
        uint64           _lastGatherGeneration;       ///< 지난 모으기의 건너뛰기 세대
        uint64           _skippedGatherCount;         ///< 세대가 같아 건너뛴 모으기 수
        float32          _contentColumnCount;         ///< 마지막으로 그린 draw 의 내용 영역 폭 / 숫자 "0" 너비
        uint32           _windowID;                   ///< 이 패널 창의 ImGui 창 id(`getWindowID`)
    };
} // namespace sw::editor
