/**
 * @file WidgetGeometry.h
 * @brief 위젯 계층의 값 타입입니다. 번호, 보임, 무효화 이유, 기하(배치 결과), 렌더 변환, 뷰포트를 정의합니다.
 * @details 좌표는 UI 단위(UI 배율을 곱하기 전, 1080p 기준 픽셀과 같은 크기)이고 원점은 화면 왼쪽 위이며 y 는 아래가 + 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 위젯을 가리키는 정체성 토큰입니다(`IdentityToken`). 포커스, 포인터 캡처, 호버, 바인딩은 포인터가 아니라 이것을 보관하고 `WidgetTree::findWidgetByID` 로 찾습니다.
     * @details 위젯이 만들 때 받는다(트리에 붙기 전에도 있다 — 문서 로더 · HUD 가 붙이기 전에 번호를 적는다). 보관한 쪽이 토큰을 들고 있어 지운 위젯의 주소가 새 위젯에
     *          다시 쓰이지 않는다 — 프로세스 번호 발급기(정적 원자 칸)를 두지 않는다(언리얼 `FObjectKey` 와 같은 자리, `IdentityToken` 머리말).
     */
    using WidgetID = IdentityToken;
    /** @brief 위젯이 없음을 뜻하는 빈 토큰입니다. */
    inline const WidgetID kInvalidWidgetID{};

    // `WidgetVisibility` 는 표현 폴더에 있다(`Engine/UI/Interface/WidgetVisibility.h` — 게임의 뷰모델이 칸으로 든다).
} // namespace sw

// 흐름 방향은 `TextDirection`(Engine/Base), 커서 모양은 `CursorShape`(Engine/Platform/Window)를 `optional` 로 든다(`Widget::getFlowDirection` · `Widget::getCursorShape`).

namespace sw
{
    /**
     * @struct WidgetDirty
     * @brief 무효화 이유(비트)입니다. 레이아웃과 그리기를 나누는 것이 유지형 UI 의 핵심입니다(언리얼의 EInvalidateWidgetReason).
     */
    struct WidgetDirty
    {
        static constexpr uint32 kNone        = 0;
        static constexpr uint32 kLayout      = BitUtil::bit( 0 ); ///< 원하는 크기가 바뀔 수 있습니다. 부모 방향으로 레이아웃 경계까지 올라갑니다.
        static constexpr uint32 kChildLayout = BitUtil::bit( 1 ); ///< 자식 중 하나가 kLayout 입니다. 이 위젯은 자기 원하는 크기를 다시 측정해야 하는지 자식에게 묻습니다.
        static constexpr uint32 kArrange     = BitUtil::bit( 2 ); ///< 크기는 같고 자식 위치만 다시 배치합니다(정렬, 스크롤 오프셋).
        static constexpr uint32 kPaint       = BitUtil::bit( 3 ); ///< 자기 그림만 다시 그립니다(색, 글자 색, 이미지 변경). 레이아웃은 그대로입니다.
        static constexpr uint32 kStyle       = BitUtil::bit( 4 ); ///< 계산된 스타일을 다시 구합니다(상태나 클래스 변경). 결과에 따라 kLayout 또는 kPaint 로 번집니다.
        static constexpr uint32 kTransform   = BitUtil::bit( 5 ); ///< 렌더 변환(과 앵커)만 바뀝니다. 레이아웃을 건드리지 않고, 자기와 자손의 그리기 캐시를 다시 칠합니다.
        static constexpr uint32 kVisibility  = BitUtil::bit( 6 ); ///< 보임이 바뀌었습니다. 보수적으로 레이아웃과 그리기를 모두 다시 합니다.
        static constexpr uint32 kLayoutRoot  = BitUtil::bit( 7 ); ///< (트리가 붙입니다) 다시 측정할 루트 목록에 이미 올라 있습니다. 같은 루트를 두 번 적지 않기 위한 표시입니다.
        static constexpr uint32 kOpacity     = BitUtil::bit( 8 ); ///< 불투명도만 바뀝니다. 다시 칠하지 않고 그리기 캐시를 이어 붙일 때 곱합니다(애니메이션의 값싼 경로).
    };

    /**
     * @struct WidgetPropertyDirty
     * @brief 위젯 칸 하나(PROPERTY 이름)가 바뀌면 할 무효화입니다. 세터와 바인딩(`Widget::onBoundPropertyChanged`)이 같은 줄을 읽는다.
     * @details 위젯 클래스마다 `.cpp` 의 표에 둔다. PROPERTY 메타(`Meta=…`)는 Shipping 에서 지워져 이 일에 쓰지 못한다.
     */
    struct WidgetPropertyDirty
    {
        const utf8* _pPropertyName;
        uint32      _dirtyReason;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct UIStyleState
     * @brief 스타일 선택자의 상태(`:hover` 등) 비트입니다. 위젯이 `Widget::computeStyleStates` 로 답하고, `:focus-visible` 은 스타일 순회가 입력 방식으로 더합니다.
     */
    struct UIStyleState
    {
        static constexpr uint32 kNone         = 0;
        static constexpr uint32 kHover        = BitUtil::bit( 0 ); ///< 포인터가 이 위젯(또는 자손) 위에 있습니다.
        static constexpr uint32 kPressed      = BitUtil::bit( 1 ); ///< 누른 상태입니다(버튼).
        static constexpr uint32 kFocus        = BitUtil::bit( 2 ); ///< 포커스를 가지고 있습니다.
        static constexpr uint32 kFocusVisible = BitUtil::bit( 3 ); ///< 포커스를 가지고 있고 입력 방식이 탐색입니다(포커스 테두리가 보이는 경우).
        static constexpr uint32 kDisabled     = BitUtil::bit( 4 ); ///< 자기나 조상이 꺼져 있습니다.
        static constexpr uint32 kChecked      = BitUtil::bit( 5 ); ///< 체크 상자가 켜져 있습니다.
        static constexpr uint32 kSelected     = BitUtil::bit( 6 ); ///< 선택한 항목입니다(목록, 콤보 선택지).

        /** @brief 선택자의 상태 이름입니다(`:` 를 뺀 글). 비트 번호 순서이고, 스타일 시트 파서와 스킨의 빠진 값 오류가 함께 본다. */
        static constexpr const utf8* kArrName[] = { "hover", "pressed", "focus", "focus-visible", "disabled", "checked", "selected" };
    };
    static_assert( UIStyleState::kSelected == BitUtil::bit( static_cast<uint32>( SW_COUNT_OF( UIStyleState::kArrName ) ) - 1 ), "상태 이름은 비트마다 하나다" );
} // namespace sw

namespace sw
{
    /**
     * @struct UIRect
     * @brief 축 정렬 사각형입니다(UI 단위, y 는 아래가 +). 포커스 탐색과 자르기 판정이 씁니다.
     */
    struct SW_API UIRect
    {
        float32 _left{ 0.0f };
        float32 _top{ 0.0f };
        float32 _right{ 0.0f };
        float32 _bottom{ 0.0f };

        static UIRect makeFromPositionSize( float32 x, float32 y, float32 width, float32 height ) { return UIRect{ x, y, x + width, y + height }; }
        static UIRect makeFromPositionSize( const float2& position, const float2& size ) { return makeFromPositionSize( position._x, position._y, size._x, size._y ); }
        /** @brief 점이 사각형 안이면 true 입니다(왼쪽과 위쪽 변은 포함, 오른쪽과 아래쪽 변은 제외). */
        bool contains( const float2& point ) const { return _left <= point._x && point._x < _right && _top <= point._y && point._y < _bottom; }
        /** @brief 두 구간 [aMin, aMax] 와 [bMin, bMax] 사이의 틈입니다. 겹치면 0 입니다. */
        static float32 computeRangeGap( float32 aMin, float32 aMax, float32 bMin, float32 bMax );

        float32 getLeft() const { return _left; }
        float32 getTop() const { return _top; }
        float32 getRight() const { return _right; }
        float32 getBottom() const { return _bottom; }
        float2  getCenter() const { return float2{ ( _left + _right ) * 0.5f, ( _top + _bottom ) * 0.5f }; }
        /** @brief 두 사각형이 넓이를 가지고 겹치면 true 입니다(변만 닿으면 false). */
        bool intersects( const UIRect& other ) const { return _left < other._right && other._left < _right && _top < other._bottom && other._top < _bottom; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct WidgetGeometry
     * @brief 배치 결과입니다. 레이아웃 사각형과 화면으로 가는 누적 렌더 변환을 가집니다.
     * @details 로컬 점(레이아웃 사각형 왼쪽 위가 원점) p 의 화면 점은 _translation + p.x × _axisX + p.y × _axisY 이다.
     *          렌더 변환이 없으면 축은 단위 벡터이고 _translation 이 곧 _position 이다.
     */
    struct SW_API WidgetGeometry
    {
        float2 _position{};          ///< 레이아웃 사각형의 왼쪽 위입니다(렌더 변환을 적용하기 전, 화면 UI 단위).
        float2 _size{};              ///< 레이아웃 사각형 크기입니다.
        float2 _axisX{ 1.0f, 0.0f }; ///< 로컬 x 1 이 화면에서 가리키는 벡터입니다.
        float2 _axisY{ 0.0f, 1.0f }; ///< 로컬 y 1 이 화면에서 가리키는 벡터입니다.
        float2 _translation{};       ///< 로컬 원점의 화면 점입니다.

        /** @brief 렌더 변환이 없는 기하를 만듭니다(화면 사각형 그대로). */
        static WidgetGeometry makeAxisAligned( const float2& position, const float2& size );

        /** @brief 로컬 점(레이아웃 사각형 왼쪽 위 원점)을 화면 점으로 바꿉니다. */
        float2 transformPoint( const float2& local ) const;
        /** @brief 화면 점을 로컬 점으로 바꿉니다(히트 테스트). 축이 퇴화(넓이 0)하면 false 입니다. */
        [[nodiscard]] bool inverseTransformPoint( const float2& screen, float2& outLocal ) const;
        /** @brief 로컬 점이 레이아웃 사각형 안이면 true 입니다(왼쪽과 위쪽 변은 포함, 오른쪽과 아래쪽 변은 제외). */
        bool containsLocal( const float2& local ) const { return UIRect::makeFromPositionSize( float2{ 0.0f, 0.0f }, _size ).contains( local ); }
        /** @brief 축이 단위(회전, 기울임, 배율이 없음)면 true 입니다. */
        bool isAxisAligned() const;
        /** @brief 레이아웃 사각형의 네 꼭짓점을 화면으로 옮긴 축 정렬 경계 상자입니다. */
        UIRect computeScreenBounds() const;

        bool operator==( const WidgetGeometry& other ) const;
        bool operator!=( const WidgetGeometry& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct WidgetRenderTransform
     * @brief 렌더 변환입니다. 레이아웃이 끝난 뒤 그리기와 히트 테스트에만 적용합니다(UMG 의 Render Transform).
     * @details 피벗(위젯 사각형 안의 0..1) 기준으로 배율, 기울임, 회전, 이동 순서로 적용한다.
     */
    REFLECT()
    struct SW_API WidgetRenderTransform
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Translation", Meta = "Units=ui" )
        float2 _translation{};
        PROPERTY( DisplayName = "Scale" )
        float2 _scale{ 1.0f, 1.0f };
        PROPERTY( DisplayName = "Shear" )
        float2 _shear{};
        PROPERTY( DisplayName = "Angle" )
        Radians _angle{}; ///< 피벗 둘레 회전입니다.
        PROPERTY( DisplayName = "Pivot", Tooltip = "Pivot in the widget's own rect (0..1)" )
        float2 _pivot{ 0.5f, 0.5f };

        /** @brief 아무것도 바꾸지 않는 변환이면 true 입니다(피벗은 보지 않습니다). */
        bool isIdentity() const;
        /**
         * @brief 이 변환을 레이아웃 사각형 @p geometry 에 겹친 기하를 만듭니다.
         * @details 피벗 점(사각형 안의 _pivot 비율)을 고정한 채 배율, 기울임, 회전을 적용하고 _translation 만큼 옮긴다.
         */
        WidgetGeometry applyTo( const WidgetGeometry& geometry ) const;

        bool operator==( const WidgetRenderTransform& other ) const;
        bool operator!=( const WidgetRenderTransform& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct UIViewport
     * @brief UI 가 그려질 화면 하나입니다. 게임 창이면 백버퍼, 에디터면 게임 뷰 렌더 타깃입니다.
     * @details 물리 크기는 UI 크기 × 배율이다. `UIScaleSettings::makeViewport` 가 해상도 규칙, 사용자 배율, 안전 영역으로 채운다.
     */
    struct UIViewport
    {
        float2  _size{};                  ///< UI 단위 크기(물리 크기 / 배율)입니다. 레이아웃 루트가 놓이는 사각형입니다.
        float2  _physicalSize{};          ///< 물리 픽셀 크기입니다.
        float4  _safeInsets{};            ///< 안전 영역(왼쪽, 위, 오른쪽, 아래, UI 단위)입니다. `SafeZonePanel` 이 안쪽으로 밀어 넣습니다.
        float32 _uiScale{ 1.0f };         ///< UI 단위에서 물리 픽셀로의 배율입니다.
        float32 _contentScale{ 1.0f };    ///< 창 배율(DPI / 기준 — Android density)입니다. 화면 등급(`screen`)이 물리 너비를 이것으로 나눈 dp 로 정한다
        float32 _touchTargetSize{ 0.0f }; ///< 손가락이 고를 수 있는 가장 작은 조작 크기(UI 단위, `UIScaleSettings::_minTouchTargetSize`)입니다. 0 이면 넓히지 않는다
        /// 이 화면의 왼쪽 위가 놓인 창 클라이언트 픽셀입니다. 게임 창(백버퍼)이면 0 이고, 에디터 게임 뷰면 패널 안 이미지 자리(`ViewportTarget::_windowX`)입니다.
        /// 포인터는 창 픽셀에서 이것을 뺀 뒤 배율로 나눕니다(`UIInputRouter::processPointer`).
        int2 _pointerOrigin{};

        /** @brief UI 단위 사각형(x, y, 너비, 높이)을 창 클라이언트 픽셀로 옮깁니다. 운영체제에 자리를 알리는 쪽(접근성 브리지들)이 함께 씁니다. */
        float4 toClientRect( const float4& uiRect ) const
        {
            const float32 scale = _uiScale > 0.0f ? _uiScale : 1.0f;
            return float4{ uiRect._x * scale + static_cast<float32>( _pointerOrigin._x ), uiRect._y * scale + static_cast<float32>( _pointerOrigin._y ), uiRect._z * scale, uiRect._w * scale };
        }
        /** @brief 창 클라이언트 픽셀 @p pixel 을 UI 단위 점으로 옮깁니다(`toClientRect` 의 역, 포인터 · 접근성 적중 판정). */
        float2 toUIPoint( const int2& pixel ) const
        {
            const float32 scale = _uiScale > 0.0f ? _uiScale : 1.0f;
            return float2{ static_cast<float32>( pixel._x - _pointerOrigin._x ) / scale, static_cast<float32>( pixel._y - _pointerOrigin._y ) / scale };
        }
    };
} // namespace sw
