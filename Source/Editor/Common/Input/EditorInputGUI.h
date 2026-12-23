/**
 * @file EditorInputGUI.h
 * @brief 입력 맵에 없는 에디터 입력을 ImGui 로 옮기는 유일한 곳입니다 — 맥락 메뉴, 끌어 놓기, 항목 클릭 · 포인터 상태, 비맥락 팝업 열기.
 * @details 키 · 단축키는 엔진 입력 맵(`EditorInputActionSubsystem`)이 판정한다. 여기는 그 맵이 모르는 것(어느 항목 위에서 눌렀나, 무엇을 끄나, 캔버스 도구의 포인터)만 맡는다.
 *          패널 층(Panels · AssetTypeActions · Viewport)는 ImGui 입력 함수를 직접 부르지 않고 이 파일만 쓴다(린트 `code-patterns`(imgui_calls), `docs/agents/EditorUI.md` 입력 절).
 *          클릭 · 끌기 · 더블클릭의 문턱은 입력 맵의 값 하나다 — `EditorInputActionSubsystem::processFrame` 이 ImGui 에 같은 값을 넣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/Commands/EditorCommandTarget.h"
#include "Editor/Common/Input/Model/EditorShortcutMap.h" // EditorMouseButton · EditorPointerState(ImGui 없는 값이라 Model 이 든다)
#include "Editor/Common/Workspace/Selection/EditorDragPayload.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 글 칸 · 목록의 편집 키입니다(`EditorInputGUI::wasEditKeyPressed`). 취소(Escape)는 `wasCancelPressed` 하나가 본다. */
    enum class EditorEditKey : uint8
    {
        Up,
        Down,
        Enter, ///< Enter 와 키패드 Enter
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorContextMenuSubject
     * @brief 맥락 메뉴를 열 자리 하나입니다. 패널이 매 프레임 채워 `drawContextMenu` 에 넘깁니다.
     */
    struct EditorContextMenuSubject
    {
        const utf8*              _pPopupID{ nullptr };                   ///< 팝업 id(패널 안에서 유일). 같은 자리를 매 프레임 같은 id 로 부른다
        EditorCommandTargetKind  _kind{ EditorCommandTargetKind::None }; ///< 메뉴 종류 = 대상 종류(R5)
        uint64                   _hoveredID{ 0 };                        ///< 누른 항목 id. 0 이면 빈 곳 메뉴다(창 위, 항목 밖)
        const vector<uint64>*    _pListSelectedID{ nullptr };            ///< 지금 선택(같은 종류의 id, 빌림). 없으면 nullptr. 패널이 프레임마다 부르므로 선택을 복사해 담지 않는다
        Delegate<void( uint64 )> _selectOnly{};                          ///< 선택 밖 항목에서 열 때 그 항목만 고른다(R2). 빈 곳 메뉴는 부르지 않는다
        float3                   _worldPosition{};                       ///< 뷰포트: 누른 레이가 바닥 평면과 만난 점
        bool                     _bHasWorldPosition{ false };
        /** @brief 자리 판정을 부른 쪽이 한다(뷰포트처럼 항목이 아닌 캔버스 — 비행과 메뉴를 그쪽이 가른다). true 면 `_bOpenRequested` 만 본다. */
        bool _bCallerDecidesOpen{ false };
        bool _bOpenRequested{ false }; ///< `_bCallerDecidesOpen` 일 때 이번 프레임에 연다
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 놓을 자리가 true 를 돌려주는 때입니다(`EditorInputGUI::acceptDrop`). */
    enum class EditorDropPhase : uint8
    {
        Delivered = 0, ///< 놓은 프레임에만 true 다. 기본 강조 사각형을 그린다
        Hover,         ///< 받을 페이로드가 위에 있는 동안 true 다(놓기 전 포함). 위치 표시 · 고스트는 부르는 쪽이 그리고, 놓였는지는 `EditorDropResult::_bDelivered` 로 본다
    };

    /**
     * @struct EditorDropTargetDesc
     * @brief 놓을 자리 하나입니다. 받을 종류, 확장자 거르개, 단계, 자리(직전 항목이나 화면 사각형)를 칸으로 받는다.
     * @details 언리얼 `SDropTarget` 은 위젯마다 OnAllowDrop · OnDropped 대리자를 받는다. 여기는 즉시 모드라 같은 판정을 칸 값으로 넘기고 입구는 `acceptDrop` 하나다.
     */
    struct EditorDropTargetDesc
    {
        EditorPayloadKindSet _acceptedKinds{};
        /** @brief 에셋 확장자 거르개(쉼표 · 공백으로 나눈 목록, `".png,.jpg"`)입니다. 맞지 않는 에셋에는 놓을 자리를 열지 않는다(R11). nullptr 이나 빈 글이면 모두 받는다. */
        const utf8*     _pAssetExtensions{ nullptr };
        EditorDropPhase _phase{ EditorDropPhase::Delivered };
        /** @brief nullptr 이면 직전 항목이 놓을 자리다. 아니면 `_rectMin` ~ `_rectMax` 화면 사각형이 자리이고 이 글은 창 안에서 그 자리를 가리는 이름이다(위에 오버레이가 그려지는 캔버스). */
        const utf8* _pRectID{ nullptr };
        float2      _rectMin{};
        float2      _rectMax{};
    };

    /** @brief 끌기 원본이 항목 id 를 갖는지입니다(ImGui `SourceAllowNullID`). id 없는 항목(트리 줄 · 선택 가능 줄 일부)은 `AllowNull` 로 연다. */
    enum class EditorDragItemID : uint8
    {
        Required,
        AllowNull,
    };

    /**
     * @struct EditorDragSourceDesc
     * @brief 끌기 원본 하나입니다. 실을 페이로드, 미리보기 글, 항목 id 정책을 칸으로 받는다(놓을 자리 `EditorDropTargetDesc` 와 같은 꼴).
     * @details 언리얼 `FDragDropOperation` + `OnDragDetected`, 유니티 `DragAndDrop.StartDrag` 자리다. 종류마다 입구를 따로 두지 않고 입구는 `beginDragSource` 하나다.
     */
    struct SW_EDITOR_API EditorDragSourceDesc
    {
        /** @brief 에셋 끌기 원본입니다. 페이로드는 `{Asset, 에셋 id 의 id}` 이고 미리보기 글은 경로다. 빈 경로면 끌기가 시작되지 않는다. */
        [[nodiscard]] static EditorDragSourceDesc ofAsset( const utf8* pAssetPath, EditorDragItemID itemID = EditorDragItemID::Required );

        EditorDragPayload _payload{};
        const utf8*       _pPreviewLabel{ nullptr }; ///< 끄는 동안 그리는 글입니다. nullptr 이면 그리지 않는다
        EditorDragItemID  _itemID{ EditorDragItemID::Required };
        bool              _bEnabled{ true }; ///< false 면 `beginDragSource` 가 아무것도 하지 않는다(`ofAsset` 의 빈 경로)
    };

    /** @brief `EditorInputGUI::acceptDrop` 이 받은 것입니다. */
    struct EditorDropResult
    {
        EditorDragPayload _payload{};
        string            _name{};              ///< 이름이 있는 종류(에셋 id · 위젯 타입 이름)의 이름. 오브젝트는 비어 있다
        bool              _bDelivered{ false }; ///< 이번 프레임에 놓였다(`Delivered` 단계에서는 늘 true)
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorPopupScope
     * @brief `EditorInputGUI::beginPopup` · `beginModal` · `beginTooltip` · 맥락 메뉴 입구가 돌려주는 팝업 범위입니다. 열렸을 때만 범위 끝에서 `EndPopup`(툴팁은 `EndTooltip`) 합니다.
     *        끌어 놓기 어댑터 안의 원본 · 놓을 자리(`EndDragDropSource` · `EndDragDropTarget`)도 같은 범위로 닫는다.
     * @details ImGui 는 `BeginPopup*` · `BeginTooltip` 이 true 일 때만 짝을 부르게 한다. 부르는 쪽이 짝을 손으로 맞추면 일찍 돌아가는 길에서 짝을 빠뜨린다.
     *          쓰는 꼴은 `EditorMenuScope` 와 같다: `if ( const EditorPopupScope popup = EditorInputGUI::beginPopup( pID ) )`. 열림은 이름 붙은 변수로만 읽는다.
     */
    class SW_EDITOR_API EditorPopupScope
    {
    public:
        EditorPopupScope( const EditorPopupScope& )            = delete;
        EditorPopupScope& operator=( const EditorPopupScope& ) = delete;
        ~EditorPopupScope();

        [[nodiscard]] bool isOpen() const& { return _bOpen != 0; }
        bool               isOpen() const&& = delete;
        explicit           operator bool() const& { return _bOpen != 0; }
        explicit           operator bool() const&& = delete;

    private:
        friend struct EditorInputGUI;
        ENUM()
        enum class Kind : uint8
        {
            Popup = 0,  ///< `EndPopup`
            Tooltip,    ///< `EndTooltip`
            DragSource, ///< `EndDragDropSource`
            DragTarget  ///< `EndDragDropTarget`
        };
        EditorPopupScope( bool bOpen, Kind kind )
            : _kind( kind )
            , _bOpen( bOpen ? SW_TRUE : SW_FALSE )
        {
        }

    private:
        Kind  _kind;
        uint8 _bOpen : 1;
    };

    /**
     * @class EditorDeferredPopup
     * @brief 다음 그리기에서 팝업을 열라는 요청 하나입니다. 맥락 메뉴 · 표 · 끌어 놓기 대상 안에서는 ID 범위가 달라 창 단위 팝업을 바로 열 수 없어,
     *        요청만 남기고 팝업을 그리는 자리에서 `openIfRequested` 로 연다.
     */
    class SW_EDITOR_API EditorDeferredPopup
    {
    public:
        /** @brief 다음 `openIfRequested` 에서 열도록 남깁니다. */
        void request() { _bRequested = true; }
        /** @brief 요청이 있으면 팝업 @p pPopupID 를 열고 요청을 지웁니다. 이번에 열었으면 true 입니다(여는 프레임에만 놓을 자리를 정하는 창이 쓴다). */
        bool openIfRequested( const utf8* pPopupID );

    private:
        bool _bRequested = false;
    };

    /**
     * @struct EditorInputGUI
     * @brief 맥락 메뉴 · 끌어 놓기 · 포인터 어댑터입니다. ImGui 프레임 안에서 부릅니다.
     */
    struct SW_EDITOR_API EditorInputGUI
    {
        /** @brief 끌어 놓기 페이로드의 ImGui 형식 이름입니다. 에디터의 끌어 놓기는 이 한 형식(`EditorDragPayload`)이다. */
        static constexpr const utf8* kPayloadTypeName = "SW_EDITOR_PAYLOAD";
        /**
         * @brief 칸을 기본값으로 되돌리는 단추입니다(R10 — 휠클릭). 맥락 메뉴의 오른쪽 단추처럼 코드의 한 값이다.
         * @details 에디터 창 위의 마우스는 ImGui 가 먹어 입력 맵(`editor.input.xml`)이 보지 못한다 — 키 단축키만 재배치 대상이다(언리얼 · 유니티도 마우스 몸짓은 고정이다).
         */
        static constexpr EditorMouseButton kResetToDefaultButton = EditorMouseButton::Middle;

        // ------------------------------------------------------------------------------
        // 1) 맥락 메뉴(R1 · R2 · R3 · R6)
        // ------------------------------------------------------------------------------
        /**
         * @brief 직전 항목(@p subject 의 `_hoveredID` 가 0 이 아니면) 또는 지금 창의 빈 곳(0 이면) 위 우클릭에 맥락 메뉴를 열고, 열린 메뉴를 그립니다.
         * @details 매 프레임 같은 자리에서 부른다. 규칙:
         *          - R1: 오른쪽 단추를 끌기 문턱(엔진 입력 설정의 `InputSettings::_dragThreshold`, 한 값) 안에서 뗀 순간 연다. 끌었으면 열지 않는다.
         *          - R2: 여는 순간 누른 항목이 선택 밖이면 그것만 고른다(`_selectOnly`). 빈 곳은 선택을 바꾸지 않는다.
         *          - R3: 메뉴의 대상은 선택 전체다. 항목은 명령 등록부의 맥락 메뉴 칸에서 나오고 라벨 · 켜짐 · 단축키 글자는 명령이 정한다(R4).
         *          - R6: 켜진 항목이 하나도 없으면 열지 않는다(빈 팝업 금지).
         *          고른 명령은 팝업을 닫은 뒤 실행한다. 하위 메뉴 명령(`EditorCommandDesc::_submenu`)은 그 함수가 안을 그린다.
         * @return 이번 프레임에 메뉴가 열려 있었으면 true 입니다.
         */
        static bool drawContextMenu( const EditorContextMenuSubject& subject );
        /**
         * @brief 직전 항목 위 우클릭(R1 — 끌기 문턱 안에서 뗀 순간)에 @p pPopupID 팝업을 열고 그 팝업 범위를 돌려줍니다. 열렸으면 범위 끝에서 닫힌다.
         * @details 항목이 그 행에만 뜻이 있는 메뉴(속성 행의 값 복사 · 로그 행 · 표 칸 — 대상이 그 프레임의 주소라 id 로 명령에 넘길 수 없는 것)가 쓴다.
         *          대상이 id 로 풀리는 메뉴(오브젝트 · 컴포넌트 · 에셋 · 뷰포트)는 명령 등록부를 쓰는 `drawContextMenu` 다.
         */
        [[nodiscard]] static EditorPopupScope beginItemContextMenu( const utf8* pPopupID );
        /** @brief 창의 빈 곳(어느 항목 밖) 우클릭에 @p pPopupID 팝업을 엽니다. 나머지는 `beginItemContextMenu` 와 같습니다. */
        [[nodiscard]] static EditorPopupScope beginWindowContextMenu( const utf8* pPopupID );

        // ------------------------------------------------------------------------------
        // 2) 끌어 놓기 — {종류, id} 한 형식. 이름(에셋 경로 · 위젯 타입)은 id 표로 바꾼다
        // ------------------------------------------------------------------------------
        /**
         * @brief 직전 항목을 끌기 원본으로 만듭니다. 끌기가 시작됐으면 @p desc 의 페이로드를 싣고 미리보기 글을 그립니다. 끌기 원본의 입구 하나입니다.
         * @details 지난 프레임에 받은 자리가 없으면(놓을 곳 밖 · 받지 않는 종류 · 내용) 미리보기를 흐리게 그리고 커서를 금지 모양으로 둔다(R11 — 언리얼의 금지 아이콘).
         *          끌기가 시작됐는지는 어느 호출부도 쓰지 않아 돌려주지 않는다.
         */
        static void beginDragSource( const EditorDragSourceDesc& desc );
        /**
         * @brief 에디터의 놓을 자리 입구 하나입니다. @p desc 의 자리에 받을 페이로드가 왔으면 @p outResult 에 담고 true 입니다(언제 true 인지는 `_phase` 가 정한다).
         * @details 받을 종류 밖이거나 확장자가 맞지 않는 에셋에는 놓을 자리를 열지 않는다(R11, 강조하지 않는다). 이름이 있는 종류는 이름 표에서 되찾지 못하면 받지 않는다.
         *          모델 판정(에셋 종류 · 대상 컴포넌트)으로 거르는 쪽은 `peekPayload` 로 먼저 보고 부른다.
         */
        [[nodiscard]] static bool acceptDrop( const EditorDropTargetDesc& desc, EditorDropResult& outResult );
        /**
         * @brief @p acceptedKinds 안의 끌기가 어디선가 진행 중이면 그 페이로드를 @p outPayload 에 담고 true 입니다(놓을 자리 위가 아니어도, 놓을 자리를 열지 않는다).
         *        끌기 동안만 사는 상태를 놓는 쪽이 풀 때도 쓴다.
         * @details 받는 쪽이 종류 다음으로 내용(확장자 · 에셋 종류 · 대상 타입)을 보고 놓을 자리를 열기 전에 거르는 입구다(R11) — 받지 않을 것은 강조하지 않고,
         *          받는 자리가 없으면 끄는 쪽이 금지 표시를 한다(`beginDragSource`).
         */
        [[nodiscard]] static bool peekPayload( EditorPayloadKindSet acceptedKinds, EditorDragPayload& outPayload );

        // ------------------------------------------------------------------------------
        // 3) 항목 클릭 · 포인터 · 수정 키 — 캔버스 · 목록 위젯용. 문턱은 엔진 입력 설정(`InputSettings`)의 값이다
        // ------------------------------------------------------------------------------
        /** @brief 직전 항목 위에서 @p button 을 이번 프레임에 눌렀으면 true 입니다(선택 · 펼치기). */
        static bool wasItemClicked( EditorMouseButton button = EditorMouseButton::Left );
        /** @brief 직전 항목 위에서 @p button 을 이번 프레임에 더블클릭했으면 true 입니다(열기). 간격 · 거리는 엔진 입력 설정(`InputSettings::_doubleClick` · `_doubleClickMaxDistance`)입니다. */
        static bool wasItemDoubleClicked( EditorMouseButton button = EditorMouseButton::Left );
        /**
         * @brief 직전 항목 위에서 @p button 을 끌기 문턱 안에서 이번 프레임에 뗐으면 true 입니다(R12 — 끌 수 있는 목록 행의 선택).
         * @details 누를 때 고르면 다른 패널의 칸으로 끄는 동안 그 패널의 대상이 바뀐다(인스펙터가 끄는 오브젝트로 넘어가 놓을 칸이 사라진다). 유니티 Hierarchy · 언리얼 Outliner 도 뗄 때 고른다.
         */
        static bool wasItemClickedWithoutDrag( EditorMouseButton button = EditorMouseButton::Left );
        /**
         * @brief 직전 항목(묶음이면 `ImGui::EndGroup` 뒤) 위에서 기본값 단추(`kResetToDefaultButton`)를 끌기 문턱 안에서 뗐으면 true 입니다(R10).
         * @details 가운데 단추 끌기(캔버스 화면 이동)와 겹치지 않게 뗀 순간 · 문턱 안만 센다. 기본값과 다른 칸인지는 부른 쪽이 본다(`EditorChromeScope::finishResetToDefaultGroup`).
         */
        static bool wasItemResetRequested();
        /** @brief 이번 프레임의 포인터 · 수정 키 상태입니다. */
        static EditorPointerState getPointerState();
        /** @brief 지금 누른 수정 키(`ModifierKey` 비트)입니다. */
        static uint8 getModifierMask();
        /**
         * @brief 이번 프레임에 Esc 로 취소했으면 true 입니다(글 칸의 편집 취소 · 확인 창 닫기).
         * @details 단축키가 아니라 글 칸 · 모달의 편집 키라 입력 맵에 두지 않는다 — 글을 치는 동안 액션은 멈추는데 이 키는 그때 들어야 한다.
         */
        static bool wasCancelPressed();
        /**
         * @brief 글 칸 · 목록의 편집 키(@p key)를 이번 프레임에 눌렀으면 true 입니다. @p bRepeat 면 누른 채 반복도 셉니다.
         * @details 목록 위젯의 위 · 아래 · Enter, 빠른 실행 창의 Enter 처럼 글을 치는 동안 듣는 키다. 입력 맵의 액션은 글 입력 중 멈추므로(단축키가 글 칸의 것)
         *          여기에 둔다 — 재배치 대상이 아닌 편집 키라는 예외다(유니티 · 언리얼의 검색 목록도 화살표 · Enter 를 고정 키로 쓴다).
         */
        static bool wasEditKeyPressed( EditorEditKey key, bool bRepeat = false );

        // ------------------------------------------------------------------------------
        // 4) 비맥락 팝업(확인 창 · 도구 팝업) 열기
        // ------------------------------------------------------------------------------
        /** @brief 이름 붙인 팝업(모달 확인 창 · 툴바 팝업)을 엽니다. 맥락 메뉴는 `drawContextMenu` 를 씁니다. */
        static void openPopup( const utf8* pPopupID );
        /**
         * @brief @p pPopupID 팝업이 열려 있으면 그 안을 그릴 범위를 돌려줍니다(`ImGui::BeginPopup` 자리, 크기는 내용에 맞춘다). @p windowFlags 는 `ImGuiWindowFlags_` 값입니다.
         * @details 에디터 코드는 원시 `BeginPopup*` · `EndPopup` 을 부르지 못한다(린트 `code-patterns`(imgui_calls)). 짝은 범위가 부른다.
         */
        [[nodiscard]] static EditorPopupScope beginPopup( const utf8* pPopupID, int32 windowFlags = 0 );
        /** @brief 크기를 부르는 쪽이 정하는 팝업입니다. `SetNextWindowSize` 를 지키려고 `ImGuiWindowFlags_AlwaysAutoResize` 를 붙이지 않는다. 나머지는 `beginPopup` 과 같습니다. */
        [[nodiscard]] static EditorPopupScope beginSizedPopup( const utf8* pPopupID, int32 windowFlags );
        /** @brief 모달 팝업입니다(`ImGui::BeginPopupModal` 자리). @p pOpen 이 nullptr 가 아니면 제목줄에 닫기 단추가 붙고, 닫으면 false 가 된다. */
        [[nodiscard]] static EditorPopupScope beginModal( const utf8* pPopupID, bool* pOpen, int32 windowFlags );
        /**
         * @brief 직전 항목에 포인터가 머물면(막힌 항목 포함, 짧은 지연) 툴팁 창을 엽니다. 글 한 줄이면 `EditorWidgets::drawTooltip` 을 쓴다.
         * @details 호버 판정은 `EditorWidgets::drawTooltip` · 단추 툴팁과 같다. 막혔을 때 까닭이 가장 필요한 글이라 막힌 항목도 띄운다.
         */
        [[nodiscard]] static EditorPopupScope beginItemTooltip();
        /** @brief 호버 판정 없이 이번 프레임에 툴팁 창을 엽니다. 캔버스처럼 부르는 쪽이 자리를 직접 판정할 때 쓴다. */
        [[nodiscard]] static EditorPopupScope beginTooltip();

        // ------------------------------------------------------------------------------
        // 5) 패널 액션(명령이 아닌 키 — 행 이동 · 비행 · 이름 바꾸기 시작). 범위는 액션의 레이어
        // ------------------------------------------------------------------------------
        /** @brief 에디터 입력 맵의 액션이 이번 프레임에 발화했으면 true 입니다(`EditorInputActionSubsystem::wasActionTriggered`). */
        static bool wasActionTriggered( EditorInputAction action );
        /** @brief 에디터 입력 맵의 액션이 눌려 있으면 true 입니다(`EditorInputActionSubsystem::isActionDown`). */
        static bool isActionDown( EditorInputAction action );
        /**
         * @brief 몸짓 동안만 켜는 모드 레이어(`Editor.Viewport.Fly` — 오른쪽 단추를 누른 동안의 WASD)를 켜고 끕니다(`EditorShortcutMap::setModeLayerEnabled`).
         * @details 패널 레이어는 포커스가 정하지만 모드 레이어는 몸짓의 주인(뷰포트)이 정한다. 같은 키(W)를 패널 레이어(기즈모)와 나눠 쓰려면 레이어가 달라야 한다.
         */
        static void setModeLayerEnabled( string_view layer, bool bEnabled );
    };
} // namespace sw::editor
