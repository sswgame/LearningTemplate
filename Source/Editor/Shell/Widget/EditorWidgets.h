/**
 * @file EditorWidgets.h
 * @brief 에디터 창들이 함께 쓰는 ImGui 위젯입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/Color.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Base/Workspace/View/GizmoOperation.h"
#include "Editor/Shell/GUI/EditorChrome.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <cstddef>
#include <initializer_list>
#include <limits>

struct ImFont;
struct ImVec2;
struct ImGuiInputTextCallbackData;
// imgui.h 도 같은 꼴로 앞서 선언한다(밑 형식이 정해진 열거라 칸 형식으로 쓸 수 있다). ImGui 의 비범위 열거라 `enum class` 로 바꿀 수 없다.
// NOLINTNEXTLINE(cppcoreguidelines-use-enum-class)
enum ImGuiDir : int;

namespace sw
{
    struct float3;
    struct float4;

    enum class ConfirmDialogResult : uint8;
} // namespace sw

namespace sw::editor
{
    class EditorTextFieldDraft;
    class ListSelection;
    enum class EditorInputAction : uint8;

    /** @brief `##` 로 시작하는 리터럴에서 위젯 id 를 만듭니다. 아니면 컴파일 오류입니다. */
#define SW_WIDGET_ID( literalID ) ::sw::editor::EditorWidgets::WidgetID::fromLiteral( ::sw::editor::EditorWidgets::WidgetID::LiteralCheck<( sizeof( literalID ) >= 3 && ( literalID )[0] == '#' && ( literalID )[1] == '#' )>{}, literalID )

    class EditableAssetPath;

    /**
     * @brief 단추 모양입니다(`EditorWidgets::ButtonDesc::_shape`). 모양마다 ImGui id 를 만드는 길이 달라 시나리오 · 자체 테스트 표지가 그 id 에 묶여 있다.
     * @details 언리얼 SButton 의 ButtonStyle, Godot Button 의 `flat` · `toggle_mode` 자리다. 켜짐은 강조색 대신 중립 단계 바탕(`ToggleActive`)이다.
     */
    ENUM()
    enum class EditorButtonType : uint8
    {
        Chip,         ///< 글자 칩(`ImGui::Button`). `_pID` 가 보이는 이름표이자 id 다(`###` 뒤가 id). 켜짐 · 꺼짐 바탕이 `ToggleActive` · `ToggleInactive`
        Text,         ///< 글 단추(`ImGui::Button`). `Chip` 처럼 `_pID` 가 이름표이자 id 이고, 토글이 아니라 바탕은 테마의 단추 색이다. 크기는 `_width` · `_height`
        SmallText,    ///< 작은 글 단추(`ImGui::SmallButton`). `_pID` 가 이름표이자 id 다. `Small` 과 달리 앞 항목에 붙이지 않아 표 칸 첫 항목에도 쓴다
        Icon,         ///< 정사각 아이콘(한 변이 줄 높이), 테두리 · 바탕 없음. 켜졌을 때만 `ToggleActive` 바탕
        StateIcon,    ///< 아이콘이 상태를 보이는 정사각 단추. 켜짐 `_pIcon` 과 꺼짐 `_pIconOff` 를 바꿔 그리고 바탕은 늘 없다
        RowStateIcon, ///< 목록 행 안의 `StateIcon`(눈 · 자물쇠). 기본 상태(`_bOn == _bDefaultOn`)면 흐린 글자색이라 바뀐 행만 드러난다
        Small,        ///< 행 끝 작은 단추(`ImGui::SmallButton`). 앞 항목과 같은 줄에 들어가면 붙인다(되돌리기 ↺)
        Arrow,        ///< 화살표 정사각 단추(`ImGui::ArrowButton`). `_pID` 가 id 이고 방향은 `_arrowDir`(`EditorWidgets::ButtonDesc::arrow` 로 만든다)
        Count,
    };

    /**
     * @brief 단추 · 메뉴 항목 · 토글에 붙일 단축키입니다(`EditorWidgets::ButtonDesc::_shortcut`). 키 글이 아니라 에디터 입력 맵의 액션 이름을 든다.
     * @details 글은 지금 맵에서 짓는다. 키를 글로 적으면 사용자가 키를 바꾼 뒤 틀린 키를 보인다. 툴팁을 띄우거나 메뉴를 그리는 프레임에만 짓는다.
     */
    struct SW_EDITOR_API EditorButtonShortcut
    {
        const utf8* _pActionName = nullptr; ///< 명령 id 나 코드 액션 이름. nullptr 면 단축키 줄이 없다. 그리는 동안 살아 있어야 한다

        /** @brief 코드 액션 @p action 의 단축키입니다. */
        static EditorButtonShortcut ofAction( EditorInputAction action );
        /** @brief 명령 @p pCommandID(`EditorCommandIDs`)의 단축키입니다. */
        static constexpr EditorButtonShortcut ofCommand( const utf8* pCommandID ) { return { pCommandID }; }

        /** @brief 지금 키의 글(`Ctrl+C`)입니다. 이름이 없거나 키가 없으면 빈 글입니다. */
        [[nodiscard]] string makeLabel() const;
    };

    /** @brief 선택 행의 동작 플래그입니다(`EditorWidgets::SelectableDesc::_flags`). ImGui `ImGuiSelectableFlags_` 가운데 에디터가 쓰는 것만 둔다. */
    ENUM( Flags )
    enum class EditorSelectableFlags : uint8
    {
        None             = 0,
        SpanAllColumns   = BitUtil::bit( 0 ), ///< 표 안이면 행의 모든 열을 덮는다
        AllowDoubleClick = BitUtil::bit( 1 ), ///< 두 번 누름의 둘째 누름도 눌림으로 낸다
        AllowOverlap     = BitUtil::bit( 2 ), ///< 행 위에 겹쳐 그린 항목(행 안 단추)이 먼저 눌린다
    };

    /**
     * @brief 토글 모양입니다(`EditorWidgets::ToggleDesc::_shape`). 둘 다 이름표가 오른쪽에 붙고 이름표가 곧 ImGui id 다(`##` · `###` 규칙).
     * @details 단추(`drawButton`)는 눌림만 알리고 상태는 부르는 쪽이 바꾸지만, 체크 상자는 값을 직접 뒤집는다. 언리얼 SCheckBox(라디오는 그 `ESlateCheckBoxType`)와
     *          유니티 Toggle 처럼 단추와 입구를 나눈다.
     */
    ENUM()
    enum class EditorToggleType : uint8
    {
        Checkbox, ///< `ImGui::Checkbox`. 누르면 `*_pValue` 를 뒤집는다
        Radio,    ///< `ImGui::RadioButton`. 골라졌는지는 `_bOn`, 눌리면 부르는 쪽이 고른 값을 쓴다
    };

    /**
     * @brief 트리 노드 모양입니다(`EditorWidgets::TreeNodeDesc::_shape`). 접는 머리도 같은 입구로 그린다. ImGui `CollapsingHeader` 는 띠를 두르고 깊이를 넣지 않는 트리 노드다.
     * @details 언리얼은 STreeView 행과 SExpandableArea 를 다른 위젯으로 두지만, 여기서는 둘이 같은 ImGui 동작이라 입구를 나누면 툴팁 · 막힘 규칙만 두 벌이 된다.
     */
    ENUM()
    enum class EditorTreeNodeType : uint8
    {
        Node,   ///< `ImGui::TreeNodeEx`. 열리면 깊이를 넣고 범위가 끝날 때 뺀다
        Header, ///< `ImGui::CollapsingHeader`. 띠 머리이고 깊이를 넣지 않는다
    };

    /** @brief 트리 노드 동작 플래그입니다(`EditorWidgets::TreeNodeDesc::_flags`). ImGui `ImGuiTreeNodeFlags_` 가운데 에디터가 쓰는 것만 둔다. */
    ENUM( Flags )
    enum class EditorTreeNodeFlags : uint8
    {
        None           = 0,
        DefaultOpen    = BitUtil::bit( 0 ), ///< 처음 그릴 때 펼친다(펼침은 ImGui 가 기억한다)
        OpenOnArrow    = BitUtil::bit( 1 ), ///< 화살표를 눌러야 펼친다(행 누름은 선택)
        SpanAvailWidth = BitUtil::bit( 2 ), ///< 누름 · 선택 바탕이 남은 폭 끝까지
        SpanFullWidth  = BitUtil::bit( 3 ), ///< 누름 · 선택 바탕이 창 왼쪽 끝부터
        NoPushOnOpen   = BitUtil::bit( 4 ), ///< 열려도 깊이를 넣지 않는다(들여 쓰지 않는 묶음 머리)
    };

    /**
     * @class ScopedEditorTreeNode
     * @brief `EditorWidgets::drawTreeNode` 가 돌려주는 범위입니다. 노드가 깊이를 넣었을 때만 범위 끝에서 `TreePop` 합니다.
     * @details ImGui 는 열린 노드에만 짝을 부르게 한다. 닫힌 노드 · 잎 · 머리에 짝을 부르면 단언 없이 들여쓰기와 id 스택만 틀어진다. 열림은 이름 붙은 변수로만 읽는다
     *          (임시 값에서 읽으면 본문을 그리기 전에 짝이 불린다): `if ( const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( desc ) )`.
     *          펴 둔 줄을 차례로 그리는 트리는 범위를 `vector` 에 쌓고 깊이만큼 뺀다. 옮길 수 있고 복사는 막는다.
     */
    class SW_EDITOR_API ScopedEditorTreeNode
    {
    public:
        ScopedEditorTreeNode( ScopedEditorTreeNode&& other ) noexcept;
        ScopedEditorTreeNode& operator=( ScopedEditorTreeNode&& other ) noexcept;
        ScopedEditorTreeNode( const ScopedEditorTreeNode& )            = delete;
        ScopedEditorTreeNode& operator=( const ScopedEditorTreeNode& ) = delete;
        ~ScopedEditorTreeNode();

        /** @brief 노드가 열렸는지입니다(잎은 늘 열림). */
        [[nodiscard]] bool isOpen() const& { return _bOpen != 0; }
        bool               isOpen() const&& = delete;
        explicit           operator bool() const& { return _bOpen != 0; }
        explicit           operator bool() const&& = delete;

    private:
        friend class EditorWidgets;
        ScopedEditorTreeNode( bool bOpen, bool bPushed, bool bPopID = false )
            : _bOpen{ bOpen ? SW_TRUE : SW_FALSE }
            , _bPushed{ bPushed ? SW_TRUE : SW_FALSE }
            , _bPopID{ bPopID ? SW_TRUE : SW_FALSE }
        {
        }

    private:
        uint8 _bOpen   : 1;
        uint8 _bPushed : 1;
        uint8 _bPopID  : 1; ///< 노드 앞에 넣은 id(컴포넌트 카드)를 `TreePop` 뒤에 뺀다
    };

    /**
     * @class ScopedEditorTable
     * @brief `EditorWidgets::beginTable` · `beginHeaderTable` 이 돌려주는 표 범위입니다. 표가 열렸을 때만 범위 끝에서 `EndTable` 합니다.
     * @details 열 설정과 행 넘기기(`TableNextRow` · `TableNextColumn`)는 짝이 없어 범위 안에서 그대로 부르고, 범위는 그 앞뒤의 열기 · 닫기를 맡는다.
     *          쓰는 꼴: `if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( … ) )`. 일찍 돌아가는 함수는 `if ( table.isOpen() == false ) return;`.
     *          여는 함수와 닫는 함수가 다른 표(속성 그리드의 카테고리 표)는 닫힌 범위를 두고 옮겨 받는다. 옮겨 넣으면 앞 표가 닫힌다.
     */
    class SW_EDITOR_API ScopedEditorTable
    {
    public:
        /** @brief 아무 표도 열지 않은 범위입니다. */
        ScopedEditorTable()
            : _bOpen{ SW_FALSE }
        {
        }
        ScopedEditorTable( ScopedEditorTable&& other ) noexcept;
        ScopedEditorTable& operator=( ScopedEditorTable&& other ) noexcept;
        ScopedEditorTable( const ScopedEditorTable& )            = delete;
        ScopedEditorTable& operator=( const ScopedEditorTable& ) = delete;
        ~ScopedEditorTable();

        [[nodiscard]] bool isOpen() const& { return _bOpen != 0; }
        bool               isOpen() const&& = delete;
        explicit           operator bool() const& { return _bOpen != 0; }
        explicit           operator bool() const&& = delete;

    private:
        friend class EditorWidgets;
        explicit ScopedEditorTable( bool bOpen )
            : _bOpen{ bOpen ? SW_TRUE : SW_FALSE }
        {
        }

    private:
        uint8 _bOpen : 1;
    };

    /**
     * @class ScopedEditorID
     * @brief ImGui id 스택에 값 하나를 범위 동안 넣습니다. 에디터의 `PushID` · `PopID` 입구입니다.
     * @details 손으로 짝을 맞추면 이른 `return` · `continue` 길에서 `PopID` 가 빠져 id 스택이 틀어졌다. 받는 값은 `ImGui::PushID` 와 같아 id 값이 바뀌지 않는다.
     *          쓰는 꼴: `const ScopedEditorID id( index );`. 반복문에서는 본문 안에 둔다. 여는 함수와 닫는 함수가 다른 구간은 범위를 `vector` 에 쌓는다(옮길 수 있다).
     */
    class SW_EDITOR_API ScopedEditorID
    {
    public:
        explicit ScopedEditorID( int32 id );
        /** @brief 64 비트 id(오브젝트 · 컴포넌트 id)를 바이트째 넣습니다. `int32` 로 줄이면 위 비트만 다른 id 가 같은 위젯 id 가 된다. */
        explicit ScopedEditorID( uint64 id );
        explicit ScopedEditorID( const void* pID );
        explicit ScopedEditorID( const utf8* pID );
        ScopedEditorID( const utf8* pBegin, const utf8* pEnd );
        ScopedEditorID( ScopedEditorID&& other ) noexcept;
        ScopedEditorID( const ScopedEditorID& )            = delete;
        ScopedEditorID& operator=( const ScopedEditorID& ) = delete;
        ScopedEditorID& operator=( ScopedEditorID&& )      = delete;
        ~ScopedEditorID();

    private:
        uint8 _bPushed : 1;
    };

    class ScopedEditorChild;
    class ScopedEditorChrome; // Shell/GUI/EditorChrome.h
    class ScopedEditorPopup;  // Shell/Input/EditorInputGUI.h

    class ScopedEditorStyle;

    struct EditorStyleTextWrap;

    /** @brief 에디터 창이 함께 쓰는 위젯 입구입니다. 색 타입은 Core 의 `Color` 이고, 에셋 끌어 놓기는 `{Asset, id}` 한 형식(`EditorInputGUI`)입니다. */
    class SW_EDITOR_API EditorWidgets
    {
    public:
        /**
         * @class WidgetID
         * @brief `##` 로 시작하는 ImGui 위젯 id 입니다. 리터럴은 `SW_WIDGET_ID` 로, 실행 중에는 `fromString` 으로 만듭니다.
         * @details 에디터 입력 위젯(`EditorWidgets::inputInt` · `dragFloat` · `sliderFloat` · `combo` …)이 받는 숨은 id 다 — 보이는 이름표를 담을 수 없다.
         *          ImGui 는 이름표를 칸 오른쪽에 붙여 좁은 칸에서 잘렸다(ui_audit). 이름표는 앞(왼쪽)에 따로 그린다 — 행이면 `drawPropertyRowLabel`, 도구줄이면 `drawInlineLabel`.
         *          린트는 리터럴만 볼 수 있어 실행 중 만든 이름표를 놓쳐서 형식이 가른다. 리터럴은 `SW_WIDGET_ID` 가 컴파일 때 보고(C++17 이라 consteval 이 없다), 실행 중 만든 id 는
         *          이름 붙은 입구 `fromString` 만 받는다. 에디터 코드는 ImGui 입력 위젯을 직접 부르지 못한다(린트 `code-patterns`(imgui_calls)). 언리얼 Slate 도 칸과 이름표가 서로 다른 위젯이다.
         *          클래스는 내보내지 않고 실행 중 입구만 내보낸다.
         */
        class WidgetID
        {
        public:
            /** @brief 리터럴 id 검사입니다. `SW_WIDGET_ID` 가 리터럴의 첫 두 글자를 템플릿 인자로 넘겨 컴파일 때 멈춘다(실행 비용 없음). */
            template <bool bStartsWithHashes>
            struct LiteralCheck
            {
                static_assert( bStartsWithHashes, "an editor widget id literal must start with '##' - draw the label in front (drawPropertyRowLabel / drawInlineLabel) instead of on the right of the field" );
            };

            /** @brief 리터럴 id 입니다 — `SW_WIDGET_ID` 만 부른다(검사를 지난 표지를 받는다). */
            static constexpr WidgetID fromLiteral( LiteralCheck<true>, const utf8* pLiteralID ) { return WidgetID{ pLiteralID }; }

            /** @brief 실행 중 만든 id(번호 · 이름을 붙인 `##…` 글)입니다. `##` 로 시작하지 않으면 모든 구성에서 멈춘다(오른쪽 이름표를 남기지 않는다). */
            [[nodiscard]] SW_EDITOR_API static WidgetID fromString( const utf8* pHiddenID );

            [[nodiscard]] const utf8* c_str() const { return _pID; }

        private:
            explicit constexpr WidgetID( const utf8* pID )
                : _pID{ pID }
            {
            }

        private:
            const utf8* _pID;
        };

        /**
         * @brief 머리 줄 있는 표의 열 하나입니다(`EditorWidgets::beginHeaderTable`). 이름만 주면(`{ "Name" }`) 폭은 표의 크기 정하기(`ImGuiTableFlags_Sizing*`)를 따른다.
         * @details 폭은 `fixed`(`EditorWidth`)와 `stretch`(가중치)로만 정한다. 맨 float 하나가 가중치 · 96 DPI 폭 · 잰 화면 px 를 함께 뜻하면
         *          부르는 곳마다 배율을 곱하거나 빠뜨린다. 가중치와 폭을 다른 칸에 두고 폭은 `EditorWidth` 로만 받는다(언리얼 `SHeaderRow::Column` 의 `FillWidth` · `FixedWidth` 자리).
         */
        struct SW_EDITOR_API TableColumn
        {
            const utf8* _pLabel;
            int32       _flags;                                  ///< `ImGuiTableColumnFlags_` 값
            EditorWidth _width         = EditorWidth::inherit(); ///< 고정 열의 폭. `inherit` 면 ImGui 기본(내용에 맞춤)
            float32     _stretchWeight = 0.0f;                   ///< 늘어남 열의 가중치. 0 이면 ImGui 기본(1)
            uint32      _userID        = 0;                      ///< 정렬 명세가 돌려주는 열 id

            /** @brief 이름과 `ImGuiTableColumnFlags_` 값 @p flags 만 정한 열입니다. 폭은 표의 크기 정하기나 내용을 따른다. */
            // 암시 변환을 열어 둔다 — 열 목록을 `{ { "Name" }, { "Size" } }` 로 적는다(`beginHeaderTable`). 복사 목록 초기화는 explicit 생성자를 쓰지 못한다.
            // NOLINTNEXTLINE(misc-explicit-constructor)
            TableColumn( const utf8* pLabel, int32 flags = 0 )
                : _pLabel{ pLabel }
                , _flags{ flags }
            {
            }

            /** @brief 남은 폭을 가중치 @p weight 의 비율로 나눠 갖는 열입니다. @p flags 는 폭 밖의 `ImGuiTableColumnFlags_` 값입니다. */
            static TableColumn stretch( const utf8* pLabel, float32 weight, int32 flags = 0 );
            /** @brief 폭 @p width 로 고정한 열입니다. @p flags 는 폭 밖의 `ImGuiTableColumnFlags_` 값입니다. */
            static TableColumn fixed( const utf8* pLabel, const EditorWidth& width, int32 flags = 0 );

            /** @brief 정렬 명세(`TableGetSortSpecs`)가 돌려줄 열 id(`ColumnUserID`)를 @p userID 로 정한 열입니다. */
            [[nodiscard]] TableColumn withUserID( uint32 userID ) const
            {
                TableColumn column{ *this };
                column._userID = userID;
                return column;
            }
        };

        /**
         * @brief `EditorWidgets::drawSelectable` 이 그릴 선택 행입니다. 앞 칸은 ImGui `Selectable` 인자 순서와 같다.
         * @details `_pLabel` 이 보이는 이름표이자 ImGui id 다(`##` · `###` 규칙 그대로). 막힘 까닭과 단축키는 `ButtonDesc` 와 같은 규칙이다.
         */
        struct SelectableDesc
        {
            const utf8*           _pLabel          = nullptr;
            bool                  _bSelected       = false;
            EditorSelectableFlags _flags           = EditorSelectableFlags::None;
            EditorWidth           _width           = EditorWidth::inherit(); ///< `inherit` 면 남은 폭 전부(ImGui 규칙). ImGui `Selectable` 은 음수 폭을 채우기로 읽지 않아 `fill` 꼴은 쓰지 않는다. 높이는 늘 글 줄 높이다
            const utf8*           _pDisabledReason = nullptr;                ///< nullptr 가 아니면 행을 막는다. 글이 있으면 툴팁으로 보인다
            EditorButtonShortcut  _shortcut{};                               ///< 툴팁에 흐리게 붙일 단축키. 툴팁을 띄울 때만 글을 짓는다
        };

        /**
         * @brief `EditorWidgets::drawMenuItem` 이 그릴 메뉴 항목입니다. 명령 메뉴(`EditorCommandGUI::drawCommandMenuItem`)도 이것으로 그린다.
         * @details `_pLabel` 이 보이는 이름표이자 ImGui id 다. 단축키 글은 메뉴가 열려 항목을 그리는 프레임에만 짓는다.
         */
        struct MenuItemDesc
        {
            const utf8*          _pLabel          = nullptr;
            bool                 _bChecked        = false;   ///< 켜고 끄는 항목의 체크 표시
            const utf8*          _pDisabledReason = nullptr; ///< nullptr 가 아니면 항목을 막는다. 글이 있으면 툴팁으로 보인다
            EditorButtonShortcut _shortcut{};                ///< 오른쪽 칸에 보일 단축키
        };

        /**
         * @brief `EditorWidgets::drawButton` 이 그릴 단추입니다. 생성자 인자는 자주 쓰는 순서이고 칸은 큰 정렬부터 놓는다.
         * @details 아이콘 모양은 `_pID` 를 PushID 한 뒤 아이콘 글자로 단추를 만든다. `StateIcon` 은 상태마다 아이콘이 달라 id 도 상태마다 다르다.
         */
        struct SW_EDITOR_API ButtonDesc
        {
            const utf8*          _pID;                          ///< 아이콘 · Small 은 PushID 할 id(대개 `##…`), Chip · Text 는 보이는 이름표
            const utf8*          _pIcon;                        ///< 아이콘 글자(`SW_EDITOR_ICON`). Chip 은 쓰지 않는다
            const utf8*          _pTooltip;                     ///< 툴팁. `StateIcon` · `RowStateIcon` 은 켜졌을 때의 툴팁
            const utf8*          _pIconOff;                     ///< `StateIcon` · `RowStateIcon` 의 꺼짐 아이콘
            const utf8*          _pTooltipOff;                  ///< `StateIcon` · `RowStateIcon` 의 꺼짐 툴팁
            const utf8*          _pDisabledReason = nullptr;    ///< nullptr 가 아니면 단추를 막는다. 글이 있으면 툴팁 대신 이 까닭을 보이고, 빈 글이면 툴팁을 그대로 보인다
            const utf8*          _pTooltipDetail  = nullptr;    ///< 툴팁 둘째 줄(명령 설명). 툴팁을 띄울 때만 그리므로 이름과 매 프레임 이어 붙이지 않는다
            EditorButtonShortcut _shortcut{};                   ///< 툴팁 아래에 흐리게 붙일 단축키(명령 단추). 까닭 툴팁에는 붙이지 않는다
            EditorSize           _size = EditorSize::inherit(); ///< `Text` 의 크기. `inherit` 축은 이름표 폭 · 줄 높이에 맞춘다
            ImGuiDir             _arrowDir{};                   ///< `Arrow` 의 방향
            EditorButtonType     _shape;
            uint8                _bOn        : 1; ///< 토글 상태. 눌림만 있는 단추는 false
            uint8                _bDefaultOn : 1; ///< `RowStateIcon` 의 기본 상태

            /** @brief 자주 쓰는 순서로 받는 단추입니다. 인자에 없는 칸은 만든 뒤에 정한다. */
            ButtonDesc( EditorButtonType shape, const utf8* pID, bool bOn = false, const utf8* pIcon = nullptr, const utf8* pTooltip = nullptr, const utf8* pIconOff = nullptr, const utf8* pTooltipOff = nullptr, bool bDefaultOn = false )
                : _pID{ pID }
                , _pIcon{ pIcon }
                , _pTooltip{ pTooltip }
                , _pIconOff{ pIconOff }
                , _pTooltipOff{ pTooltipOff }
                , _shape{ shape }
                , _bOn{ bOn ? SW_TRUE : SW_FALSE }
                , _bDefaultOn{ bDefaultOn ? SW_TRUE : SW_FALSE }
            {
            }

            /** @brief 툴팁이 있는 글 단추(`Text` · `SmallText` · `Chip`)입니다. 툴팁 인자가 아이콘 인자 뒤라 생성자로는 쓰지 않는 인자를 채워야 한다. */
            static ButtonDesc labeled( EditorButtonType shape, const utf8* pLabel, const utf8* pTooltip )
            {
                ButtonDesc desc{ shape, pLabel };
                desc._pTooltip = pTooltip;
                return desc;
            }
            /** @brief 크기를 정한 `Text` 단추입니다(정사각 칸 · 폭 고정 단추). 크기는 생성자 인자에 없다. */
            static ButtonDesc sizedText( const utf8* pLabel, const EditorSize& size )
            {
                ButtonDesc desc{ EditorButtonType::Text, pLabel };
                desc._size = size;
                return desc;
            }
            /** @brief 화살표 단추입니다. 방향은 생성자 인자에 없다. */
            static ButtonDesc arrow( const utf8* pID, ImGuiDir dir, const utf8* pTooltip = nullptr )
            {
                ButtonDesc desc{ EditorButtonType::Arrow, pID };
                desc._pTooltip = pTooltip;
                desc._arrowDir = dir;
                return desc;
            }
        };

        /** @brief `EditorWidgets::drawToggle` 이 그릴 토글입니다. 툴팁 · 막힘 까닭 규칙은 `ButtonDesc` 와 같다. */
        struct ToggleDesc
        {
            const utf8*          _pLabel;                    ///< 보이는 이름표이자 id. ImGui 에 그대로 넘겨 시나리오가 누르는 id 가 옛 호출과 같다
            bool*                _pValue;                    ///< `Checkbox` 가 뒤집는 값. `Radio` 는 쓰지 않는다
            const utf8*          _pTooltip        = nullptr; ///< 툴팁. 띄우는 프레임에만 그린다
            const utf8*          _pDisabledReason = nullptr; ///< nullptr 가 아니면 막는다. 글이 있으면 툴팁 대신 이 까닭을 보인다
            EditorButtonShortcut _shortcut{};                ///< 툴팁 아래에 흐리게 붙일 단축키
            EditorToggleType     _shape;
            uint8                _bOn : 1; ///< `Radio` 가 골라졌는지

            /** @brief 자주 쓰는 순서로 받는 토글입니다. 툴팁 · 막힘 까닭은 만든 뒤에 정한다. */
            ToggleDesc( EditorToggleType shape, const utf8* pLabel, bool* pValue = nullptr, bool bOn = false )
                : _pLabel{ pLabel }
                , _pValue{ pValue }
                , _shape{ shape }
                , _bOn{ bOn ? SW_TRUE : SW_FALSE }
            {
            }
        };

        /**
         * @brief `EditorWidgets::drawTreeNode` 가 그릴 트리 노드 · 접는 머리입니다.
         * @details `_pID` 가 없으면 `_pLabel` 이 보이는 이름표이자 ImGui id 다(`##` · `###` 규칙 그대로). 잎(`_bLeaf`)은 깊이를 넣지 않아 부르는 쪽이 닫을 짝을 세지 않는다.
         */
        struct TreeNodeDesc
        {
            const utf8*         _pLabel;
            const utf8*         _pID; ///< 이름표와 따로 둘 id(`ImGui::TreeNodeEx( str_id, fmt )`). nullptr 면 이름표가 id
            const utf8*         _pTooltip        = nullptr;
            const utf8*         _pDisabledReason = nullptr; ///< nullptr 가 아니면 노드를 막는다. 글이 있으면 툴팁 대신 이 까닭을 보인다
            EditorTreeNodeFlags _flags;
            EditorTreeNodeType  _shape;
            uint8               _bSelected : 1;
            uint8               _bLeaf     : 1; ///< 펼칠 것이 없는 행. 화살표가 없고 깊이를 넣지 않는다
            optional<bool>      _setOpen{};     ///< 값이 있으면 이 프레임의 펼침을 그 값으로 정한다(모델이 펼침을 든 트리, 언리얼 Outliner 의 ExpansionState)

            /** @brief 자주 쓰는 순서로 받는 노드입니다. 고름 · 잎 · 펼침 · 툴팁 · 막힘 까닭은 만든 뒤에 정한다. */
            TreeNodeDesc( EditorTreeNodeType shape, const utf8* pLabel, EditorTreeNodeFlags flags = EditorTreeNodeFlags::None, const utf8* pID = nullptr )
                : _pLabel{ pLabel }
                , _pID{ pID }
                , _flags{ flags }
                , _shape{ shape }
                , _bSelected{ SW_FALSE }
                , _bLeaf{ SW_FALSE }
            {
            }
        };

        /**
         * @class ScopedMenu
         * @brief `EditorWidgets::beginMenu` · `beginMainMenuBar` · `beginCombo` · `beginListBox` 가 돌려주는 메뉴 · 펼침 목록 범위입니다. 열렸을 때만 범위 끝에서 짝(`EndMenu` · `EndMainMenuBar` · `EndCombo` · `EndListBox`)을 부릅니다.
         * @details 넷 모두 열리지 않았을 때 짝을 부르면 ImGui 가 단언으로 멈춘다. 쓰는 꼴은 `ScopedEditorTreeNode` 와 같다: `if ( const ScopedMenu combo = EditorWidgets::beginCombo( pLabel, pPreview ) )`.
         */
        class SW_EDITOR_API ScopedMenu
        {
        public:
            ScopedMenu( const ScopedMenu& )            = delete;
            ScopedMenu& operator=( const ScopedMenu& ) = delete;
            ~ScopedMenu();

            [[nodiscard]] bool isOpen() const& { return _bOpen != 0; }
            bool               isOpen() const&& = delete;
            explicit           operator bool() const& { return _bOpen != 0; }
            explicit           operator bool() const&& = delete;

        private:
            friend class EditorWidgets;
            ENUM()
            enum class Type : uint8
            {
                Menu = 0,    ///< `EndMenu`
                MainMenuBar, ///< `EndMainMenuBar`
                Combo,       ///< `EndCombo`
                ListBox,     ///< `EndListBox`
            };
            ScopedMenu( bool bOpen, Type type )
                : _type{ type }
                , _bOpen{ bOpen ? SW_TRUE : SW_FALSE }
            {
            }

        private:
            Type  _type;
            uint8 _bOpen : 1;
        };

        /** @brief 정수 칸 줄 하나입니다(`EditorWidgets::drawIntegerRows`). 이름표는 데이터 철자(XML 칸 이름)라 번역하지 않습니다. */
        struct IntegerRow
        {
            string      _label{};
            int32       _value{ 0 };
            const utf8* _pMark{ nullptr }; ///< 시나리오가 누를 표식. 없으면 nullptr
        };

        class ScopedTab;

        static constexpr float32 kVectorLabelColumns = 14.0f; ///< 벡터 칸 앞 라벨의 글자 칸 수
        static constexpr float32 kDefaultDragSpeed   = 0.1f;
        static constexpr float32 kFineDragSpeed      = 0.01f; ///< 0 ~ 1 비율 · 초 · 미터처럼 소수 둘째 자리까지 고르는 칸의 끌기 속도

        /**
         * @brief 지금 활성인 위젯(끌기 · 글 입력)이 있으면 `Continuous`, 없으면 `Commit` 입니다. 편집 알림 · 구간 닫기가 이 값으로 되돌리기 단계를 묶는다.
         * @details ImGui 위젯 상태를 편집 상호작용 값으로 바꾸는 곳은 여기 하나다. ImGui 컨텍스트가 없으면(헤드리스) `Commit` 이다.
         */
        static EditInteraction getEditInteraction();

        /** @brief 적어 둔 ImGui 프레임 @p frame 이 이번 프레임이거나 지난 프레임인지 확인합니다("아직 그리고 있나" 판정). 적은 적이 없으면 false 입니다. */
        [[nodiscard]] static bool isCurrentOrPreviousFrame( optional<int32> frame );

        /**
         * @brief 레이블, RGB 축 버튼(리셋 기능 포함), 3개의 DragFloat 컨트롤을 가로로 배치합니다.
         * @param labelWidth 이름표 열 폭입니다. 글을 담으니 `EditorWidth::columns` 로 넘긴다.
         * @return 이번에 고친 축의 비트(X = 1, Y = 2, Z = 4)입니다. 고치지 않았으면 0 입니다. 리셋 버튼은 값이 이미 그 값이어도 그 축을 올립니다.
         */
        static uint32 drawVector3Control( const utf8* pLabel, float3& values, float32 resetValue = 0.0f, EditorWidth labelWidth = EditorWidth::columns( kVectorLabelColumns ),
                                          float32 speed = kDefaultDragSpeed );

        /**
         * @brief 컴포넌트용 접이식 카드 UI 를 그립니다(패널 형태). 범위가 열린 카드의 `TreePop` 과 카드 id 를 닫습니다.
         * @details 쓰는 꼴: `if ( const ScopedEditorTreeNode card = EditorWidgets::beginComponentCard( … ) )`.
         *          @p pBActive 가 nullptr 이면 활성 칸을, @p pBRemoveRequested 가 nullptr 이면 옵션 단추(제거 메뉴)를 그리지 않는다(다중 선택의 공통 컴포넌트 카드).
         */
        [[nodiscard]] static ScopedEditorTreeNode beginComponentCard( const utf8* pName, uint64 id, bool* pBActive, bool* pBRemoveRequested, bool bAccent = false );

        /**
         * @brief 섹션 상단에 굵은 제목과 선택적인 부제목, 구분선을 그립니다.
         */
        static void drawSectionHeader( const utf8* pTitle, const utf8* pSubtitle = nullptr );

        /** @brief 툴바 컨트롤 사이에 `|` 구분선을 그립니다. SameLine 뒤에 이어서 그립니다. */
        static void drawToolbarSeparator();

        /**
         * @brief 기즈모 조작 모드(이동, 회전, 크기)와 로컬 공간 토글을 한 줄로 그립니다.
         * @details 뷰포트 툴바와 인스펙터가 함께 쓴다. 각자 그리면 한쪽만 고쳤을 때 두 화면이 서로 다른 모드를 가리킨다.
         *          값의 원본은 뷰 상태(`EditorViewStateSubsystem`)다. 위젯은 @p current 만 보고, 부르는 쪽이 자기 Model 에서 값을 받아 넘기고 돌려받은 바뀜을 적용한다(MVVM View 가드).
         * @param pMarkScope 단추 레이블(`<scope>.translate` · `.rotate` · `.scale` · `.space`)의 앞부분입니다. 그리는 자리마다 다르다. 한 프레임에 같은 레이블이
         *                   두 자리에 남으면 자체 테스트가 어느 쪽인지 모르고 자리 잡기를 끝내 못 본다.
         * @return 사용자가 단추를 눌렀으면 바뀐 상태, 아니면 비어 있습니다.
         */
        [[nodiscard]] static optional<GizmoToolState> drawGizmoOperationControls( const utf8* pMarkScope, const GizmoToolState& current, bool bVertical = false );

        /**
         * @brief 에디터 단추 · 토글의 한 입구입니다. 눌렸으면 true 이고, 막힌 단추(`_pDisabledReason`)는 늘 false 입니다. 토글 상태는 부르는 쪽이 바꿉니다.
         * @details 모양(`EditorButtonType`)이 글자 칩 · 아이콘 · 행 아이콘 · 작은 단추를 가른다. 언리얼 SButton, 유니티 GUILayout.Button 처럼 입구는 하나이고 모양은 인자다.
         *          아이콘 한 변은 `GetFrameHeight()` 라 글꼴 · DPI 배율을 따른다. 막힌 단추도 까닭 툴팁은 뜬다(막혔을 때 가장 필요한 글이다).
         *          행 아이콘이 기본 상태에서 흐린 것은 행 이름이 먼저 읽히게 하려는 것이다(언리얼 Outliner · 유니티 Hierarchy 도 바뀐 행에서만 보인다).
         */
        static bool drawButton( const ButtonDesc& desc );
        /**
         * @brief 남은 줄 폭에 들어가면 앞 항목 옆(`SameLine`)에, 아니면 다음 줄에 `drawButton` 으로 그립니다.
         * @details 폭은 그릴 이름표 · 모양에서 잰다. 잴 글과 그릴 글을 따로 적으면 번역 글 · `##` 꼬리에서 어긋난다.
         */
        static bool drawInlineButton( const ButtonDesc& desc );
        /**
         * @brief @p labelWidth 안에 이름을 최대 @p maxLineCount 줄로 그립니다. 넘치면 마지막 줄 끝을 말줄임표로 줄이고 툴팁에 전체를 보여 줍니다.
         * @details 줄 바꿈은 공백, '_', '-', '.' 뒤에서 먼저 찾고, 없을 때만 글자 단위로 나눈다.
         *          높이는 항상 @p maxLineCount 줄이다. 이름마다 높이가 달라져 타일 격자가 흐트러지는 것을 막는다.
         */
        static void drawClampedLabel( string_view text, const EditorWidth& labelWidth, uint32 maxLineCount );

        /** @brief 흐린 글씨의 안내 문구를 그립니다. */
        static void drawEmptyHint( const utf8* pText );
        /**
         * @brief 빈 목록 · 빈 패널의 안내(왜 비었는지 · 다음 할 일 한 문장)와 그 다음 할 일 단추를 그립니다. 단추가 눌렸으면 true 입니다.
         * @details 틀과 머리글은 부르는 쪽이 그대로 둔다(앱 화면 규칙: 빈 절은 틀을 지키고 한 문장을 더한다). 언리얼 Content Browser 의 빈 폴더 안내 ·
         *          Godot 빈 씬 독의 "루트 노드 만들기" 단추와 같은 자리다 — 안내만 있고 할 일 단추가 없으면 사람이 메뉴를 뒤진다.
         *          @p pIcon 이 있고 남은 영역이 넉넉하면 그림을 크게 두고 그 아래 가운데에 글 · 단추를 놓는다(유니티 · Godot 의 빈 뷰 안내 — 글을 읽기 전에 무엇의 빈 자리인지 보인다).
         *          좁은 도크 · 목록 안의 한 줄 자리면 `drawEmptyHint` 와 같은 모양(왼쪽 글)이다.
         * @param pIcon 안내 위에 크게 그릴 아이콘 글리프입니다. 패널 전체가 빈 상태면 `EditorPanel::drawEmptyState` 가 그 패널의 아이콘을 넘긴다. nullptr 이면 글만 그립니다.
         * @param pActionLabel 다음 할 일 단추 이름표입니다. 비어 있으면 안내만 그리고 false 입니다.
         */
        [[nodiscard]] static bool drawEmptyState( const utf8* pIcon, const utf8* pText, const utf8* pActionLabel );
        /** @brief 큰 그림을 곁들인 빈 상태 안내(`drawEmptyState`)를 창 @p windowID(`EditorPanel::getWindowID`) 안에 이번 프레임이나 지난 프레임에 그렸으면 true 입니다. 자동화 시나리오의 감시 값 `Editor.EmptyStateIconShown` 이 씁니다. */
        static bool wasEmptyStateIconDrawnRecently( uint32 windowID );
        /**
         * @brief 접힌 채로 시작하는 "고급" 절의 머리글을 그립니다. 펼쳐졌으면 true 이고, 그때만 고급 항목을 그립니다(짝 함수 없음).
         * @details 자주 쓰지 않는 설정을 기본 화면에서 걷어 내는 공용 입구다 — 언리얼 Details 패널의 Advanced 접기 · 유니티 Inspector 의 접힌 Debug 와 같다.
         *          펼침 상태는 ImGui 가 창 · @p pID 별로 기억한다. @p pID 는 한 창 안에서 절을 가리는 이름이다(`"##advanced.network"`).
         */
        [[nodiscard]] static bool beginAdvancedSection( const utf8* pID );
        /**
         * @brief 목록 위의 거르개 줄(검색 칸 + 오른쪽 끝 건수)을 그립니다. 검색어가 바뀌었으면 true 입니다.
         * @details 검색 칸이 건수를 뺀 남은 폭을 채운다. 패널마다 검색 칸 · 건수 · 폭 계산을 손으로 이으면 건수가 창 밖으로 밀리거나 칸 폭이 패널마다 달랐다
         *          (언리얼 · 유니티 · Godot 모두 목록 패널 맨 위에 같은 모양의 검색 줄을 둔다). 건수 형식은 `drawCountLabel` 과 같다.
         *          @p pMark 는 검색 칸 자리의 자체 시험 표시다 — 부른 뒤에 `record` 하면 마지막 항목인 건수 글에 찍혀 글자를 허공에 친다.
         */
        template <uint32 N>
        static bool drawFilterBar( const utf8* pID, fixed_string<N>& str, const utf8* pHint, uint32 visible, uint32 total, const utf8* pUnit, const utf8* pMark )
        {
            return drawFilterBar( pID, str.data(), str.capacity(), pHint, visible, total, pUnit, pMark );
        }

        /**
         * @brief 검색 결과가 0건일 때의 안내를 그립니다.
         * @details 데이터가 없는 것과 필터가 걸러 낸 것은 다르다. 맞는 항목이 없는 검색어를 입력했을 때 설명 없는 빈 상자만 남으면 고장처럼 보인다.
         *          현재 필터를 알려 주면 무엇을 지워야 하는지 바로 알 수 있다.
         * @param filter 현재 걸려 있는 검색 문자열입니다. 비어 있으면 필터를 언급하지 않고 안내합니다.
         */
        static void drawNoSearchResultHint( string_view filter );
        /** @brief 검색어가 있는 0건 안내를 이번 프레임이나 지난 프레임에 그렸으면 true 입니다. 자동화 시나리오의 감시 값 `Editor.NoSearchResultHintShown` 이 씁니다. */
        static bool wasFilteredNoResultHintDrawnRecently();

        /**
         * @brief 건수 라벨을 그립니다. total 이 0 이면 "12 items", 아니면 "12 / 40 lines" 형태입니다.
         */
        static void drawCountLabel( uint32 visible, uint32 total, const utf8* pUnit = nullptr );

        /** @brief 문구가 비어 있지 않으면 구분선과 흐린 상태 문구를 그립니다. */
        static void drawPanelStatus( const utf8* pText );

        /**
         * @brief 검색 필드를 그립니다. 검색어가 바뀌었으면 true 입니다.
         * @details @p pHint 가 nullptr 이면 현재 로케일의 "Search..." 를 쓴다. 채우기 폭이면 지우기 단추 자리를 빼고 채운다.
         * @param pMark 시나리오가 누를 레이블입니다. 입력 칸에 찍는다 - 부르는 쪽이 뒤에 찍으면 마지막 항목인 지우기 단추에 찍힌다.
         */
        template <uint32 N>
        static bool drawSearchField( const utf8* pID, fixed_string<N>& str, const utf8* pHint = nullptr,
                                     EditorWidth width = EditorWidth::fill(), bool bShowClear = true, const utf8* pMark = nullptr )
        {
            return drawSearchField( pID, str.data(), str.capacity(), pHint, width, bShowClear, pMark );
        }

        /**
         * @brief 색이 들어간 작은 태그(칩) 버튼을 그립니다.
         */
        static void drawChip( const utf8* pLabel, const Color& color );
        /** @brief 다중 선택에서 값이 갈린다는 표시(`—`)를 툴팁과 함께 그립니다. @p pCount 가 있으면 뒤에 붙입니다(`— 2/3`). */
        static void drawMixedMark( const utf8* pCount = "" );

        /**
         * @brief 프로퍼티 행의 라벨을 왼쪽에 그리고, 다음 항목이 라벨 열(테마 `Layout.PropertyLabelWidth` × DPI) 뒤의 남은 폭을 모두 쓰게 합니다.
         * @details 라벨이 붙는 위젯(`drawAssetSlot`, `drawColorEdit`)이 이 함수로 라벨 열을 맞춘다. 행을 열고 닫는 상태가 없어 짝 함수(end)를 두지 않는다. 다음 항목이 행의 끝이다.
         *          라벨이 열보다 길면 열 끝에서 말줄임으로 자르고 호버에 전체를 보인다 — 라벨이 입력 칸을 밀거나 겹치지 않는다(언리얼 Details 의 이름 열과 같다).
         * @param pTooltip 라벨에 호버하면 보일 설명입니다. 라벨은 짧게, 긴 설명은 여기에 둔다(유니티 Inspector 의 `[Tooltip]`). nullptr 이면 없다.
         */
        static void drawPropertyRowLabel( const utf8* pLabel, const utf8* pTooltip = nullptr );
        /**
         * @brief 줄마다 이름표와 정수 칸을 그립니다. Enter 로 값을 바꾼 줄이 있으면 새 값을 @p outValue 에 담아 그 줄을 돌려주고 남은 줄은 그리지 않습니다. 없으면 nullptr 입니다.
         * @details 바꾼 값을 받은 명령이 데이터를 다시 읽으면 남은 줄의 값이 낡는다 — 다음 프레임에 그린다.
         * @param widthColumns 정수 칸의 폭(글자 칸 수)입니다. 0 이하이면 남은 폭을 모두 씁니다.
         */
        [[nodiscard]] static const IntegerRow* drawIntegerRows( span<const IntegerRow> listRow, float32 widthColumns, int32& outValue );
        /**
         * @brief 도구줄 칸의 이름표를 칸 앞(왼쪽)에 붙입니다. 다음 항목의 폭은 건드리지 않습니다(도구줄은 칸마다 폭을 정한다).
         * @details ImGui 입력 위젯에 보이는 이름표를 주면 칸 오른쪽에 붙어 도구줄이 읽기 어렵다 — 이름표는 앞, 위젯 이름은 `##id` 로.
         */
        static void drawInlineLabel( const utf8* pLabel, const utf8* pTooltip = nullptr );

        /**
         * @brief `string` 을 직접 편집하는 한 줄 텍스트 입력을 그립니다. 값이 바뀌면 true 입니다.
         * @note 저장되는 값을 고치는 칸은 `string&` 판(이것 · `inputText` · `drawHintField` · `drawAssetPathField`)을 쓴다. 검색창은 `drawSearchField`.
         * @details ImGui 의 크기 변경 콜백으로 `string` 자체를 버퍼로 쓰므로 길이 제한이 없다. `fixed_string<N>` 임시 버퍼에
         *          복사해 편집한 뒤 되쓰면 그 크기를 넘는 문자열이 잘려서 긴 대사의 뒷부분이 사라진다.
         * @param pLabel ImGui 라벨입니다. `##` 로 시작하면 라벨을 감추고, 보이는 부분이 있으면 칸 앞(왼쪽)에 흐린 이름표로 그립니다(ImGui 기본은 오른쪽).
         * @param text   편집 대상입니다. 값이 바뀔 때만 갱신됩니다.
         * @param width  칸 폭입니다. 기본은 부르는 쪽이 정한 폭을 그대로 쓴다(`EditorWidth::inherit`).
         */
        static bool drawTextField( const utf8* pLabel, string& text, EditorWidth width = EditorWidth::inherit() );
        /**
         * @brief 칸을 떠날 때 확정하는 글 칸입니다. 고친 뒤 떠난 프레임에, 글이 @p current 와 다를 때만 @p outCommitted 에 넣고 true 를 돌려준다.
         * @details 치는 동안의 글은 @p draft 가 든다(한 번에 하나만 치는 칸들이 초안 하나를 나눈다 — `EditorTextFieldDraft`). 치지 않는 칸은 늘 값을 보여
         *          Undo · 다른 편집이 바로 보이고, 넣기를 거절하면 칸이 값으로 돌아간다. 칸 id 는 @p pID 다(`drawTextField` 의 이름표).
         */
        static bool drawCommittedText( const utf8* pID, EditorTextFieldDraft& draft, string_view current, string& outCommitted, EditorWidth width = EditorWidth::fill() );
        /**
         * @brief 새 항목 이름을 치는 힌트 칸입니다(컨테이너 · 맵의 "추가" 칸). 칸을 떠난 프레임(Enter · 포커스 잃음)에 글이 비어 있지 않으면 @p outCommitted 에 넣고 true 를 돌려준다.
         * @details Esc 는 ImGui 가 글을 활성 전 값(빈 글)으로 되돌려 확정되지 않는다. 폭은 부르는 쪽이 앞서 정한다. 초안 규칙은 `drawCommittedText` 와 같다.
         */
        static bool drawCommittedHintText( WidgetID id, const utf8* pHint, EditorTextFieldDraft& draft, string& outCommitted );
        /**
         * @brief `drawTextField` 의 여러 줄 버전입니다(`PROPERTY( Multiline )`). 높이는 @p lineCount 줄만큼이고 폭은 남은 폭 전부입니다.
         * @param pHint 비어 있고 치는 중이 아닐 때 칸 안에 흐리게 보일 안내입니다(ImGui 여러 줄 칸에는 힌트가 없어 빈 상자만 남았다). nullptr 이면 없다.
         * @param flags 더할 `ImGuiInputTextFlags` 입니다(원문 편집의 탭 입력).
         */
        static bool drawTextFieldMultiline( const utf8* pLabel, string& text, uint32 lineCount = 4, const utf8* pHint = nullptr, int32 flags = 0 );
        /**
         * @brief 이름표를 칸 앞(왼쪽)에 둔 콤보를 엽니다. 열렸으면 범위 끝에서 닫힌다. 폭은 부르는 쪽이 `SetNextItemWidth` 로 정합니다(이름표 뒤 칸에 걸린다).
         * @details `ImGui::BeginCombo( "Name###id" )` 는 이름표를 오른쪽에 붙여 다음 칸의 이름처럼 읽혔다(Packaging "Client [v] Target Empty [v]"). id 는 @p pLabel 전체에서 뽑는다.
         *          @p pTextColor 가 있으면 이름표와 닫힌 칸의 글만 그 색으로 그린다(경고 · 오류 표시. 펼친 목록은 기본 색이다).
         */
        [[nodiscard]] static ScopedMenu beginCombo( const utf8* pLabel, const utf8* pPreview, int32 flags = 0, const Color* pTextColor = nullptr );
        /**
         * @brief @p listColumn 만큼 열을 세우고 머리 줄을 그린 표를 엽니다. 열렸으면 범위 끝에서 닫힌다. @p flags 는 `ImGuiTableFlags_` 값입니다.
         * @details 열 수를 따로 받지 않는다 — `BeginTable` 의 열 수와 `TableSetupColumn` 줄 수가 갈리면 ImGui 가 단언으로 멈춘다. 세로 스크롤 표는 머리 줄을 위에 고정한다(언리얼 `SHeaderRow`).
         */
        [[nodiscard]] static ScopedEditorTable beginHeaderTable( const utf8* pID, std::initializer_list<TableColumn> listColumn, int32 flags,
                                                                 const EditorSize& outerSize = EditorSize::inherit() );
        /** @brief 열 수가 데이터를 따라 열 목록을 실행 중에 모으는 표의 `beginHeaderTable` 입니다. */
        [[nodiscard]] static ScopedEditorTable beginHeaderTable( const utf8* pID, span<const TableColumn> listColumn, int32 flags, const EditorSize& outerSize );
        /**
         * @brief 머리 줄 없이 @p listColumn 만큼 열을 세운 표를 엽니다(나눔 표 · 키-값 표, 고정 칸이 다른 표). 열렸으면 범위 끝에서 닫힌다.
         * @details 머리 줄이 필요하면 부르는 쪽이 `TableSetupScrollFreeze` 뒤에 `TableHeadersRow` 를 부른다. 에디터 코드는 `ImGui::BeginTable` · `TableSetupColumn` 을 직접 부르지 못한다(린트 `code-patterns`(imgui_calls)).
         */
        [[nodiscard]] static ScopedEditorTable beginTable( const utf8* pID, std::initializer_list<TableColumn> listColumn, int32 flags,
                                                           const EditorSize& outerSize = EditorSize::inherit() );
        [[nodiscard]] static ScopedEditorTable beginTable( const utf8* pID, span<const TableColumn> listColumn, int32 flags, const EditorSize& outerSize );
        /** @brief 열 설정 없이 @p columnCount 열로 여는 표입니다(폭은 표의 크기 정하기를 따른다). 열 설정은 위 판들만 하므로 열 수와 설정 줄 수가 갈리지 않는다. */
        [[nodiscard]] static ScopedEditorTable beginTable( const utf8* pID, int32 columnCount, int32 flags, const EditorSize& outerSize = EditorSize::inherit() );

        // ------------------------------------------------------------------------------
        // ImGui 입력 위젯 — 에디터가 부르는 유일한 길이다(린트 `code-patterns`(imgui_calls) 가 ImGui 의 것을 막는다). id 는 숨은 id 형식이라 이름표를 오른쪽에 둘 수 없다.
        // 이름표는 앞에 따로 그린다(`drawPropertyRowLabel` · `drawInlineLabel`). 인자 · 기본값은 ImGui 1.92 의 같은 이름 함수와 같다(플래그는 `ImGui*Flags_` 값).
        // ------------------------------------------------------------------------------
        static constexpr int32 kImGuiDefaultPopupHeight = -1;  ///< 콤보가 펼치는 높이 — ImGui 기본(항목 8 개)
        static constexpr int32 kImGuiDefaultIntStepFast = 100; ///< `inputInt` 의 Ctrl 단계 — ImGui 기본

        using InputTextCallback = int ( * )( ImGuiInputTextCallbackData* pData );

        /** @brief 단계 단추(-, +)가 붙는 숫자 칸입니다. @p pMark 는 시나리오가 누를 레이블로, 글 칸 부분에 찍는다 — 부르는 쪽이 뒤에 찍으면 마지막 항목(단추 묶음)에 찍혀 클릭이 `+` 를 누른다. */
        static bool inputInt( WidgetID id, int32* pValue, int32 step = 1, int32 stepFast = kImGuiDefaultIntStepFast, int32 flags = 0, const utf8* pMark = nullptr );
        static bool inputInt2( WidgetID id, int32* pArrValue, int32 flags = 0 );
        static bool inputFloat( WidgetID id, float32* pValue, float32 step = 0.0f, float32 stepFast = 0.0f, const utf8* pFormat = "%.3f", int32 flags = 0, const utf8* pMark = nullptr );
        static bool inputFloat2( WidgetID id, float32* pArrValue, const utf8* pFormat = "%.3f", int32 flags = 0 );
        static bool inputFloat4( WidgetID id, float32* pArrValue, const utf8* pFormat = "%.3f", int32 flags = 0 );
        static bool inputScalar( WidgetID id, int32 dataType, void* pData, const void* pStep = nullptr, const void* pStepFast = nullptr, const utf8* pFormat = nullptr,
                                 int32 flags = 0, const utf8* pMark = nullptr );
        static bool inputScalarN( WidgetID id, int32 dataType, void* pData, int32 components, const void* pStep = nullptr, const void* pStepFast = nullptr,
                                  const utf8* pFormat = nullptr, int32 flags = 0 );
        static bool inputText( WidgetID id, utf8* pBuffer, size_t bufferSize, int32 flags = 0, InputTextCallback pfnCallback = nullptr, void* pUserData = nullptr );
        /** @brief @p text 자체를 버퍼로 쓰는 판입니다(크기 변경 콜백 — 길이 상한이 없다). 값을 되쓰는 칸은 이 판을 쓴다(`drawTextField` 의 까닭). */
        static bool inputText( WidgetID id, string& text, int32 flags = 0 );
        /** @brief @p text 자체를 버퍼로 쓰는 `inputTextMultiline` 입니다(`inputText( id, string& )` 와 같은 크기 변경 콜백이라 길이 상한이 없다). */
        static bool inputTextMultiline( WidgetID id, string& text, const EditorSize& size, int32 flags = 0 );
        static bool inputTextWithHint( WidgetID id, const utf8* pHint, utf8* pBuffer, size_t bufferSize, int32 flags = 0, InputTextCallback pfnCallback = nullptr,
                                       void* pUserData = nullptr );
        /** @brief @p text 자체를 버퍼로 쓰는 `inputTextWithHint` 입니다(`inputText( id, string& )` 와 같은 크기 변경 콜백이라 길이 상한이 없다). */
        static bool inputTextWithHint( WidgetID id, const utf8* pHint, string& text, int32 flags = 0 );
        /** @brief 이름 칸과 Save 단추 한 줄입니다(프리셋 저장). 이름이 빈 채 누르면 false 다. 저장에 성공하면 부르는 쪽이 @p inoutName 을 비운다. */
        static bool drawNameSaveRow( WidgetID id, const utf8* pHint, string& inoutName );
        static bool dragFloat( WidgetID id, float32* pValue, float32 speed = 1.0f, float32 minValue = 0.0f, float32 maxValue = 0.0f, const utf8* pFormat = "%.3f",
                               int32 flags = 0 );
        /**
         * @brief 시간 길이를 초로 끄는 칸입니다. 바뀐 프레임에만 나노초로 다시 담습니다. @p maxDuration 이 @p minDuration 보다 크면 그 범위로 자른다(같으면 범위가 없다).
         * @details 리플렉션 칸은 인스펙터가 칸 단위로 그린다(`DurationProperty`). 이것은 손으로 그리는 패널 · 메서드 인자의 칸이다.
         */
        static bool dragDuration( WidgetID id, Duration& value, Duration minDuration = Duration::zero(), Duration maxDuration = Duration::zero(), const utf8* pFormat = "%.3f s" );
        /**
         * @brief 빈 값이 뜻을 가지는 시간 길이 칸입니다. 앞의 "값 있음" 체크가 값을 만들고 비우며, 비었으면 @p pUnsetText 를 흐리게 보입니다.
         * @details 인스펙터의 optional 행(`PropertyGridViewModel` 의 `_bOptional`)과 같은 꼴이다. 음수 같은 표지 값으로 "적지 않음" 을 나타내지 않는다.
         */
        static bool dragOptionalDuration( WidgetID id, optional<Duration>& value, Duration minDuration, Duration maxDuration, const utf8* pUnsetText );
        static bool dragFloat2( WidgetID id, float32* pArrValue, float32 speed = 1.0f, float32 minValue = 0.0f, float32 maxValue = 0.0f, const utf8* pFormat = "%.3f",
                                int32 flags = 0 );
        static bool dragFloat3( WidgetID id, float32* pArrValue, float32 speed = 1.0f, float32 minValue = 0.0f, float32 maxValue = 0.0f, const utf8* pFormat = "%.3f",
                                int32 flags = 0 );
        static bool dragFloat4( WidgetID id, float32* pArrValue, float32 speed = 1.0f, float32 minValue = 0.0f, float32 maxValue = 0.0f, const utf8* pFormat = "%.3f",
                                int32 flags = 0 );
        static bool dragInt( WidgetID id, int32* pValue, float32 speed = 1.0f, int32 minValue = 0, int32 maxValue = 0, const utf8* pFormat = "%d", int32 flags = 0 );
        static bool dragScalar( WidgetID id, int32 dataType, void* pData, float32 speed = 1.0f, const void* pMin = nullptr, const void* pMax = nullptr,
                                const utf8* pFormat = nullptr, int32 flags = 0 );
        static bool dragScalarN( WidgetID id, int32 dataType, void* pData, int32 components, float32 speed = 1.0f, const void* pMin = nullptr, const void* pMax = nullptr,
                                 const utf8* pFormat = nullptr, int32 flags = 0 );
        static bool sliderFloat( WidgetID id, float32* pValue, float32 minValue, float32 maxValue, const utf8* pFormat = "%.3f", int32 flags = 0 );
        static bool sliderInt( WidgetID id, int32* pValue, int32 minValue, int32 maxValue, const utf8* pFormat = "%d", int32 flags = 0 );
        static bool sliderScalar( WidgetID id, int32 dataType, void* pData, const void* pMin, const void* pMax, const utf8* pFormat = nullptr, int32 flags = 0 );
        static bool vSliderFloat( WidgetID id, const EditorSize& size, float32* pValue, float32 minValue, float32 maxValue, const utf8* pFormat = "%.3f", int32 flags = 0 );
        static bool combo( WidgetID id, int32* pCurrent, const utf8* const* arrItem, int32 itemCount, int32 popupMaxHeightInItems = kImGuiDefaultPopupHeight );
        static bool combo( WidgetID id, int32* pCurrent, const utf8* pItemsSeparatedByZeros, int32 popupMaxHeightInItems = kImGuiDefaultPopupHeight );
        /**
         * @brief 리플렉션 열거형(`ENUM()`) 값 하나를 콤보로 고릅니다. 고르면 @p inoutValue 를 바꾸고 true 입니다.
         * @details 선택지는 선언 순서의 열거자이고 `Count` 표식과 `ENUMERATOR( Hidden )` 은 뺀다. 이름은 `findEnumLabel` 이 정해 인스펙터 행과 같다.
         *          패널이 열거자 옆에 이름 배열을 손으로 두면 열거자를 더하거나 순서를 바꿀 때 이름이 어긋난다. 열거 정보가 없으면 칸 대신 그 사실을 흐리게 보이고 false 다.
         */
        static bool comboEnum( WidgetID id, const EnumInfo* pInfo, int64& inoutValue );
        template <typename E>
        static bool comboEnum( WidgetID id, E& inoutValue )
        {
            int64 value = static_cast<int64>( inoutValue );
            if ( comboEnum( id, EnumNameCache::findEnumInfo<E>(), value ) == false )
                return false;
            inoutValue = static_cast<E>( value );
            return true;
        }
        /** @brief 지금 값이 어느 열거자도 아닐 수 있는 칸입니다(슬롯 값에서 거꾸로 찾은 프리셋). 비어 있으면 모르는 값으로 보이고, 고르면 채우고 true 입니다. */
        template <typename E>
        static bool comboEnum( WidgetID id, optional<E>& inoutValue )
        {
            // 빈 값은 어느 열거자와도 같지 않은 수로 넘긴다 — 선택지에 표시가 붙지 않고 미리 보기 글이 모르는 값이 된다.
            int64 value = inoutValue.has_value() ? static_cast<int64>( *inoutValue ) : std::numeric_limits<int64>::min();
            if ( comboEnum( id, EnumNameCache::findEnumInfo<E>(), value ) == false )
                return false;
            inoutValue = static_cast<E>( value );
            return true;
        }
        /**
         * @brief 이름 @p count 개 가운데 번호 하나를 고르는 콤보입니다. @p getName 이 번호의 이름을 돌려줍니다. 다른 번호를 고르면 @p inoutIndex 를 바꾸고 true 입니다.
         * @details 너비는 부르는 쪽이 앞에서 정한다. 이름이 겹쳐도 항목마다 id 가 갈리도록 번호로 id 범위를 연다.
         */
        template <typename GetName>
        static bool comboIndex( const utf8* pLabel, const utf8* pPreview, uint32 count, GetName&& getName, uint32& inoutIndex )
        {
            const ScopedMenu combo = beginCombo( pLabel, pPreview );
            if ( combo.isOpen() == false )
                return false;
            const uint32 before = inoutIndex;
            for ( uint32 index = 0; index < count; ++index )
            {
                const ScopedEditorID idScope( static_cast<int32>( index ) );
                if ( drawSelectable( { getName( index ), index == inoutIndex } ) )
                    inoutIndex = index;
            }
            return inoutIndex != before;
        }
        /** @brief 열거자 @p value 의 선택지 이름입니다. 표시 이름(`ENUMERATOR( DisplayName = … )`)이 있으면 현지화한 글, 없으면 열거자 이름이다. 모르는 값은 `"Unknown"` 이다. */
        static const utf8* findEnumLabel( const EnumInfo* pInfo, int64 value );
        static bool        colorEdit3( WidgetID id, float32* pArrColor, int32 flags = 0 );
        static bool        colorEdit4( WidgetID id, float32* pArrColor, int32 flags = 0 );
        /** @brief 목록 상자를 엽니다. 열렸으면 범위 끝에서 닫힌다. */
        [[nodiscard]] static ScopedMenu beginListBox( WidgetID id, const EditorSize& size );

        // ------------------------------------------------------------------------------
        // 크기를 받는 ImGui 그리기. 위젯 밖은 이 판만 부른다(code-patterns `_imguiSize`). 크기가 `EditorSize` 라 배율 없는 리터럴이 들어오지 않는다.
        // ------------------------------------------------------------------------------
        /** @brief 진행 막대입니다. @p pOverlay 가 nullptr 이면 백분율을 보인다. */
        static void progressBar( float32 fraction, const EditorSize& size, const utf8* pOverlay = nullptr );
        /** @brief 꺾은선 그래프입니다. 값은 @p offset 부터 돌아 읽는다(고리 버퍼). */
        static void plotLines( const utf8* pLabel, const float32* pValues, int32 count, int32 offset, const utf8* pOverlay, float32 minValue, float32 maxValue, const EditorSize& size );
        /** @brief 막대 그래프입니다. 인자는 `plotLines` 와 같다. */
        static void plotHistogram( const utf8* pLabel, const float32* pValues, int32 count, int32 offset, const utf8* pOverlay, float32 minValue, float32 maxValue, const EditorSize& size );
        /** @brief 아무것도 그리지 않고 @p size 만큼 자리를 차지합니다. */
        static void dummy( const EditorSize& size );
        /** @brief 보이지 않는 맞힘 영역(캔버스 · 손잡이)입니다. 눌렸으면 true 입니다. @p flags 는 `ImGuiButtonFlags_` 값이다. */
        static bool invisibleButton( const utf8* pID, const EditorSize& size, int32 flags = 0 );
        /** @brief 텍스처 전체를 @p size 로 그립니다. */
        static void image( const void* pTextureID, const EditorSize& size );
        /** @brief 텍스처의 @p uvRect(x, y 는 시작, z, w 는 폭 · 높이) 부분을 @p size 로 그립니다. */
        static void image( const void* pTextureID, const EditorSize& size, const float4& uvRect );

        /** @brief 힌트 글 입력 칸 하나의 결과입니다. */
        struct HintFieldResult
        {
            bool _bChanged{ SW_FALSE };           ///< 이번 프레임에 글이 바뀌었다(끌어 놓기 포함)
            bool _bSubmitted{ SW_FALSE };         ///< Enter 로 냈다(`bSubmitOnEnter` 일 때만)
            bool _bDeactivatedAfterEdit{ false }; ///< 고친 뒤 칸을 떠났거나 끌어 놓았다(그때 적용하는 칸)
        };
        /**
         * @brief 힌트가 있는 한 줄 입력 칸을 그립니다(검색 팝업 · 새 경로 · 주소). 폭은 부르는 쪽이 `SetNextItemWidth` 로 정합니다.
         * @details @p pMark 가 있으면 입력 칸 자리에 자체 시험 표시(`EditorAutomationTags::record`)를 남긴다 — 위젯이 단추를 덧붙여도 표시가 칸에 붙는다.
         *          패널마다 `InputTextWithHint` 와 표시를 손으로 이으면 표시가 다른 항목에 붙거나 Enter 판정이 갈렸다.
         */
        template <uint32 N>
        static HintFieldResult drawHintField( const utf8* pID, fixed_string<N>& str, const utf8* pHint, const utf8* pMark, bool bSubmitOnEnter = false )
        {
            return drawHintField( pID, str.data(), str.capacity(), pHint, pMark, bSubmitOnEnter );
        }
        /** @brief @p text 자체를 버퍼로 쓰는 판입니다(길이 상한이 없다). 있는 값을 고치는 칸(이름 바꾸기)은 이 판을 쓴다. */
        static HintFieldResult drawHintField( const utf8* pID, string& text, const utf8* pHint, const utf8* pMark, bool bSubmitOnEnter = false );
        /**
         * @brief 에셋 id 를 치거나 콘텐츠 브라우저에서 끌어 놓는 경로 칸입니다(`drawHintField` + 끌어 놓기). @p pExpectedExt 에 맞는 애셋만 받습니다(`drawAssetSlot` 과 같은 거르개).
         * @details 끌어 놓기만 받는 `drawAssetSlot` 과 달리 글로 칠 수 있다 — 시나리오가 경로를 치는 칸(골격 · 미리보기 프리팹 · 클립)이 쓴다.
         *          칸 앞에 그 에셋의 종류 아이콘을 둔다(`drawAssetTypeIcon`). 아이콘과 칸을 합친 폭이 부르는 쪽이 건 다음 항목 폭이다.
         *          @p text 자체를 버퍼로 써서 길이 상한이 없다. 고정 버퍼 판은 두지 않는다(긴 경로 · 끌어 놓은 경로가 잘리거나 버려졌다).
         *          @p bSubmitOnEnter 면 Enter 와 끌어 놓기가 `_bSubmitted` 를 켠다. 칸을 떠나도 적용하지 않는 임시 칸(소켓 미리보기 메시)이 쓴다.
         */
        static HintFieldResult drawAssetPathField( const utf8* pID, string& text, const utf8* pHint, const utf8* pExpectedExt, const utf8* pMark, bool bSubmitOnEnter = false );
        /**
         * @brief @p path 의 고치는 글 칸을 그립니다. 사용자가 칸을 떠나거나 Enter 를 눌러 글이 확정 경로로 바뀌었을 때만 true 입니다.
         * @details 확정을 거절하면(`EditableAssetPath::commit`) 글은 남겨 사용자가 고치게 하고 로그로 이유를 알린다. 칸을 고치지 않는 동안은 확정 경로를 보인다.
         * @param width 칸 폭입니다(`drawTextField` 와 같다).
         */
        [[nodiscard]] static bool drawEditableAssetPath( const utf8* pID, EditableAssetPath& path, EditorWidth width );

        /**
         * @brief 에셋 경로 칸 앞에 그 에셋의 종류 아이콘을 종류 색으로 그리고(빈 경로 · 모르는 종류는 흐린 파일 아이콘), 바로 뒤에 그릴 입력 칸의 폭을 아이콘 몫만큼 줄여 겁니다.
         * @details 경로를 읽지 않아도 무슨 에셋인지 보이게 한다(언리얼 에셋 칸의 썸네일 자리). 부르는 쪽이 건 다음 항목 폭(없으면 기본 폭)을 아이콘과 입력 칸이 나눠 쓰므로 그 줄의 다른 항목 자리는 그대로다.
         *          입력 칸 폭은 이것을 부르기 전에 건다. `drawAssetPathField` 가 부르므로 그 칸을 쓰는 창은 부르지 않는다 — 입력 칸을 직접 그리는 쪽(속성 칸)만 부른다.
         */
        static void drawAssetTypeIcon( string_view assetPath );
        /** @brief 아는 종류의 아이콘(`drawAssetTypeIcon` — 빈 경로 · 모르는 종류의 파일 아이콘은 세지 않는다)을 이번 프레임이나 지난 프레임에 그렸으면 true 입니다. 자동화 시나리오의 감시 값 `Editor.AssetTypeIconShown` 이 씁니다. */
        static bool wasAssetTypeIconDrawnRecently();

        /**
         * @brief 애셋 경로 표시, 드래그앤드롭 수신(Payload), 클리어/찾아보기 버튼을 지원하는 애셋 슬롯을 그립니다.
         * @details 돌아온 뒤의 "마지막 항목" 은 슬롯이다 — 뒤의 자체 시험 표시 · 툴팁이 지우기 단추가 아니라 슬롯에 붙는다.
         * @param pExpectedExt 받을 확장자 목록입니다. 쉼표 또는 공백으로 나눕니다(`".png,.jpg,.tga"`). nullptr 이나 빈 문자열이면 모두 받습니다(`EditorInputGUI::DropTargetDesc::_pAssetExtensions`).
         */
        static bool drawAssetSlot( const utf8* pLabel, string& assetPath, const utf8* pExpectedExt = nullptr );

        /**
         * @brief 실수 @p count 개(1..4)를 이름표 @p pLabel 의 끌기 칸 하나로 고칩니다. @p bColor 면 넷을 색 칸으로 고친다(머티리얼 창 · 머티리얼 그래프 창의 값 줄).
         * @param minValue 하나짜리 값의 범위입니다. @p minValue < @p maxValue 면 슬라이더다.
         */
        static bool drawFloatsRow( const utf8* pLabel, WidgetID id, float32 ( &inoutArrValue )[4], uint32 count, bool bColor, float32 minValue = 0.0f, float32 maxValue = 0.0f );

        /**
         * @brief 애셋 끌기가 진행 중이면 그 상대 경로를 @p outPath 에 담고 true 입니다(놓을 자리를 열지 않는다).
         * @details 받는 쪽이 모델의 종류 검사(`AssetRef<T>` 의 대상 종류 등)로 거른 뒤에만 `EditorInputGUI::acceptDrop` 을 부르게 하는 입구다(R11).
         */
        [[nodiscard]] static bool peekAssetDrag( string& outPath );

        /**
         * @brief 기본값으로 되돌릴 수 있는 값 칸 묶음을 엽니다(R10 — 휠클릭 = 기본값). 칸을 그린 뒤 범위의 `finishResetToDefaultGroup` 으로 닫고 휠클릭을 읽는다.
         * @details 칸이 위젯 여럿(벡터 축 · 단추 달린 경로 칸)이어도 묶음 하나가 휠클릭 자리다. 안에서 펼친 트리 노드를 열어 둔 채 닫지 않는다(묶음이 들여쓰기를 되돌린다).
         *          쓰는 꼴: `ScopedEditorChrome resetGroup = EditorWidgets::beginResetToDefaultGroup(); … const bool bReset = resetGroup.finishResetToDefaultGroup( bDiffers, bHovered );`.
         *          닫기 전에 일찍 돌아가면 범위가 묶음만 닫는다.
         */
        [[nodiscard]] static ScopedEditorChrome beginResetToDefaultGroup();

        /**
         * @brief 검색 결과 목록에서 Up/Down 으로 선택을 움직입니다. Enter 면 true 입니다.
         */
        static bool updateListSelection( ListSelection& selection, int32 itemCount, bool bRepeat = true );

        /**
         * @brief 열릴 때마다 호스트(주) 뷰포트 가운데에 뜨는 자동 크기 모달을 시작합니다. 에디터의 모달은 `ImGui::BeginPopupModal` 대신 이것을 씁니다.
         * @details ImGui 의 기본 위치는 창 이름마다 처음 한 번만 가운데라서, 창 크기가 바뀐 뒤 다시 열면 옛 위치(작아진 창의 오른쪽 아래 가장자리)에 붙는다.
         *          돌려준 범위가 열렸으면 안을 그리고, 범위 끝에서 닫힌다.
         */
        [[nodiscard]] static ScopedEditorPopup beginCenteredModal( const utf8* pPopupID );

        /**
         * @brief Save / Don't Save / Cancel 모달을 그립니다. 닫혀 있으면 엽니다(부르는 동안 확인을 기다리는 것이다). 버튼이 눌리기 전에는 None 입니다.
         */
        static EditorUnsavedChoice drawUnsavedChangesModal( const utf8* pPopupID, const utf8* pMessage );

        /** @brief 확인 · 취소 줄 하나의 글과 자동화 표지입니다. */
        struct ConfirmCancelDesc
        {
            const utf8* _pConfirmLabel   = nullptr; ///< 확인 단추 글(현지화 키)
            const utf8* _pConfirmMark    = nullptr; ///< 확인 단추 표지. 없으면 남기지 않는다
            const utf8* _pCancelMark     = nullptr; ///< 취소 단추 표지. 없으면 남기지 않는다
            bool        _bConfirmEnabled = true;    ///< false 면 확인 단추가 꺼지고 확인 키도 받지 않는다
            bool        _bConfirmByKey   = false;   ///< 부르는 쪽이 읽은 확인 키(입력 칸의 Enter)
        };
        /**
         * @brief 열린 모달 안에 확인 단추 · 취소 단추를 그리고 ESC 를 취소로 받습니다. 아직 고르지 않았으면 빈 값입니다. 고른 것이 있으면 팝업을 닫습니다.
         * @details 모달마다 단추 · 표지 · ESC · 닫기를 손으로 맞추면 ESC 를 받는 창과 안 받는 창이 갈린다(유니티 · 언리얼 대화 상자는 ESC 가 늘 취소다).
         */
        static optional<ConfirmDialogResult> drawConfirmCancel( const ConfirmCancelDesc& desc );

        /**
         * @brief 직전에 그린 UI 항목 위에 포인터가 머물면(짧은 지연) 툴팁을 그립니다. 막힌 항목에도 뜹니다.
         * @details 단추 · 토글 툴팁과 같은 판정 · 줄바꿈 폭이다. 여러 줄 · 꾸민 툴팁은 `EditorInputGUI::beginItemTooltip` 범위 안에 그린다.
         * @param shortcut 아래에 흐리게 붙일 단축키. 명령 팔레트의 결과 줄처럼 desc 로 그리지 않는 항목이 쓴다(단추 · 토글은 desc 의 `_shortcut`)
         */
        static void drawTooltip( const utf8* pText, const EditorButtonShortcut& shortcut = EditorButtonShortcut{} );
        /** @brief 직전 항목 위에 포인터가 머물러 툴팁을 띄울 때(`drawTooltip` 과 같은 판정)면 true 입니다. 글이 비싼 항목은 `if ( isTooltipHovered() ) showTooltip( 글 )` 로 호버 때만 글을 짓는다. */
        [[nodiscard]] static bool isTooltipHovered();
        /** @brief 호버 판정 없이 이번 프레임에 글 툴팁을 띄웁니다. 캔버스처럼 부르는 쪽이 자리를 직접 판정할 때 씁니다(`ImGui::SetTooltip` 자리). */
        static void showTooltip( string_view text );
        /** @brief 툴팁 글이 줄을 바꾸는 폭입니다(테마 `Layout.TooltipWrapEm`). 툴팁을 직접 꾸미는 쪽도 이것을 `ScopedEditorStyle` 에 넘겨 모든 에디터 툴팁이 같은 폭이다. */
        [[nodiscard]] static EditorStyleTextWrap makeTooltipWrap();

        /**
         * @brief 물음표 '(?)' 도움말 마커를 표시하고 호버 시 툴팁을 띄웁니다.
         */
        static void drawHelpMarker( const utf8* pDesc );

        /**
         * @brief 에디터 체크 상자 · 라디오 단추의 한 입구입니다. 체크 상자는 값이 바뀌었을 때, 라디오는 눌렸을 때 true 이고 막힌 토글은 늘 false 입니다.
         * @details 툴팁 · 막힘 까닭은 `drawButton` 과 같은 길로 그린다. 린트 `code-patterns`(imgui_calls) 가 원시 `Checkbox` · `RadioButton` 을 막는다.
         */
        static bool drawToggle( const ToggleDesc& desc );
        /**
         * @brief 체크 상자가 `SW_TRUE` · `SW_FALSE` 칸(`uint8`)을 뒤집는 판입니다. ImGui 가 `bool*` 만 받아 `bool` 로 두던 멤버가 이 판으로 플래그 칸이 된다.
         * @details @p desc 의 `_pValue` 는 이 함수가 채운다. 바뀌었을 때만 칸을 쓴다.
         */
        static bool drawToggle( ToggleDesc desc, uint8& inoutFlag )
        {
            bool bValue         = inoutFlag != SW_FALSE;
            desc._pValue        = &bValue;
            const bool bChanged = drawToggle( desc );
            if ( bChanged )
                inoutFlag = bValue ? SW_TRUE : SW_FALSE;
            return bChanged;
        }
        /**
         * @brief 목록 · 콤보 · 표의 선택 행 하나의 입구입니다. 눌렸으면 true 이고, 막힌 행(`_pDisabledReason`)은 늘 false 입니다. 선택 상태는 부르는 쪽이 바꿉니다.
         * @details 언리얼 SListView 의 행, Godot ItemList 항목 자리다. 막힘 까닭과 단축키 툴팁은 `drawButton` 과 같은 규칙이라 행마다 따로 맞추지 않는다.
         */
        static bool drawSelectable( const SelectableDesc& desc );
        /**
         * @brief 메뉴 · 팝업 안의 항목 하나의 입구입니다. 눌렸으면 true 이고, 막힌 항목은 늘 false 입니다. 체크 상태는 부르는 쪽이 바꿉니다.
         * @details 명령 메뉴는 `EditorCommandGUI::drawCommandMenuItem` 이 이름표 · 켜짐 · 단축키를 명령에서 읽어 이것을 부른다.
         */
        static bool drawMenuItem( const MenuItemDesc& desc );
        /**
         * @brief 트리 노드 · 접는 머리의 한 입구입니다. 돌려준 범위가 열림을 알리고, 깊이를 넣었으면 범위 끝에서 뺍니다.
         * @details 툴팁 · 막힘 까닭은 `drawButton` 과 같은 길로 그린다. 끌어 놓기는 받지 않는다. 노드가 마지막 항목이므로 부르는 쪽이 바로 뒤에 `EditorInputGUI::acceptDrop` 을 부른다.
         */
        [[nodiscard]] static ScopedEditorTreeNode drawTreeNode( const TreeNodeDesc& desc );
        /**
         * @brief 그리지 않고 열린 노드의 깊이만 넣습니다. 화면 밖 가상 행(보이는 행의 조상)이 쓴다.
         * @details id 는 `drawTreeNode` 가 이름표 @p pLabel 로 만드는 것과 같아, 그 아래 보이는 자식 행의 id 가 노드를 그렸을 때와 같다.
         */
        [[nodiscard]] static ScopedEditorTreeNode pushHiddenTreeNode( const utf8* pLabel );
        /**
         * @brief 하위 메뉴 하나를 엽니다. 돌려준 범위가 열렸으면 항목을 그리고, 범위 끝에서 닫힙니다.
         * @param pDisabledReason nullptr 가 아니면 메뉴를 막는다. 글이 있으면 툴팁으로 보인다.
         */
        [[nodiscard]] static ScopedMenu beginMenu( const utf8* pLabel, const utf8* pDisabledReason = nullptr );
        /** @brief 주 창 맨 위의 메뉴 막대를 엽니다(`ImGui::BeginMainMenuBar` 자리). 열렸으면 범위 끝에서 닫힌다. */
        [[nodiscard]] static ScopedMenu beginMainMenuBar();
        /**
         * @brief 자식 창(스크롤 영역 · 칸막이 띠) 하나를 엽니다. 돌려준 범위가 보이는지 알리고, 범위 끝에서 늘 닫힙니다.
         * @param size 크기입니다. 남은 영역을 채우려면 `EditorSize::inherit()` 입니다. @param childFlags `ImGuiChildFlags_` 값입니다. @param windowFlags `ImGuiWindowFlags_` 값입니다.
         */
        [[nodiscard]] static ScopedEditorChild beginChild( const utf8* pID, const EditorSize& size, int32 childFlags = 0, int32 windowFlags = 0 );
        /**
         * @brief 탭 막대를 엽니다. 열렸으면 안에서 `beginTabItem` 을 부르고, 범위 끝에서 `EndTabBar` 합니다.
         * @param flags `ImGuiTabBarFlags_` 값
         */
        [[nodiscard]] static ScopedTab beginTabBar( const utf8* pID, int32 flags = 0 );
        /**
         * @brief 탭 하나를 엽니다. 열렸으면(고른 탭) 내용을 그리고, 범위 끝에서 `EndTabItem` 합니다.
         * @param flags `ImGuiTabItemFlags_` 값
         */
        [[nodiscard]] static ScopedTab beginTabItem( const utf8* pLabel, int32 flags = 0 );
        /** @brief 인스펙터 패널의 공통 간격 · 둥글기를 범위 동안 씁니다. */
        [[nodiscard]] static ScopedEditorStyle pushInspectorStyle();

    private:
        // 0건 안내 기록은 `EditorWidgetStateSubsystem` 이 든다.
        /** @brief 0건 안내를 한 번 그렸다고 적습니다. @p filteredFrame 은 검색어가 있을 때 그 ImGui 프레임이고, 없으면 0 입니다. */
        static void recordNoSearchResultHint( uint32 filteredFrame );
        /** @brief 검색어가 있는 0건 안내를 마지막으로 그린 ImGui 프레임입니다(0 = 그린 적 없음). */
        static uint32 getFilteredNoResultHintFrame();
        /** @brief 큰 그림을 곁들인 빈 상태 안내를 창 @p windowID 안에 그린 ImGui 프레임 @p frame 을 적습니다. */
        static void recordEmptyStateIcon( uint32 windowID, uint32 frame );
        /** @brief 큰 그림을 곁들인 빈 상태 안내를 창 @p windowID 안에 마지막으로 그린 ImGui 프레임입니다(0 = 그린 적 없음). */
        static uint32 getEmptyStateIconFrame( uint32 windowID );
        /** @brief 아는 에셋 종류의 아이콘을 그린 ImGui 프레임 @p frame 을 적습니다. */
        static void recordAssetTypeIcon( uint32 frame );
        /** @brief 아는 에셋 종류의 아이콘을 마지막으로 그린 ImGui 프레임입니다(0 = 그린 적 없음). */
        static uint32 getAssetTypeIconFrame();
        /** @brief 검색어 @p filter 의 0건 안내 글입니다. 검색어와 글 판이 그대로인 동안 다시 포맷하지 않는다. 다음 호출까지 유효합니다. */
        static const string& findNoSearchResultText( string_view filter );
        /** @brief `fixed_string` 판 `drawFilterBar` · `drawSearchField` · `drawHintField` 의 몸통입니다. 밖에서는 버퍼와 크기를 따로 넘기지 않는다. */
        static bool            drawFilterBar( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, uint32 visible, uint32 total, const utf8* pUnit, const utf8* pMark );
        static bool            drawSearchField( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, EditorWidth width, bool bShowClear, const utf8* pMark );
        static HintFieldResult drawHintField( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, const utf8* pMark, bool bSubmitOnEnter );
    };

    /**
     * @class ScopedTab
     * @brief `EditorWidgets::beginTabBar` · `beginTabItem` 이 돌려주는 범위입니다. 열렸을 때만 범위 끝에서 `EndTabBar` · `EndTabItem` 합니다.
     * @details ImGui 는 `BeginTabBar` · `BeginTabItem` 이 true 일 때만 짝을 부르게 한다(어긋나면 단언). 쓰는 꼴은 `EditorWidgets::ScopedMenu` 와 같다:
     *          `if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( pLabel ) )`.
     */
    class SW_EDITOR_API EditorWidgets::ScopedTab
    {
    public:
        ScopedTab( const ScopedTab& )            = delete;
        ScopedTab& operator=( const ScopedTab& ) = delete;
        ~ScopedTab();

        [[nodiscard]] bool isOpen() const& { return _bOpen != 0; }
        bool               isOpen() const&& = delete;
        explicit           operator bool() const& { return _bOpen != 0; }
        explicit           operator bool() const&& = delete;

    private:
        friend class EditorWidgets;
        ScopedTab( bool bOpen, bool bItem )
            : _bOpen{ bOpen ? SW_TRUE : SW_FALSE }
            , _bItem{ bItem ? SW_TRUE : SW_FALSE }
        {
        }

    private:
        uint8 _bOpen : 1;
        uint8 _bItem : 1; ///< 탭 하나(`EndTabItem`). 아니면 탭 막대(`EndTabBar`)
    };

    /**
     * @class ScopedEditorChild
     * @brief `EditorWidgets::beginChild` 가 돌려주는 자식 창 범위입니다. 범위 끝에서 늘 `EndChild` 합니다.
     * @details ImGui 는 `BeginChild` 의 반환값과 상관없이 `EndChild` 를 부르게 한다(팝업 · 메뉴와 반대). 보이지 않으면 안을 그리지 않아도 된다:
     *          `if ( const ScopedEditorChild child = EditorWidgets::beginChild( pID, size ) )`. 열림은 이름 붙은 변수로만 읽는다.
     */
    class SW_EDITOR_API ScopedEditorChild
    {
    public:
        ScopedEditorChild( const ScopedEditorChild& )            = delete;
        ScopedEditorChild& operator=( const ScopedEditorChild& ) = delete;
        ~ScopedEditorChild();

        [[nodiscard]] bool isVisible() const& { return _bVisible != 0; }
        bool               isVisible() const&& = delete;
        explicit           operator bool() const& { return _bVisible != 0; }
        explicit           operator bool() const&& = delete;

    private:
        friend class EditorWidgets;
        explicit ScopedEditorChild( bool bVisible )
            : _bVisible{ bVisible ? SW_TRUE : SW_FALSE }
        {
        }

    private:
        uint8 _bVisible : 1;
    };

    /**
     * @brief `ScopedEditorStyle` 가 바꿀 스타일 값 하나입니다. 값이 하나면 float 칸, 둘이면 ImVec2 칸이다(ImGui 가 칸 종류가 다르면 단언한다).
     * @details 크기 · 여백 · 간격 · 둥글기 · 테두리 같은 px 값은 `EditorPx` 로 받고 만들 때 DPI 배율을 곱한다. 맨 float 는 받지 않는다.
     *          ImGui 기본 스타일에는 배율이 곱해져 있어서, 넣는 값만 96 DPI 숫자이면 높은 DPI 에서 그 자리만 작아진다.
     */
    struct EditorStyleVar
    {
        int32   _index; ///< `ImGuiStyleVar_` 값
        float32 _x;     ///< 화면 px(배율을 곱한 값)
        float32 _y;
        uint8   _bVec2 : 1;

        EditorStyleVar( int32 index, const EditorPx& value )
            : EditorStyleVar( index, value.toScreen(), 0.0f, SW_FALSE )
        {
        }
        EditorStyleVar( int32 index, const EditorPx& x, const EditorPx& y )
            : EditorStyleVar( index, x.toScreen(), y.toScreen(), SW_TRUE )
        {
        }

    private:
        EditorStyleVar( int32 index, float32 x, float32 y, uint8 bVec2 )
            : _index{ index }
            , _x{ x }
            , _y{ y }
            , _bVec2{ bVec2 }
        {
        }
    };

    /** @brief `ScopedEditorStyle` 가 바꿀 글꼴입니다(`ImGui::PushFont` 의 글꼴과 기준 크기). 고정폭 글꼴은 `EditorFontSetup::getMonoFont` 가 준다. */
    struct EditorStyleFont
    {
        ImFont* _pFont;
        float32 _size;
    };

    /** @brief `ScopedEditorStyle` 가 바꿀 글 줄바꿈 위치입니다(창 안 x, `ImGui::PushTextWrapPos`). 0 이면 창 · 열 끝에서 바꾼다. */
    struct EditorStyleTextWrap
    {
        float32 _wrapPositionX;
    };

    /**
     * @class ScopedEditorStyle
     * @brief ImGui 스타일 색 · 값 · 글꼴 · 줄바꿈 위치를 범위 동안 바꾸고, 범위 끝에서 넣은 개수만큼 되돌립니다. 에디터의 `PushStyleColor` · `PushStyleVar` · `PushFont` · `PushTextWrapPos` 입구입니다.
     * @details `PopStyleColor( n )` 의 n 을 손으로 세면 넣은 수와 어긋나 ImGui 가 단언으로 멈추거나 다른 위젯 색이 샜다. 개수는 범위가 든다.
     *          쓰는 꼴: `const ScopedEditorStyle style{ { ImGuiCol_Text, color }, { ImGuiCol_Border, border } };`, 값은 `{ { ImGuiStyleVar_ItemSpacing, EditorPx{ 4.0f }, EditorPx{ 2.0f } } }`.
     *          색과 값을 함께 바꾸면 `ScopedEditorStyle style( { 색… }, { 값… } )`. 글꼴은 `const ScopedEditorStyle mono( EditorSubsystem::getInEditorScope<const EditorFontSetup>().getMonoFont() );`.
     *          조건에 따라 넣는 것은 빈 범위에 `push` 한다. 힙을 쓰지 않는다. 창 하나에만 걸 값(창 여백 · 테두리)은 `ImGui::Begin` 바로 뒤에 범위가 끝나게 블록으로 감싼다.
     */
    class SW_EDITOR_API ScopedEditorStyle
    {
    public:
        /** @brief `ScopedEditorStyle` 가 바꿀 색 하나입니다(`ImGuiCol_` 자리와 색). */
        struct ColorValue
        {
            int32 _index{ 0 }; ///< `ImGuiCol_` 값
            Color _color;
        };

        ScopedEditorStyle() = default;
        ScopedEditorStyle( std::initializer_list<ColorValue> listColor );
        ScopedEditorStyle( std::initializer_list<EditorStyleVar> listVar );
        ScopedEditorStyle( std::initializer_list<ColorValue> listColor, std::initializer_list<EditorStyleVar> listVar );
        explicit ScopedEditorStyle( const EditorStyleFont& font );
        explicit ScopedEditorStyle( const EditorStyleTextWrap& wrap );
        ScopedEditorStyle( const ScopedEditorStyle& )            = delete;
        ScopedEditorStyle& operator=( const ScopedEditorStyle& ) = delete;
        ~ScopedEditorStyle();

        void push( const ColorValue& color );
        void push( const EditorStyleVar& var );

        /** @brief `pushDetached` 가 넣은 개수입니다. `popDetached` 에 그대로 넘긴다. */
        struct Pushed
        {
            uint8 _colorCount = 0;
            uint8 _varCount   = 0;
        };
        /**
         * @brief 열고 닫는 곳이 다른 구간(`ScopedEditorChrome` 가 드는 오버레이 · 도구줄 스타일)용입니다. 범위 없이 넣고, 넣은 개수를 돌려줍니다.
         * @details 개수는 손으로 세지 않고 돌려받은 값을 짝 함수까지 들고 가 `popDetached` 에 넘긴다. 한 함수 안에서 끝나는 구간은 범위를 쓴다.
         */
        [[nodiscard]] static Pushed pushDetached( std::initializer_list<ColorValue> listColor, std::initializer_list<EditorStyleVar> listVar = {} );
        static void                 popDetached( const Pushed& pushed );
        /** @brief 조건에 따라 `push` 한 범위를 떼어 냅니다. 범위가 사라져도 되돌리지 않고, 돌려받은 개수를 `popDetached` 에 넘긴다. 글꼴 · 줄바꿈을 넣은 범위는 떼지 못한다. */
        [[nodiscard]] Pushed detach();

    private:
        void push( const EditorStyleFont& font );
        void push( const EditorStyleTextWrap& wrap );

    private:
        uint8 _colorCount = 0;
        uint8 _varCount   = 0;
        uint8 _fontCount  = 0;
        uint8 _wrapCount  = 0;
    };
} // namespace sw::editor
