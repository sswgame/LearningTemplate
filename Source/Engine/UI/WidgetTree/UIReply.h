/**
 * @file UIReply.h
 * @brief 위젯이 받는 이벤트 값입니다. 경로 단계, 포인터, 액션, 글자와 처리 결과(UIReply)를 정의합니다.
 * @details 이벤트는 위젯 경로(루트에서 잎)를 따라 터널링(미리보기) 다음 버블링으로 간다. 처리(`UIReply::makeHandled`)하면 거기서 멈춘다(언리얼의 FReply).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "sw/config/UIActionName.gen.h" // `UIActionName` — UI 액션 맵(`engine/input/actions/ui.input.xml`)의 액션 · 레이어 이름. 맵 파일에서 만든다

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 이벤트가 경로를 지나는 단계입니다. 터널링(루트에서 대상, 미리보기)이 먼저이고, 버블링(대상에서 루트)이 다음입니다. */
    ENUM()
    enum class UIRoutePhase : uint8
    {
        Tunnel,
        Bubble,
    };

    /** @brief 포인터 이벤트의 종류입니다. Enter 와 Leave 는 경로를 타지 않는 알림(`Widget::onHoverChanged`)이라 여기에 없습니다. */
    ENUM()
    enum class UIPointerEventKind : uint8
    {
        Down,
        Up,
        Move,
        Wheel,
    };

    /**
     * @struct UIPointerEvent
     * @brief 포인터 이벤트입니다(UI 단위, 화면 좌표). 마우스는 포인터 0 입니다(터치를 추가하면 손가락마다 번호를 붙입니다).
     */
    struct UIPointerEvent
    {
        float2             _position{};
        float2             _delta{};
        float32            _wheel{ 0.0f };
        UIPointerEventKind _kind{ UIPointerEventKind::Move };
        MouseButton        _button{ MouseButton::Left };
        uint8              _pointerIndex{ 0 };
        uint8              _clickCount{ 1 };         ///< 두 번 누르면 2 입니다(InputMap doubleClickTime 과 같은 판정).
        float32            _touchTargetSize{ 0.0f }; ///< 손가락이면 가장 작은 조작 크기(UI 단위)입니다 — 조작을 비켜 짚으면 이만큼 넓힌 가장 가까운 조작이 받는다. 마우스는 0
    };

    /**
     * @struct UIActionEvent
     * @brief 액션(입력 맵의 `UI.*` 액션) 이벤트입니다. 포커스 경로를 따라갑니다. 키, 패드, 가상 입력이 모두 이 경로로 들어옵니다.
     */
    struct UIActionEvent
    {
        hashed_string _action{};             ///< 액션 이름입니다(생성 헤더의 `UIActionName`, 예: `UI.Accept`, `UI.NavigateLeft`).
        float2        _value{};              ///< 축 값입니다(스틱 탐색과 스크롤이며, 위와 오른쪽이 +). 버튼이면 0 입니다.
        float32       _deltaSeconds{ 0.0f }; ///< 이번 입력 프레임의 시간입니다. 축 액션(스크롤)이 속도 × 시간으로 이동합니다.
        uint8         _bRepeat{ SW_FALSE };  ///< 누르고 있는 동안의 반복 발화이면 SW_TRUE 입니다.
    };

    /**
     * @struct UITextEvent
     * @brief 글자 입력 이벤트입니다. 포커스 위젯 하나에만 보내며 경로를 타지 않습니다.
     */
    struct UITextEvent
    {
        string _text{};                   ///< UTF-8
        uint8  _bComposition{ SW_FALSE }; ///< IME 조합 중인(확정 전) 글자이면 SW_TRUE 입니다.
    };

    /**
     * @struct UIReply
     * @brief 이벤트 처리 결과입니다(언리얼의 FReply). 처리되면 경로가 멈춥니다.
     */
    struct SW_API UIReply
    {
        WidgetID _focusRequest{ kInvalidWidgetID }; ///< 이 위젯으로 포커스를 옮겨 달라는 요청입니다(버튼을 마우스로 눌러도 포커스가 따라옵니다).
        uint8    _bHandled{ SW_FALSE };
        uint8    _bCapturePointer{ SW_FALSE }; ///< 이 위젯이 포인터를 잡습니다(슬라이더 끌기). 뗄 때까지 이벤트가 이 위젯에만 갑니다.
        uint8    _bReleasePointer{ SW_FALSE };

        static UIReply makeHandled();
        static UIReply makeUnhandled();
        UIReply&       capturePointer();
        UIReply&       releasePointer();
        UIReply&       requestFocus( WidgetID widget );
        bool           isHandled() const { return _bHandled == SW_TRUE; }
    };
} // namespace sw
