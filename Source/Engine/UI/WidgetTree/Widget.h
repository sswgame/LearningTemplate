/**
 * @file Widget.h
 * @brief 런타임 UI 의 노드 하나를 정의합니다. 이름, 보임, 사용 여부, 불투명도, 렌더 변환, 무효화, 이벤트 가상 함수를 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"
#include "Engine/UI/WidgetTree/WidgetNavigation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class CursorShape : uint8; ///< 값 칸 · optional 로만 든다(Engine/Platform/Window/CursorShape.h — 헤더 포함 상한)
    enum class UIStyleField : uint8;

    struct AccessibleInfo;
    struct PropertyInfo;
    struct TypeInfo;
    struct UIComputedStyle;
    struct UILayoutContext;
    struct UIPaintContext;
    struct UIStyleTransitionState;
    struct WidgetPaintCache;
    struct WidgetStyle;

    class CanvasPainter;
    class PanelWidget;
    class PropertyName;
    class UIOwnStyle;
    class UISubsystem;
    class WidgetTree;

    /**
     * @class Widget
     * @brief 런타임 UI 의 노드 하나입니다(언리얼의 SWidget/UWidget, 유니티의 VisualElement, Godot 의 Control 에 해당).
     * @details 수명: 부모 패널이 `unique_ptr` 로 소유한다. 트리 밖에서 위젯을 오래 가리킬 때는 `WidgetID` 를 보관하고 `WidgetTree::findWidgetByID` 로 대상을 찾는다
     *          (포인터는 그 호출 안에서만 쓴다). 값이 바뀌면 `invalidate( 이유 )` 를 부르며, 세터는 값이 같으면 아무것도 하지 않는다(무효화가 쏟아지지 않게 하기 위해서다).
     *          리플렉션 파생 위젯은 `getTypeInfo()` 를 자기 `StaticType()` 으로 재정의한다(`TypeCastUtil::castTo`, 문서, 인스펙터가 이것으로 동적 타입을 안다. RTTI 는 쓰지 않는다).
     *          스레드: 게임 스레드에서만 쓴다. 렌더 스레드는 그리기 목록(패킷)만 본다.
     */
    REFLECT( Abstract )
    class SW_API Widget
    {
    public:
        REFLECT_BODY();

        Widget();
        virtual ~Widget();
        Widget( const Widget& )            = delete;
        Widget& operator=( const Widget& ) = delete;

        /** @brief 동적 리플렉션 타입입니다. 리플렉션 파생 위젯은 자기 `StaticType()` 을 반환하도록 재정의합니다. */
        virtual const TypeInfo* getTypeInfo() const;

        // --- 트리 ---------------------------------------------------------------
        /**
         * @brief 위젯 트리 깊이 상한입니다(루트가 1). 스타일 · 레이아웃 · 그리기 · 포커스 탐색 · 수집이 모두 깊이만큼 재귀하므로 트리는 이보다 깊어질 수 없다.
         * @details 문서는 읽을 때(요소 중첩)와 만들 때(조각을 이은 깊이, 붙일 패널의 깊이 포함) 거절한다. 코드가 붙인 위젯이 넘으면 `attachToTree` 가 멈춘다.
         *          언리얼 Slate · Godot 은 상한 없이 재귀하지만 모드 · 외부 팩 문서가 스택을 다 쓰지 못하게 문서 상한과 같은 수로 묶는다.
         */
        static constexpr ReadLimits kTreeLimits = ReadLimits::depthOnly( 64 );

        WidgetID             getID() const { return _id; }
        const hashed_string& getName() const { return _name; }
        /** @brief 이름을 바꿉니다. 트리에 붙어 있으면 트리의 이름 인덱스도 고칩니다. */
        void         setName( const hashed_string& name );
        PanelWidget* getParent() const { return _pParent; }
        WidgetTree*  getTree() const { return _pTree; }
        /** @brief 부모를 따라 올라가 센 깊이입니다(부모가 없으면 1). 트리에 붙지 않은 위젯은 자기가 속한 덩어리의 뿌리에서 센다. */
        uint32 computeTreeDepth() const;
        /** @brief 스타일 클래스(공백으로 구분한 이름들)입니다. 바뀌면 Style 로 무효화합니다. */
        const string& getStyleClass() const { return _styleClass; }
        void          setStyleClass( const string& styleClass );

        // --- 보임과 상태 -----------------------------------------------------------
        void             setVisibility( WidgetVisibility visibility );
        WidgetVisibility getVisibility() const { return _visibility; }
        /** @brief 보이는지 나타냅니다(Visible, HitTestInvisible, SelfHitTestInvisible). Hidden 은 레이아웃 공간만 차지하고, Collapsed 는 공간도 차지하지 않습니다. */
        bool isVisible() const;
        void setEnabled( bool bEnabled );
        bool isEnabled() const { return _bEnabled; }
        /** @brief 자기와 모든 조상이 켜져 있으면 true 입니다(꺼진 패널 아래는 모두 꺼진 것으로 봅니다). */
        bool                         isEnabledInHierarchy() const;
        void                         setOpacity( float32 opacity );
        float32                      getOpacity() const { return _opacity; }
        void                         setRenderTransform( const WidgetRenderTransform& transform );
        const WidgetRenderTransform& getRenderTransform() const { return _renderTransform; }
        /** @brief 부모가 이 위젯을 배치하는 규칙입니다. 바뀌면 Layout 입니다. */
        void                    setLayoutSlot( const WidgetLayoutSlot& slot );
        const WidgetLayoutSlot& getLayoutSlot() const { return _slot; }
        /** @brief 슬롯 칸의 속성 이름입니다(슬롯을 글로 고치는 UI 미리보기 편집). */
        static const PropertyName& getLayoutSlotPropertyName();
        /**
         * @brief 흐름 방향입니다(UMG `FlowDirectionPreference`, Godot `layout_direction`). 비어 있으면 부모(루트면 문화권)를 따릅니다. 바뀌면 Arrange 이며, 자기와 자손의 위치를 다시 배치합니다(크기는 그대로).
         * @details 숫자 입력 필드나 시계처럼 문화권과 상관없이 왼쪽에서 오른쪽이어야 하는 위젯은 `LeftToRight` 로 정한다.
         */
        void                    setFlowDirection( optional<TextDirection> flowDirection );
        optional<TextDirection> getFlowDirection() const;
        /**
         * @brief 자기 흐름 방향을 부모(루트면 문화권)에 맞춰 푼 방향입니다. 마지막 arrange 가 정합니다(배치되기 전에는 왼쪽에서 오른쪽).
         * @details 이 위젯이 자식을 배치하는 방향(패널의 거울 배치)이자 텍스트 위젯의 문단 방향이다. 자기 슬롯의 여백과 정렬은 부모의 방향을 따른다.
         */
        TextDirection getResolvedFlowDirection() const { return _resolvedFlowDirection; }
        bool          isRightToLeft() const { return _resolvedFlowDirection == TextDirection::RightToLeft; }
        /** @brief 방향마다 지정하는 포커스 탐색 규칙입니다. 바뀌어도 무효화하지 않습니다(그리기와 배치에 영향이 없습니다). */
        void                    setNavigation( const WidgetNavigation& navigation ) { _navigation = navigation; }
        const WidgetNavigation& getNavigation() const { return _navigation; }

        // --- 무효화 ---------------------------------------------------------------
        /** @brief 바뀐 이유(WidgetDirty 비트)를 알립니다. 트리에 붙어 있지 않으면 표시만 해 두고, 붙을 때 트리가 모읍니다. */
        void invalidate( WidgetDirty dirtyReason );
        /**
         * @brief 크기가 자식에 의존하지 않는 위젯이면 true 입니다(레이아웃 경계). 자식의 Layout 은 여기서 멈춥니다.
         * @details 기본값은 슬롯의 크기 덮어쓰기가 두 축 모두 있을 때 true 이다. 위젯이 1 만 개여도 텍스트 하나가 바뀐 비용을 국소적으로 만든다.
         */
        virtual bool isLayoutBoundary() const { return _slot.hasFixedSize(); }

        // --- 레이아웃 ---------------------------------------------------------------
        /**
         * @brief 정해진 크기입니다. 축마다 슬롯의 크기 덮어쓰기가 먼저이고, 없으면 계산된 스타일의 크기(`_size`)입니다(0 = 그 축은 내용이 정한다).
         * @details 유니티 USS 의 인라인 스타일과 시트 규칙(`width` · `height`)의 순서다. 레이아웃 경계(`isLayoutBoundary`)는 슬롯만 본다 —
         *          스타일 크기는 상태에 따라 바뀌므로 부모까지 다시 재야 한다.
         */
        float2 computeFixedSize() const;
        /** @brief 원하는 크기입니다(마지막 measure 결과, UI 단위). */
        const float2&         getDesiredSize() const { return _desiredSize; }
        const WidgetGeometry& getGeometry() const { return _geometry; }
        /** @brief 마지막 배치의 슬롯 위치입니다(부모 로컬, 렌더 변환 전). */
        const float2& getSlotPosition() const { return _lastSlotPosition; }
        /**
         * @brief 배치 결과(레이아웃 사각형과 누적 렌더 변환)를 기록합니다. 레이아웃 순회가 부르며, 레이아웃 없이 고정 배치로 만드는 테스트도 부릅니다.
         * @details 기하가 바뀌면 Paint 로 무효화한다(같으면 아무것도 하지 않는다).
         */
        void setArrangedGeometry( const WidgetGeometry& geometry );

        // --- 그리기 ---------------------------------------------------------------
        /** @brief 자식을 가지는 패널이면 그 패널, 아니면 nullptr 를 반환합니다. 그리기 순회가 위젯마다 묻는데, `TypeCastUtil::castTo` 의 타입 조회보다 쌉니다. */
        virtual PanelWidget* asPanel() { return nullptr; }
        /**
         * @brief 자식 목록입니다(패널이 아니면 빈 목록). 트리를 걷기만 하는 코드(붙이기 · 떼기, 수집, 스타일 · 레이아웃 플래그, 덤프)는 패널로 캐스트하지 않고 이것을 돈다.
         * @details 언리얼 `SWidget::GetChildren` · Godot `Node::get_children` 과 같은 자리다. 패널만의 질문(자르기, 그리기 순서, 배치)은 `asPanel` 로 묻는다.
         */
        virtual span<const unique_ptr<Widget>> getChildren() const { return {}; }
        /** @brief 이 위젯과 그 아래에서 이름 @p name 의 첫 위젯을 찾습니다(깊이 우선). 같은 문서를 여러 번 붙여 트리 전체의 이름이 겹칠 때, 또는 트리에 붙기 전에 씁니다. 없으면 nullptr 입니다. */
        Widget* findDescendant( const hashed_string& name );
        /** @brief 글리프 아틀라스를 쓰는 위젯(텍스트 위젯)이면 true 입니다. 아틀라스 페이지를 비우면(세대가 오르면) 그리기 캐시를 다시 칠합니다. */
        virtual bool usesGlyphAtlas() const { return false; }
        /**
         * @brief 이 위젯과 자손이 칠하는 사각형을 화면 앵커 @p anchor(`CanvasAnchor` 번호)에 붙입니다. 없으면 constant::InvalidIndex::kUint32 입니다.
         * @details 화면 마커가 쓴다. 위젯은 앵커 점을 원점으로 배치 · 칠하고, 앵커가 움직여도 다시 배치 · 칠하지 않는다(셰이더가 옮긴다).
         *          앵커 아래에서는 자르기를 쓸 수 없다(가위는 대상 픽셀이라 앵커를 따라가지 않는다). 바뀌면 자기와 자손을 다시 칠한다.
         */
        void   setPaintAnchor( uint32 anchor );
        uint32 getPaintAnchor() const { return _paintAnchor; }

        // --- 바인딩과 애니메이션 ---------------------------------------------------------------
        /**
         * @brief 리플렉션으로 쓴 필드 값에서 파생 상태를 맞춥니다 — 값의 제한(범위 · 비율)과 보이는 글(고른 항목 · 힌트)처럼 세터가 함께 만드는 것입니다.
         *        무효화는 `onBoundPropertyChanged` 의 몫입니다(언리얼 `UWidget::SynchronizeProperties` 자리).
         * @details 부르는 자리는 둘뿐이다 — 문서의 값을 모두 읽은 뒤(`UIDocumentAsset::instantiate`)와 필드 하나를 쓴 뒤(`notifyPropertyWritten`). 몇 번을 불러도 결과가 같아야 한다.
         *          재정의는 부모의 것을 먼저 부른다.
         */
        virtual void synchronizeProperties();
        /** @brief 바인딩 · 애니메이션 · 편집기가 필드 @p property(경로의 맨 위 필드)에 리플렉션으로 값을 쓴 뒤 부릅니다. 파생 상태를 맞추고 무효화합니다. */
        void notifyPropertyWritten( const PropertyInfo& property );
        /** @brief @p property 가 위젯의 식별자(`_name`)이면 true 입니다. 바인딩 · 애니메이션의 대상이 될 수 없습니다(편집기만 쓴다). */
        static bool isIdentityProperty( const PropertyInfo& property );
        /** @brief 텍스트 버전(현지화: 언어 변경, 테이블 다시 읽기)이 바뀌었을 때 부릅니다. 텍스트 위젯은 키를 다시 찾고 Layout 으로 무효화합니다. 기본은 아무것도 하지 않습니다. */
        virtual void onTextRevisionChanged();
        /** @brief 입력 장치 종류(글리프: 키보드, 패드)가 바뀌었을 때 부릅니다. 액션 태그(`[action=이름]`)를 가진 텍스트 위젯은 다시 해석하고 Layout 으로 무효화합니다. 기본은 아무것도 하지 않습니다. */
        virtual void onInputGlyphsChanged();

        // --- 포커스 ---------------------------------------------------------------
        /** @brief 포커스를 받을 수 있는 종류면 true 입니다(버튼, 슬라이더, 입력 필드). 꺼졌거나 보이지 않으면 받지 않으며, 이는 트리가 따로 확인합니다. */
        virtual bool supportsFocus() const { return false; }
        /** @brief 포커스를 가지면 키보드 글자를 받는지 나타냅니다(텍스트 입력 필드). 그동안 게임은 키를 보지 못합니다. */
        virtual bool supportsTextInput() const { return false; }
        /** @brief 글 커서(조합이 시작하는 자리)의 가로 위치입니다(이 위젯 로컬 UI 단위). 입력기 후보 창이 커서를 따라간다 — 글자 배치를 아는 텍스트 입력 위젯이 답한다. */
        virtual float32 getTextCaretLocalX() const { return 0.0f; }

        // --- 이벤트: 기본 구현은 모두 "처리 안 함" ---------------------------------
        /** @brief 포인터 이벤트입니다(히트 테스트 경로, 터널링 다음 버블링). */
        virtual UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase );
        /** @brief 액션 이벤트입니다(포커스 경로, 터널링 다음 버블링). */
        virtual UIReply onActionEvent( const UIActionEvent& event, UIRoutePhase phase );
        /** @brief 글자 이벤트입니다(포커스 위젯 하나에만 보냅니다). */
        virtual UIReply onTextEvent( const UITextEvent& event );
        /** @brief 포커스를 얻거나 잃었을 때의 알림입니다. 상태 스타일 무효화(Style)는 부르는 쪽이 이미 했습니다. */
        virtual void onFocusChanged( bool bFocused );
        /** @brief 포인터가 들어오거나 나갔을 때의 알림입니다. 상태 스타일 무효화(Style)는 부르는 쪽이 이미 했습니다. */
        virtual void onHoverChanged( bool bHovered );
        /** @brief 뗌을 받지 못한 채 포인터 잡기가 끝났을 때의 알림입니다(슬레이트 `OnMouseCaptureLost`). 누름 · 끌기 상태를 클릭이나 값 변경 없이 접습니다. */
        virtual void onPointerCaptureLost();

        // --- 스타일 ---------------------------------------------------------------
        /** @brief 포인터가 이 위젯(또는 자손) 위에 있으면 true 입니다(호버 경로, 스타일 `:hover`). */
        bool isHovered() const { return _bHovered; }

        // --- 툴팁과 커서 -----------------------------------------------------------
        /**
         * @brief 포인터가 머물면 띄울 설명 글입니다(비면 없음). 바뀌어도 무효화하지 않습니다(이 위젯의 그림이 아니다). 툴팁 서비스가 호버 경로의 가장 가까운 것을 띄웁니다.
         * @details 현지화 키 · 메시지(`LocalizedMessage`) · 원문이며 툴팁의 글 위젯이 그릴 때 푼다.
         */
        const string& getTooltip() const { return _tooltip; }
        void          setTooltip( const string& tooltip ) { _tooltip = tooltip; }
        // --- 접근성 ---------------------------------------------------------------
        /**
         * @brief 스크린 리더가 읽을 이름입니다(비면 위젯이 스스로 정한다: 글 위젯은 글, 단추는 안의 글). 현지화 키 · 메시지 · 원문이며 읽을 때 풀린다.
         * @details 바뀌어도 무효화하지 않는다(그림이 아니다). 콤보 · 로테이터 · 슬라이더 · 입력 칸은 이름을 줘야 "무엇의 값인지" 읽힌다.
         */
        const string& getAccessibleName() const { return _accessibleName; }
        void          setAccessibleName( const string& name ) { _accessibleName = name; }
        /** @brief 이름이 비었을 때 이름이 되는 글 위젯의 이름입니다(같은 트리 안, 레이블 · UIA `LabeledBy`). 옵션 행의 슬라이더가 옆 레이블 글로 이름을 얻는 길이다. */
        const hashed_string& getAccessibleLabelledBy() const { return _accessibleLabelledBy; }
        void                 setAccessibleLabelledBy( const hashed_string& name ) { _accessibleLabelledBy = name; }
        /**
         * @brief 스크린 리더에 내보일 역할 · 이름 · 값 · 상태를 @p out 에 적습니다(접근성 트리가 보이는 위젯마다 부른다). 꺼짐 · 포커스 상태는 트리가 채우므로 적지 않는다.
         * @details 기본은 이름을 준 위젯만 `Group` 이고 아니면 역할 `None`(트리에서 빠진다)이다. 파생 위젯이 자기 역할로 재정의한다. 자식을 걷는 `asPanel` 이 const 가 아니라 이 함수도 const 가 아니다.
         */
        virtual void describeAccessible( AccessibleInfo& outInfo );
        /**
         * @brief 포인터가 이 위젯 위에 있을 때의 커서 모양입니다(언리얼 Slate `SWidget::Cursor`, Godot `mouse_default_cursor_shape`). 비어 있으면 부모를 따르고, 루트까지 그러면 화살표입니다.
         * @details 바뀌어도 무효화하지 않습니다. 리플렉션 칸은 UMG `bOverride_Cursor` · `Cursor` 처럼 켬 깃발과 값 둘이다(리플렉션이 optional 칸을 싣지 않는다).
         */
        optional<CursorShape> getCursorShape() const;
        void                  setCursorShape( optional<CursorShape> shape );
        /**
         * @brief 스타일 선택자가 보는 이 위젯의 상태(`UIStyleState` 비트)입니다. 기본은 호버, 포커스, 꺼짐이고, 누름, 켜짐, 선택은 해당 위젯이 더합니다.
         * @details 상태가 바뀌면 위젯이 `Style` 로 무효화한다(스타일 순회가 다시 계산한다).
         */
        virtual UIStyleState computeStyleStates() const;
        /**
         * @brief 계산된 스타일입니다. 스타일 순회가 정하며, 스타일 시트 규칙과 부모에게서 물려받은 텍스트 필드로 이루어집니다. 순회 전이면 nullptr 입니다.
         * @details 스타일 전환(`_transition`) 중이면 보간 중인 값이다(위젯이 가진 복사본). 전환이 끝나면 다시 공유하는 계산된 스타일을 가리킨다.
         */
        const UIComputedStyle* getComputedStyle() const;
        /**
         * @brief 계산된 스타일이 필드 @p field 를 정하지 않았을 때 이 위젯이 상태 @p styleStates(`UIStyleState` 비트)에서 자기 필드로 그리는 값을 @p outArr 에 읽습니다
         *        (성분 수는 필드가 정합니다). 그런 값이 없으면 false 입니다.
         * @details 스타일 전환이 "한쪽만 정한 필드"(위젯 자기 겉모습 ↔ 시트 값)를 옮기려고 묻습니다. 값은 `fillOwnStyle` 이 채운 `UIOwnStyle` 에서
         *          서술자 표(`WidgetStyle::readComponents`)로 읽는다 — 위젯은 성분 배치를 알지 않는다. 수치가 아닌 필드는 false 입니다.
         */
        [[nodiscard]] bool tryGetOwnStyleField( UIStyleField field, UIStyleState styleStates, float32 ( &outArr )[4] ) const; // 4 = WidgetStyle::kComponentCount(이 헤더는 WidgetStyle.h 를 끌지 않는다. 길이가 다르면 넘기는 자리에서 컴파일이 멈춘다)
        /**
         * @brief 이 위젯이 상태 @p styleStates(`UIStyleState` 비트)에서 자기 필드로 그리는 겉모습을 @p outStyle 에 씁니다(`outStyle.set<&WidgetStyle::_x>( 값 )` 으로만).
         * @details 기본은 불투명도(스타일 값이 곱해지는 값이라 1)만 쓴다. 위젯 타입마다 자기가 그리는 필드(`BorderPanel` 의 배경 브러시, `TextWidget` 의 색 등)를
         *          재정의하고 부모의 것을 먼저 부른다. 상태별로 달라지는 값(버튼의 호버 · 누름 · 꺼짐 브러시)은 @p styleStates 의 것을 쓴다 —
         *          전환은 옛 쪽을 옛 스타일의 상태로, 새 쪽을 새 상태로 묻는다(`_styleStates`).
         */
        virtual void fillOwnStyle( UIStyleState styleStates, UIOwnStyle& outStyle ) const;
        /** @brief 불투명도에 계산된 스타일의 `_opacity` 를 곱한 값입니다(그리기 순회가 씁니다). */
        float32 computeEffectiveOpacity() const;

    protected:
        /**
         * @brief 원하는 크기를 측정합니다(레이아웃 measure). 패널은 여기서 자식을 `UILayoutPass::measure` 로 측정합니다. 기본은 0 입니다.
         * @param availableSize 슬롯이 줄 수 있는 크기입니다(여백과 덮어쓰기를 적용한 뒤, UI 단위). 축이 `kUIUnbounded` 면 그 축은 원하는 만큼 쓸 수 있습니다.
         */
        virtual float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const;
        /**
         * @brief 자기 그림을 칠합니다(그리기, `UIPaintPass`). 자식은 트리가 칠합니다. 기본은 아무것도 칠하지 않습니다.
         * @details 그리기 도구의 변환은 이 위젯의 기하다. 로컬 (0, 0) 부터 크기(`getGeometry()._size`, UI 단위)까지 칠한다. 결과는 위젯의 그리기 캐시에 남으며,
         *          그리기 더티(`Paint`, 자기나 조상의 `Transform` · `Visibility`)가 없으면 다시 부르지 않는다.
         *          위젯 여럿의 `paint` · `paintOverChildren` 이 워커에서 함께 돈다(`UIPaintPass`). 읽기만 하고 자기 캐시 밖에 쓰지 않는다. 글리프는 병렬 칠하기
         *          앞에서 만들어 두므로(`TextWidget::collectGlyphs`) 글자는 `TextWidget` 을 자식으로 두어 그린다.
         */
        virtual void paint( CanvasPainter& painter, const UIPaintContext& context ) const;
        /** @brief 자식 위에 칠합니다(스크롤 막대, 패널 테두리). 자르기 영역 밖에 그립니다. 기본은 아무것도 칠하지 않습니다. */
        virtual void paintOverChildren( CanvasPainter& painter, const UIPaintContext& context ) const;
        /**
         * @brief 필드 @p property 에 리플렉션으로 값이 쓰였을 때 그 필드의 세터와 같은 무효화를 합니다(`notifyPropertyWritten` 이 부릅니다 — 값의 제한은 `synchronizeProperties`).
         * @details 기본 구현은 `Widget` 의 필드(불투명도 → Transform, 렌더 변환 → Transform | Arrange, 보임 → Visibility, 슬롯 → Layout 등)를 알고, 모르는 필드는
         *          Layout | Paint(보수적)로 처리한다. 파생 클래스는 그리기만 바뀌는 필드(색)와 캐시를 가진 필드(텍스트, 범위)를 재정의한다.
         *          필드마다 무효화는 클래스의 `WidgetPropertyDirty` 표 한 곳에 적고 세터도 그 줄을 읽는다(`findBoundPropertyDirty`).
         */
        virtual void onBoundPropertyChanged( const PropertyInfo& property );
        /**
         * @brief @p listRow 에서 @p property 의 줄을 찾습니다. 없으면 nullptr 입니다.
         * @details 줄 이름이 이 위젯 형식의 PROPERTY 가 아니면 단언한다 — 칸 이름을 바꾸고 표를 빠뜨리면 바인딩 쪽 무효화만 조용히 빠지기 때문이다.
         */
        const WidgetPropertyDirty* findBoundPropertyDirty( span<const WidgetPropertyDirty> listRow, const PropertyInfo& property ) const;
        /** @brief 트리에 붙었을 때 부릅니다(바인딩과 애니메이션이 여기서 붙습니다). 자손은 부모 다음에 불립니다. */
        virtual void onAttachedToTree();
        /** @brief 트리에서 떨어지기 직전에 부릅니다(바인딩과 애니메이션을 뗍니다). */
        virtual void onDetachedFromTree();
        /**
         * @brief 사용자 입력이 필드 @p propertyName 의 값을 바꿨음을 화면에 알립니다. 양방향 바인딩이 소스(뷰모델, 설정)에 값을 되씁니다.
         * @details 슬라이더, 체크, 콤보, 텍스트 입력 필드가 사용자 입력 경로에서 부른다(코드가 세터로 바꾼 값은 알리지 않는다). 화면 밖 트리면 아무것도 하지 않는다.
         */
        void notifyValueEdited( const PropertyName& propertyName );
        /** @brief 이 위젯이 속한 화면의 UI 시스템입니다. 트리 · 화면에 붙지 않았거나 화면 스택 밖 화면이면 nullptr 입니다. */
        UISubsystem* findUISubsystem() const;
        /**
         * @brief 지금 상태(`computeStyleStates`)의 자기 필드(`fillOwnStyle`)에 계산된 스타일이 정한 필드를 덮은 겉모습입니다. 칠하기 · 배치는 이 하나를 읽는다.
         * @details "스타일이 정했으면 그 값, 아니면 내 칸" 을 필드마다 다시 적지 않게 한다 — 자기 값 목록은 `fillOwnStyle` 한 곳이다. 계산된 스타일이 없으면 자기 필드 그대로다.
         */
        WidgetStyle computeEffectiveStyle() const;
        /** @brief 지금 포커스를 가지고 있으면 true 입니다. */
        FUNCTION( TestCallable )
        bool hasFocus() const;
        /**
         * @brief 이 위젯이 포인터를 잡고 있으면 true 입니다(누름 · 끌기 상태). 포인터 상태(`UIPointerState`)가 잡기와 함께 적고 지우며, 바뀌면 스타일 · 그리기를 무효화합니다.
         * @details 누름 · 끌기를 위젯 멤버로 따로 들지 않는다 — 잡기를 잃는 길(뗌 · 취소 · 마우스 잠금)마다 그 멤버를 지워야 해서 빠뜨린 위젯이 버튼 없이 커서를 따라갔다(슬레이트 `HasMouseCapture` 와 같은 자리).
         */
        FUNCTION( TestCallable )
        bool hasPointerCapture() const { return _bPointerCaptured; }

    private:
        friend class PanelWidget;
        friend class WidgetTree;
        friend class UILayoutPass;
        friend class UIPaintPass;
        friend class UIPointerState;
        friend class UIStylePass;
        friend struct UIStyleTransitionState;

        /** @brief 칸마다 할 무효화 표입니다. 비공개 칸 이름을 `SW_PROPERTY_NAME_TEXT` 로 적어야 해 클래스의 멤버이고 `.cpp` 에서 정의합니다. */
        struct BoundProperty;

        /**
         * @brief 이 위젯과 자손을 @p pTree 에 붙입니다. 번호를 이름에 연결하고 밀려 있던 무효화를 트리에 넘깁니다. @p depth 는 이 위젯의 깊이(루트가 1)다.
         * @details `kTreeLimits` 깊이를 넘으면 멈춘다. 문서는 만들 때 이미 거절하므로 여기에 닿는 것은 코드가 붙인 위젯이다.
         */
        void attachToTree( WidgetTree* pTree, PanelWidget* pParent, uint32 depth );
        /** @brief 이 위젯과 자손을 트리에서 뗍니다(자손 먼저). 부모 링크는 그대로 둡니다. */
        void detachFromTree();

    private:
        PROPERTY( DisplayName = "Name", Tooltip = "Name used by findWidget, style selectors (#name) and explicit navigation" )
        hashed_string _name{};
        PROPERTY( DisplayName = "Style Class", Tooltip = "Space-separated style classes (.primary .danger)", Meta = "NotLocalizable" )
        string _styleClass{};
        PROPERTY( DisplayName = "Render Transform" )
        WidgetRenderTransform _renderTransform{};
        PROPERTY( DisplayName = "Layout", Tooltip = "How the parent panel places this widget" )
        WidgetLayoutSlot _slot{};
        PROPERTY( DisplayName = "Navigation" )
        WidgetNavigation _navigation{};
        PROPERTY( DisplayName = "Tooltip", Tooltip = "Text shown when the pointer rests on this widget (empty: none; the nearest ancestor's tooltip shows instead)" )
        string _tooltip{};
        PROPERTY( DisplayName = "Accessible Name", Meta = "Localizable", Tooltip = "Name a screen reader reads (empty: derived from the widget's own text). Give sliders, combo boxes and inputs one" )
        string _accessibleName{};
        PROPERTY( DisplayName = "Accessible Labelled By", Tooltip = "Name of a text widget in the same tree that names this widget when Accessible Name is empty (a setting row's label)" )
        hashed_string _accessibleLabelledBy{};

        unique_ptr<WidgetPaintCache>       _paintCache;       ///< 마지막으로 칠한 사각형(물리 픽셀)입니다. `UIPaintPass` 가 채우며, 처음 칠할 때 만듭니다.
        shared_ptr<const UIComputedStyle>  _computedStyle;    ///< 계산된 스타일입니다(같은 조건의 위젯이 공유하며, `UIStylePass` 가 정합니다).
        unique_ptr<UIStyleTransitionState> _styleTransition;  ///< 스타일 전환 중의 보이는 값입니다(전환이 없으면 비어 있으며, `UIStyleTransitionState` 이 정합니다).
        uint64                             _styleAncestorKey; ///< 이 위젯에 맞는 "조상 쪽" 선택자 조각의 해시입니다. 바뀌면 자손을 다시 맞춥니다(`UIStylePass`).
        UIStyleState                       _styleStates;      ///< `_computedStyle` 을 맞출 때의 상태(`computeStyleStates`)입니다. 스타일 전환이 옛 쪽 자기 값을 묻는 데 씁니다(`UIStylePass`).

        WidgetGeometry _geometry;          ///< 마지막 arrange 결과입니다.
        float2         _desiredSize;       ///< 마지막 measure 결과입니다.
        float2         _lastAvailableSize; ///< 마지막 measure 의 가용 크기입니다(덮어쓰기 적용 뒤). 캐시 키이자 루트 재측정에 씁니다.
        float2         _lastSlotPosition;  ///< 마지막 arrange 의 슬롯 위치입니다(부모 로컬). 루트 재배치에 씁니다.
        float2         _lastSlotSize;      ///< 마지막 arrange 의 슬롯 크기입니다.
        PanelWidget*   _pParent;           ///< 소유자입니다(구조 링크이며 원시 포인터).
        WidgetTree*    _pTree;             ///< 붙은 트리입니다(떨어져 있으면 nullptr).
        WidgetID       _id;
        PROPERTY( NoSave )
        WidgetDirty _dirtyFlags;   ///< WidgetDirty 비트입니다.
        uint32      _layoutSerial; ///< 마지막으로 측정한 레이아웃 순회 번호입니다(0 이면 아직 측정한 적 없음).
        uint32      _paintAnchor;  ///< 칠한 사각형을 붙일 화면 앵커 번호입니다(없으면 constant::InvalidIndex::kUint32, `setPaintAnchor`).

        PROPERTY( DisplayName = "Opacity", Min = 0.0, Max = 1.0 )
        float32 _opacity{ 1.0f };
        PROPERTY( DisplayName = "Visibility" )
        WidgetVisibility _visibility{ WidgetVisibility::Visible };
        PROPERTY( DisplayName = "Flow Direction", EditCondition = "_bOverrideFlowDirection" )
        TextDirection _flowDirection{ TextDirection::LeftToRight };
        PROPERTY( DisplayName = "Cursor", EditCondition = "_bOverrideCursor", Tooltip = "Mouse cursor over this widget" )
        CursorShape   _cursorShape{};         ///< Arrow(0 — 열거가 앞 선언뿐이라 이름으로 못 쓴다, Widget.cpp 의 static_assert)
        TextDirection _resolvedFlowDirection; ///< 마지막 arrange 에서 푼 흐름 방향입니다(UILayoutPass 가 기록합니다).
        uint8         _bHovered : 1;          ///< 호버 경로 안에 있는지 나타냅니다(UIPointerState 가 기록합니다).
        PROPERTY( DisplayName = "Override Flow Direction", Tooltip = "Off follows the parent (the culture at the root); fix LeftToRight for numbers and clocks" )
        uint8 _bOverrideFlowDirection : 1;
        PROPERTY( DisplayName = "Override Cursor", Tooltip = "Off follows the parent (Arrow at the root)" )
        uint8 _bOverrideCursor : 1;
        PROPERTY( DisplayName = "Enabled" )
        uint8 _bEnabled         : 1;
        uint8 _bPointerCaptured : 1; ///< 포인터를 잡았는지 나타냅니다(UIPointerState 가 기록합니다 — `hasPointerCapture`).
    };
} // namespace sw
