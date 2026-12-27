/**
 * @file ActionBinding.h
 * @brief 입력 맵의 스키마 형식입니다. 액션 값 타입 · 바인딩 종류 · 트리거 · 페이즈 · 스틱 · 레이어 정의 · 액션 핸들 · 바인딩 하나(`ActionBinding`) · 가상 조이스틱 축 계산.
 * @details `InputMap.h` 에서 뗐다 — 발화 규칙(`InputTriggerEvaluator`) · 리매핑 · 글리프처럼 맵 본체 없이 바인딩만 보는 쪽이 맵 전체를 include 하지 않게 한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ActionBinding;

    // ------------------------------------------------------------------------------
    // 1) 스키마: 액션 값 타입, 바인딩 종류, 트리거, 페이즈, 데드존 모드
    // ------------------------------------------------------------------------------
    ENUM()
    enum class InputActionValueType : uint8
    {
        Boolean = 0, ///< 디지털 버튼 / On-Off
        Axis1D,      ///< 1차원 아날로그 축 [-1.0, +1.0]
        Axis2D,      ///< 2차원 평면 이동/시점 벡터
    };

    /**
     * @brief 입력 맵이 켜는 패드 가상 커서입니다(`<InputMap virtualCursor="RightStick">` 는 맵 전체, `<layer virtualCursor="LeftStick">` 은 그 레이어가 발화하는 동안, 적지 않으면 끔).
     * @details 명령형 게임(RTS · 도시 건설)이 패드만으로 커서를 쓰게 한다. 맵을 들고 있는 `InputSubsystem` 가 매 프레임 이 값대로 켜고 끈다 —
     *          게임 코드가 켜고 끄지 않으므로 서비스가 묶이는 시점 · 오브젝트 시작 순서에 기대지 않는다.
     *          가상 커서는 그 스틱과 패드 A · B 를 마우스 이동 · 왼쪽 · 오른쪽 버튼으로 바꾸므로, 맵이 같은 스틱 · 버튼을 액션에 따로 묶으면
     *          한 입력이 두 입력이 된다. 그래서 읽기가 그런 바인딩을 오류로 거절한다(`loadFromAsset`). 레이어에 적은 커서는 그 레이어와 함께 발화하는 바인딩만 본다 —
     *          허브 게임 하나에서 명령형 미니게임만 커서를 켠다(유니티 가상 마우스가 UI 모드에서만 도는 자리).
     */
    ENUM()
    enum class InputMapVirtualCursor : uint8
    {
        Off = 0,    ///< 가상 커서를 쓰지 않는다
        LeftStick,  ///< 왼쪽 스틱이 커서를 움직인다
        RightStick, ///< 오른쪽 스틱이 커서를 움직인다
    };

    // 바인딩 종류의 목록이다. 열거자(`BindingKind`)와 종류 표(`BindingKinds`, `ActionBinding.cpp`)가 여기서 나온다 — 종류를 더하면 여기 한 줄이고,
    // 그 종류를 평가하고(`InputMap::evaluateBindingDown`) 읽고 쓰는(`InputRemapSerializer.cpp`) 일은 각자의 갈래에 적는다.
    // 칸은 이름, 입력 맵 XML 의 바인딩 원소 이름(단축키는 `<bind modifier=…>` 라 단일 슬롯과 같다), 키 충돌 검사가 훑을 슬롯 수(0 이면 특정 키를 점유하지 않는다),
    // 키 하나로 다시 잡을 때 바뀌는 슬롯(`kNoRebind` 면 키 하나로는 못 바꾼다), 이번 프레임의 이동량인지(`BindingKinds::isRelative`), 슬롯이 받는 장치(`kAnyDevice` 면 아무 장치)다.
    // `kNoRebind` · `kAnyDevice` 는 표를 펼치는 `ActionBinding.cpp` 의 이름이다. 키보드 · 마우스 전용 칸은 파일 형식(`<chord>` · `<vector2d>` · `<virtualJoystick>`)이 슬롯을 키 · 마우스 버튼 이름으로만 적어서다.
    // clang-format off
#define SW_BINDING_KIND_LIST( X )                                                                                                                                                         \
    X( SingleSlot,        "bind",            1, 0,         false, kAnyDevice )                /* 단일 Key / MouseButton / GamepadButton */                                               \
    X( Axis1DComposite,   "axis1d",          2, kNoRebind, false, kAnyDevice )                /* 1D 축 합성 (Negative Slot: -1.0, Positive Slot: +1.0) */                                \
    X( Vector2DComposite, "vector2d",        4, kNoRebind, false, InputDeviceKind::Keyboard ) /* 2D 벡터 합성 (Up, Down, Left, Right 4방향) */                                           \
    X( GamepadStick2D,    "stick",           0, kNoRebind, false, kAnyDevice )                /* 게임패드 아날로그 스틱 (Left / Right) */                                                \
    X( Chord,             "chord",           2, 1,         false, InputDeviceKind::Keyboard ) /* 조합 키 (Modifier Slot + Trigger Slot) */                                               \
    X( MouseDelta2D,      "mouseDelta",      0, kNoRebind, true,  kAnyDevice )                /* 마우스 2D 센서 델타 (FPS/TPS 룩 벡터) */                                                \
    X( Shortcut,          "bind",            1, 0,         false, InputDeviceKind::Keyboard ) /* 다중 수정자 마스크 + 키 조합 (Ctrl + Shift + Key) */                                    \
    X( AnyKey,            "anyKey",          0, kNoRebind, false, kAnyDevice )                /* 임의의 키/버튼 입력 ("Press Any Key") */                                                \
    X( VirtualJoystick2D, "virtualJoystick", 1, kNoRebind, false, InputDeviceKind::Mouse )    /* 마우스 드래그 기반 가상 조이스틱(온스크린 스틱 프로토타이핑/테스트용) */                \
    X( MouseWheel1D,      "mouseWheel",      0, kNoRebind, true,  kAnyDevice )                /* 마우스 휠 이번 프레임 이동량(한 칸 = 1, 위가 +)을 읽는 1D 축. 핫바 넘기기와 확대에 쓴다. */ \
    X( GamepadGyro2D,     "gyro",            0, kNoRebind, true,  InputDeviceKind::Gamepad )  /* 패드 자이로가 이번 프레임에 돈 각(도). x = 오른쪽, y = 아래(마우스 이동과 같은 부호). `_holdAction` 이 있으면 조준 중 판정에 씁니다. */
    // clang-format on

#define SW_BINDING_KIND_ENUMERATOR( id, xmlName, conflictSlotCount, rebindSlotIndex, bRelative, slotDevice ) id,
    /** @brief 바인딩 종류입니다(`SW_BINDING_KIND_LIST`). */
    ENUM()
    enum class BindingKind : uint8
    {
        SW_BINDING_KIND_LIST( SW_BINDING_KIND_ENUMERATOR )
        Count, ///< 종류 개수. 저장하지 않는다.
    };
#undef SW_BINDING_KIND_ENUMERATOR

    /**
     * @struct BindingKinds
     * @brief `BindingKind` 하나에 딸린 값을 모아 둔 테이블입니다. 줄은 열거자와 같은 목록(`SW_BINDING_KIND_LIST`)에서 나온다.
     *
     * [왜 테이블인가]
     * 종류마다 딸린 값(충돌 검사의 슬롯 수, 저장과 로드에 쓰는 이름)을 switch 여러 곳에 흩어 두면
     * 종류를 늘릴 때 고칠 곳이 흩어지고 값끼리 어긋납니다. 그래서 목록을 기준으로 두고 열거자와 표의 줄을 함께 냅니다.
     *
     * [왜 리플렉션을 쓰지 않는가]
     * 키 이름은 `getEnumName`(리플렉션 레지스트리)으로 얻지만, 여기서는 쓰지 않습니다.
     * 첫째, XML 원소 이름("bind", "axis1d")은 파일 포맷이라 열거자 이름과 일부러 다릅니다.
     * 둘째, 레지스트리는 엔진 서비스가 바인딩되어 있어야 답합니다. 바인딩되지 않은 채 저장하면
     * 키 이름이 "Unknown" 이 되듯 종류 이름도 "Unknown" 이 되어 저장이 조용히 망가집니다.
     * 저장 경로가 서비스 바인딩에 기대야 할 이유는 없고, 작은 테이블이라 직접 두는 비용도 작습니다.
     */
    struct SW_API BindingKinds
    {
        /** @brief 입력 맵 XML 의 바인딩 원소 이름입니다(`<bind>` · `<axis1d>` …). 저장과 로드가 이 이름 하나를 함께 쓴다. 단축키는 `<bind>` 라 단일 슬롯과 이름이 같다. */
        static const utf8* toName( BindingKind kind );
        /** @brief 원소 이름으로 종류를 찾습니다. `bind` 는 `SingleSlot`(단축키인지는 `modifier` 특성이 정한다)이고, 모르는 이름이면 `BindingKind::Count` 를 반환합니다. */
        static BindingKind fromName( string_view name );
        /**
         * @brief 이 종류에서 키 충돌 검사가 훑어야 할 슬롯 수입니다.
         * @details "쓰는 슬롯 수"가 아니다. 스틱, 마우스 델타, AnyKey 는 슬롯을 쓰더라도 특정 키를 점유하지 않으므로
         *          충돌 대상이 아니라서 0 이다. 이름을 `getSlotCount` 로 줄이면 이 차이를 모르는 사람이 슬롯 순회에 쓰게 된다.
         */
        static uint32 getConflictSlotCount( BindingKind kind );

        /**
         * @brief 키 하나를 새로 잡았을 때(`InputMap::rebindKey`, 에디터의 Rebind) 그 키가 들어갈 슬롯을 반환합니다.
         * @details 단일 슬롯과 Shortcut 은 0, Chord 는 방아쇠(1)이고 수식 키는 그대로 둔다.
         *          합성 축, 스틱, 마우스 델타, AnyKey 는 키 하나로 바꿀 수 없어 없음이다.
         */
        [[nodiscard]] static optional<uint32> findRebindSlotIndex( BindingKind kind );
        /**
         * @brief 이 종류의 슬롯이 `slot` 의 장치를 담을 수 있으면 true 입니다.
         * @details 조합 키 · 단축키 · 2D 합성은 키보드 키만, 가상 조이스틱은 마우스 버튼만 받는다. 파일 형식이 그 슬롯을 키 · 마우스 버튼 이름으로 적으므로
         *          리바인드가 패드 버튼을 넣으면 저장이 엉뚱한 키로 바뀐다. 리바인드와 저장(`InputMapXML`)이 이 판정 하나를 쓴다.
         */
        [[nodiscard]] static bool canHoldSlot( BindingKind kind, const InputKey& slot );
        /**
         * @brief 이번 프레임의 이동량을 내는 종류(마우스 이동, 휠)인지 묻습니다.
         * @details 이동량은 [-1, 1] 로 묶지 않고, 액션 값 단계의 전역 축 반전(`InputAccessibilitySettings::_bInvertX/Y`)도 걸지 않는다.
         *          휠 두 칸은 2 이고, 시점 반전이 확대나 핫바 방향을 뒤집지도 않는다.
         *          마우스 이동의 반전은 그 바인딩 평가에서 한 번만 적용한다.
         */
        static bool isRelative( BindingKind kind );
        /**
         * @brief 바인딩 하나가 이동량으로 쓰이는지 묻습니다. 종류가 이동량이거나, 스틱에 배율 · 프레임 시간 곱이 걸린 것입니다.
         * @details 스틱 값에 배율(`_axisScale`)이나 프레임 시간 곱을 걸면 [-1, 1] 을 넘는 시점 속도(픽셀/프레임)가 되므로 묶지 않는다.
         *          마우스 이동과 같은 쪽으로 합쳐져 한 `Look` 액션에 둘을 함께 묶을 수 있다.
         */
        static bool isRelative( const ActionBinding& binding );
    };

    ENUM()
    enum class ConflictResolution : uint8
    {
        Swap = 0,     ///< 기존 액션과 새 액션의 키를 서로 맞바꾼다.
        Override,     ///< 기존 액션에서 그 키를 쓰는 바인딩을 통째로 지우고 새 액션에만 할당한다(슬롯만 비우면 저장할 수 없는 `Unknown` 이 남는다).
        AddSecondary, ///< 기존 액션은 그대로 두고 새 액션에 바인딩을 하나 더한다(기본 목록에도 들어가 되돌리기가 지우지 않는다).
    };

    ENUM( Invalid = Count )
    enum class ActionTrigger : uint8
    {
        Pressed = 0,
        Released,
        Down,
        HoldThreshold,
        HoldAndRelease, ///< 임계 시간 이상 누르고 있다가 뗀 순간 발화한다(차지 샷).
        Tap,            ///< 짧게 눌렀다 뗀 순간 발화한다(회피, 대시).
        Pulse,          ///< 누르고 있는 동안 주기적으로 반복 발화한다(연사).
        DoubleTap,      ///< 같은 키를 짧은 시간 안에 두 번 탭하면 발화한다. 마우스 슬롯은 두 누름이 가까워야 한다(더블클릭).
        Repeat,         ///< 처음 누를 때 한 번 발화하고, navRepeatDelay 뒤부터 navRepeatRate 간격으로 반복 발화한다(UI 내비게이션).
        MultiTap,       ///< 같은 키를 누름 사이 간격 안에 N 번(`ActionBinding::_tapCount`) 누르면 발화한다(유니티 MultiTap). DoubleTap 은 N = 2 인 경우다.
        /**
         * @brief 누른 뒤 포인터가 끌기 문턱(`InputSettings::_dragThreshold`) 안에 머문 채 뗀 순간 발화한다(클릭과 끌기를 가른다 — RTS 선택 상자, 에디터 뷰포트 우클릭 메뉴).
         * @details 포인터가 없는 슬롯(키 · 패드)은 끌 수 없으므로 뗀 순간과 같다. 누름 위치는 그 누름의 마우스 위치다.
         */
        Click,
        /** @brief 누른 채 포인터가 끌기 문턱을 처음 넘은 프레임에 한 번 발화한다(끌기 시작). 끄는 동안은 `isActionDown` 으로 읽는다. 포인터가 없는 슬롯은 발화하지 않는다. */
        Drag,
        Count,
    };

    ENUM()
    enum class ActionPhase : uint8
    {
        None = 0,
        Started,   ///< 입력을 처음 감지했다(0.0 에서 0 이 아닌 값으로, 또는 Down 시작).
        Ongoing,   ///< 입력이 이어지며 트리거를 기다린다(Hold 진행 중).
        Triggered, ///< 트리거 조건을 만족한 순간 발화한다(Performed).
        Completed, ///< 트리거가 발화한 뒤 입력이 정상적으로 해제됐다.
        Canceled,  ///< 트리거 조건을 채우기 전에 입력이 해제됐다(예: Hold 시간 미달).
    };

    ENUM()
    enum class GamepadStick : uint8
    {
        Left  = 0,
        Right = 1,
    };

    /**
     * @brief 스틱 바인딩이 내는 성분입니다(`<stick axis="Y">`). `Both` 는 2D 값이고, `X` · `Y` 는 그 성분 하나를 1D 축 값으로 냅니다.
     * @details 언리얼의 `Gamepad_RightY` 키, 유니티 Input System 의 `<Gamepad>/rightStick/y` 경로에 해당한다. 확대처럼 1D 액션이 스틱 한 축을 읽을 때 쓴다.
     *          `scaleByDelta` 와 함께 쓰면 값이 초당 양(확대 칸/초)이 된다 — 칸 단위 액션에 스틱 값을 매 프레임 그대로 넣으면 너무 빠르다.
     */
    ENUM()
    enum class GamepadStickAxis : uint8
    {
        Both = 0, ///< 2D 값(x, y)
        X,        ///< 가로 성분을 1D 값으로
        Y,        ///< 세로 성분(위가 +)을 1D 값으로
    };

    namespace InputMapDefaults
    {
        inline constexpr utf8 kTitleLayerName[]      = "Title";
        inline constexpr utf8 kReloadShadersAction[] = "ReloadShaders";
        inline constexpr utf8 kReloadGameAction[]    = "ReloadGame";
        inline constexpr utf8 kReloadEditorAction[]  = "ReloadEditor";
        // 개발 콘솔 디버그 키 맵(`default.input.xml`)의 기본값이다. 여는 키는 늘 켜진 Debug 레이어에 두고, 나머지 키는 콘솔이 열려 있는 동안만 켜지는 DevConsole 레이어에 둔다.
        inline constexpr utf8 kDevConsoleLayerName[]            = "DevConsole";
        inline constexpr utf8 kDevConsoleToggleAction[]         = "DevConsoleToggle";
        inline constexpr utf8 kDevConsoleCloseAction[]          = "DevConsoleClose";
        inline constexpr utf8 kDevConsoleSubmitAction[]         = "DevConsoleSubmit";
        inline constexpr utf8 kDevConsoleCompleteAction[]       = "DevConsoleComplete";
        inline constexpr utf8 kDevConsoleHistoryBackAction[]    = "DevConsoleHistoryBack";
        inline constexpr utf8 kDevConsoleHistoryForwardAction[] = "DevConsoleHistoryForward";
        inline constexpr utf8 kDevConsoleDeleteBackwardAction[] = "DevConsoleDeleteBackward";
        // 판정 문턱(더블클릭 · 홀드 · 끌기 · 반복)은 여기 두지 않는다 — 엔진 설정 `_input`(`InputSettings`)의 필수 칸이다.
        // 스틱 데드존 기본값도 여기 두지 않는다. 엔진 설정 `_input._stickDeadzone` 이다.
    } // namespace InputMapDefaults

    /// @brief XML 레이어 정의입니다(우선순위, enabled, blockLower, alwaysOn).
    struct LayerDef
    {
        hashed_string          _name;
        int32                  _priority;
        InputMapVirtualCursor  _virtualCursor; ///< 이 레이어가 발화하는 동안 켜는 가상 커서(`InputMap::getVirtualCursorStick`)
        uint32                 _sourceIndex;   /**< 이 레이어를 정의한 묶음 파일의 번호입니다(`InputMap::getSourceAssetPath`). 패널 저장이 원래 파일로 돌려보낸다. */
        uint8                  _bEnabled    : 1;
        uint8                  _bBlockLower : 1; /**< 켜져 있으면 우선순위가 낮거나 스택 아래에 있는 레이어를 비활성화합니다. */
        uint8                  _bAlwaysOn   : 1; /**< 스택이나 enableOnlyLayer 에 영향받지 않고 항상 활성입니다. */
        [[maybe_unused]] uint8 _reserved    : 5;

        LayerDef()
            : _name{}
            , _priority{ 0 }
            , _virtualCursor{ InputMapVirtualCursor::Off }
            , _sourceIndex{ 0 }
            , _bEnabled{ SW_TRUE }
            , _bBlockLower{ SW_FALSE }
            , _bAlwaysOn{ SW_FALSE }
            , _reserved{ 0 } {}
    };

    /**
     * @struct ActionHandle
     * @brief 해시맵을 거치지 않고 O(1) 로 액션 상태를 읽는 핸들입니다.
     */
    struct ActionHandle
    {
        static constexpr uint32 kInvalidIndex = constant::invalid_index::kUint32;

        uint32 _index{ kInvalidIndex };
        uint32 _generation{ 0 };

        constexpr bool isValid() const { return _index != kInvalidIndex; }
    };

    /**
     * @struct ActionBinding
     * @brief 단일 슬롯, 합성 축, 스틱, 조합 키, 마우스 룩을 모두 표현하는 통합 바인딩입니다.
     */
    struct ActionBinding
    {
        /** @brief `_cachedLayerIndex` 가 아직 정해지지 않았음을 나타내는 무효값입니다. */
        static constexpr uint32 kInvalidLayerIndex = constant::invalid_index::kUint32;

        hashed_string    _layer{};
        BindingKind      _kind{ BindingKind::SingleSlot };
        ActionTrigger    _trigger{ ActionTrigger::Pressed };
        uint8            _deviceIndex{ 0 };
        uint8            _modifierMask{ 0 }; /**< ModifierKey::Ctrl | Shift | Alt | Super */
        hashed_string    _holdAction{};      /**< GamepadGyro2D: 조준 중을 판정할 액션 */
        InputKey         _arrSlot[4]{};      /**< SingleSlot[0], Axis1D[0=Neg,1=Pos], Vector2D[0=Up,1=Down,2=Left,3=Right], Chord[0=Mod,1=Trig] */
        GamepadStick     _stick{ GamepadStick::Left };
        GamepadStickAxis _stickAxis{ GamepadStickAxis::Both }; /**< GamepadStick2D: 내는 성분. X · Y 면 그 성분이 1D 값(x)이다. */
        float32          _deadzone{ 0.0f };                    /**< Vector2DComposite · VirtualJoystick2D 의 안쪽 데드존. 스틱은 `_stickDeadzone` 이다. */
        /** @brief GamepadStick2D 의 안쪽 데드존입니다. 비면 엔진 입력 설정 `_stickDeadzone` 을 쓴다(언리얼 Enhanced Input 의 프로젝트 기본 데드존 자리). 저장도 비운 채 한다. */
        optional<float32> _stickDeadzone{};
        float32           _outerDeadzone{ 1.0f };
        float32           _responseExponent{ 1.0f };
        float32           _scale{ 1.0f };           /**< MouseDelta2D · MouseWheel1D: 감도 배율. VirtualJoystick2D: 드래그 반경(px). */
        float2            _axisScale{ 1.0f, 1.0f }; /**< GamepadStick2D: 축마다 배율(언리얼 Enhanced Input 의 Scale). 마우스 Y 는 아래가 +라 스틱을 Look 에 묶으려면 Y 를 음수로 둔다. */
        uint8             _bScaleByDelta : 1;       /**< GamepadStick2D: 프레임 시간을 곱한다(Scale By Delta Time). 배율을 초당 값(픽셀/초)으로 적을 수 있다. */
        /** @brief 바인딩 값의 부호를 뒤집습니다(언리얼 Negate 모디파이어, 유니티 Invert 프로세서). 눌림과 발화는 그대로이고 값만 바뀐다. */
        uint8         _bNegate           : 1;
        mutable uint8 _bJoystickAnchored : 1; /**< VirtualJoystick2D 전용입니다. 드래그 중이라 앵커가 잡혀 있는지 나타냅니다. */
        /**
         * @brief 이 바인딩의 발화 시간(초)입니다. 0 이면 엔진 입력 설정의 값을 씁니다(`InputTriggerEvaluator::getEffectiveTriggerTime`).
         * @details Hold · HoldAndRelease 는 누를 시간, Tap 은 떼야 할 최대 시간, Pulse 는 반복 간격, DoubleTap 은 두 누름 사이 최대 간격이다.
         *          언리얼 Enhanced Input 의 트리거마다 시간(Hold Time Threshold · Tap Release Time Threshold · Pulse Interval),
         *          유니티 Input System 의 Interaction 마다 duration 에 해당한다. 같은 맵에서 짧은 차지와 긴 차지를 함께 쓸 수 있다.
         */
        Duration _triggerTime{};
        /** @brief MultiTap 이 발화하는 누름 횟수입니다(2 이상). 다른 트리거는 쓰지 않는다. XML 의 `taps` 속성이며 기본값 2 는 적지 않는다. */
        uint8          _tapCount{ 2 };
        mutable uint32 _cachedLayerIndex{ kInvalidLayerIndex }; /**< `_listLayerEntry` 의 안정된 인덱스입니다. 포인터가 아니라 인덱스라서 재할당되어도 안전합니다. */
        mutable float2 _joystickAnchor{ 0.0f, 0.0f };           /**< VirtualJoystick2D 전용입니다. 드래그를 시작한 순간의 마우스 위치(플로팅 앵커)입니다. */

        ActionBinding()
            : _bScaleByDelta{ SW_FALSE }
            , _bNegate{ SW_FALSE }
            , _bJoystickAnchored{ SW_FALSE }
        {
        }

        /**
         * @brief 맵 정의로서 같은 바인딩이면 true 입니다(재배치 판정, `InputMap::isActionRemapped`).
         * @details 평가가 바꾸는 칸(`mutable` 앵커 · 캐시한 레이어 번호)은 보지 않는다. 칸을 더하면 여기에도 더한다.
         */
        bool hasSameDefinition( const ActionBinding& other ) const
        {
            bool bSame = _layer == other._layer && _kind == other._kind && _trigger == other._trigger && _deviceIndex == other._deviceIndex && _modifierMask == other._modifierMask;
            for ( uint32 slotIndex = 0; bSame && slotIndex < SW_COUNT_OF( _arrSlot ); ++slotIndex )
            {
                bSame = _arrSlot[slotIndex] == other._arrSlot[slotIndex];
            }
            bSame = bSame && _stick == other._stick && _stickAxis == other._stickAxis && _deadzone == other._deadzone && _stickDeadzone == other._stickDeadzone;
            bSame = bSame && _outerDeadzone == other._outerDeadzone && _responseExponent == other._responseExponent && _scale == other._scale && _axisScale == other._axisScale;
            return bSame && _holdAction == other._holdAction && _bScaleByDelta == other._bScaleByDelta && _bNegate == other._bNegate && _triggerTime == other._triggerTime && _tapCount == other._tapCount;
        }

        /** @brief 누를 수 있는 슬롯 하나(키 · 마우스 단추 · 패드 단추)인 바인딩입니다. */
        bool isButton() const { return _kind == BindingKind::SingleSlot; }
        /** @brief 축 값을 낼 수 있는 바인딩(합성 축 · 스틱 · 마우스 이동)입니다. */
        bool isAxis() const
        {
            const bool bComposite = _kind == BindingKind::Axis1DComposite || _kind == BindingKind::Vector2DComposite;
            const bool bPointer   = _kind == BindingKind::MouseDelta2D || _kind == BindingKind::GamepadGyro2D;
            return bComposite || bPointer || _kind == BindingKind::GamepadStick2D;
        }

        /**
         * @brief 이 바인딩이 읽는 장치 종류입니다 — 스틱은 패드, 마우스 이동 · 휠 · 가상 조이스틱은 마우스, 나머지는 첫 슬롯의 장치입니다.
         * @details 자동화의 `ActionAxis device=…` 재생과 시나리오 녹화가 이 규칙 하나로 바인딩을 고른다(두 곳이 같은 switch 를 따로 들었다).
         */
        InputDeviceKind getDeviceKind() const
        {
            switch ( _kind )
            {
                case BindingKind::GamepadStick2D:
                case BindingKind::GamepadGyro2D:
                    return InputDeviceKind::Gamepad;
                case BindingKind::MouseDelta2D:
                case BindingKind::MouseWheel1D:
                case BindingKind::VirtualJoystick2D:
                    return InputDeviceKind::Mouse;
                default:
                    return _arrSlot[0]._deviceKind;
            }
        }
    };

    /**
     * @struct StickDeadzone
     * @brief 스틱 · 가상 조이스틱 · 가상 커서가 함께 쓰는 데드존 곡선입니다(언리얼 Enhanced Input 의 Dead Zone 모디파이어와 같은 꼴).
     */
    struct StickDeadzone final
    {
        /** @brief 이보다 좁은 데드존 구간은 0 으로 나누지 않으려고 구간 없음(가득 참)으로 본다. */
        static constexpr float32 kMinDeadRange = MathUtil::kLooseEpsilon;

        /** @brief 크기 @p magnitude(0 이상)를 [@p inner, @p outer] 구간에서 0 ~ 1 로 펴고 응답 지수 @p exponent 를 겁니다. 안쪽 데드존 이하면 0 입니다. */
        static float32 shapeMagnitude( float32 magnitude, float32 inner, float32 outer, float32 exponent ) noexcept
        {
            if ( magnitude <= inner )
                return 0.0f;
            const float32 deadRange = outer - inner;
            float32       norm      = deadRange > kMinDeadRange ? MathUtil::clamp( ( magnitude - inner ) / deadRange, 0.0f, 1.0f ) : 1.0f;
            if ( exponent != 1.0f && exponent > 0.0f )
                norm = MathUtil::pow( norm, exponent );
            return norm;
        }

        /** @brief 원형 데드존입니다. 방향은 두고 크기만 `shapeMagnitude` 로 바꿉니다. */
        static float2 applyRadialDeadzone( float2 value, float32 inner, float32 outer, float32 exponent ) noexcept
        {
            const float32 magnitude = MathUtil::sqrt( value._x * value._x + value._y * value._y );
            if ( magnitude <= inner || magnitude < MathUtil::kLooseEpsilon )
                return float2{ 0.0f, 0.0f };
            const float32 scale = shapeMagnitude( magnitude, inner, outer, exponent ) / magnitude;
            return float2{ value._x * scale, value._y * scale };
        }
    };

    /**
     * @struct VirtualJoystick
     * @brief 마우스 드래그나 터치 기반 가상 조이스틱(`BindingKind::VirtualJoystick2D`)의 2D 축 계산입니다. 앵커 중심점, 현재 위치, 반경, 데드존으로 정규화된 2D 벡터를 구합니다.
     * @details 반경 · 데드존은 바인딩(`<virtualJoystick>`)이 정한다. 여기에 기본값을 두면 바인딩이 적지 않은 값을 코드가 채운다.
     */
    struct VirtualJoystick final
    {
        /** @brief 반경이 0 에 가까우면 0 으로 나누지 않게 대신 쓰는 반경(픽셀)입니다. */
        static constexpr float32 kFallbackRadius = 64.0f;

        /** @brief 현재 위치를 [-1.0, 1.0] 범위의 2D 축 벡터로 바꿉니다. */
        static float2 computeVector( const float2 anchor, const float2 currentPosition, const float32 radius, const float32 deadzone, const float32 outerDeadzone ) noexcept
        {
            const float32 effectiveRadius = radius > MathUtil::kLooseEpsilon ? radius : kFallbackRadius;
            const float2  offset{ ( currentPosition._x - anchor._x ) / effectiveRadius, ( currentPosition._y - anchor._y ) / effectiveRadius };
            const float32 maxRadius = ( outerDeadzone > deadzone ) ? outerDeadzone : 1.0f;
            return StickDeadzone::applyRadialDeadzone( offset, deadzone, maxRadius, 1.0f );
        }
    };
} // namespace sw
