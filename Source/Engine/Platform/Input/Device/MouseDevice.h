/**
 * @file MouseDevice.h
 * @brief 포인터 입력 장치입니다. 표준 마우스(버튼, 좌표, 1:1 원시 델타, 휠, 커서 모드)와 터치 스크린.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Device/InputButtonState.h"
#include "Engine/Platform/Input/IInputDevice.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 마우스 커서 잠금과 클리핑 모드입니다. */
    ENUM()
    enum class MouseLockMode : uint8
    {
        None = 0,
        ConfinedToWindow,
        LockedInCenter,
    };

    /**
     * @class MouseDevice
     * @brief 마우스 버튼, 좌표, 센서 델타, 커서 상태를 맡는 IInputDevice 구현입니다.
     */
    class SW_API MouseDevice : public IInputDevice
    {
    public:
        static constexpr float32 kMaxSmoothing = 0.99f; ///< 1 이면 커서가 멈춘다

        /**
         * @brief 스무딩과 가속 설정값이 기준으로 삼는 시간(60 Hz 한 프레임)입니다.
         * @details 설정값의 뜻은 "이 시간 동안 남기는 비율" 입니다. 프레임이 길든 짧든 같은 시간이 지나면 같은 만큼 따라옵니다.
         */
        static constexpr float32 kSmoothingReferenceSeconds = 1.0f / 60.0f;

        MouseDevice();
        ~MouseDevice() override = default;

        MouseDevice( const MouseDevice& )            = delete;
        MouseDevice& operator=( const MouseDevice& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) IInputDevice 수명 주기
        // ------------------------------------------------------------------------------
        InputDeviceType getDeviceType() const override { return InputDeviceType::Mouse; }
        string_view     getDeviceName() const override { return "Mouse"; }
        bool            isConnected() const override { return true; }

        void poll( float32 deltaTime ) override;
        void onFrameBegin( float32 deltaTime ) override;
        /** @brief 이번 프레임의 이동(`getMovementDelta`)에 가속과 스무딩을 한 번 적용해 `getSmoothDelta` 를 갱신합니다. */
        void onEventsDispatched( float32 deltaTime ) override;
        void onFrameEnd() override;
        void resetState() override;
        void hideFrameEdges() override;
        void restoreFrameEdges() override;

        bool isControlDown( uint16 controlIndex ) const override;
        bool wasControlPressed( uint16 controlIndex ) const override;
        bool wasControlReleased( uint16 controlIndex ) const override;

        // ------------------------------------------------------------------------------
        // 2) 마우스 전용 쿼리
        // ------------------------------------------------------------------------------
        bool isButtonDown( MouseButton button ) const { return _buttons.isDown( static_cast<size_t>( button ) ); }
        bool wasButtonPressed( MouseButton button ) const { return _buttons.wasPressed( static_cast<size_t>( button ) ); }
        bool wasButtonReleased( MouseButton button ) const { return _buttons.wasReleased( static_cast<size_t>( button ) ); }
        bool wasAnyButtonPressed() const { return _buttons.wasAnyPressed(); }

        int2   getPosition() const { return _mouse; }
        int32  getPositionX() const { return _mouse._x; }
        int32  getPositionY() const { return _mouse._y; }
        int2   getDelta() const { return _delta; }
        float2 getRawDelta() const { return _rawDelta; }
        /**
         * @brief 이번 프레임의 이동량입니다. 원시 원천이 있으면 원시 델타(화면 경계에 막히지 않음)만 쓰고, 없으면 위치 차이입니다.
         * @details 원시 원천은 값이 아니라 출처로 정한다 — 플랫폼이 원시 입력을 등록했고(`setRawMotionSource`) 그 뒤 원시 이동 보고가 실제로
         *          한 번이라도 왔거나, 이번 프레임에 원시 이동 이벤트(`addRawDelta`)가 왔을 때다. 원시 원천 프레임의 합이 0 이어도 위치 차이로 넘어가지 않는다
         *          (언리얼 HighPrecisionMouseMode 와 같다). 등록만 하고 보고가 오지 않는 환경(원격 데스크톱 · 원격 제어 도구 · 터치가 흉내 낸 마우스는
         *          WM_INPUT 없이 커서만 옮긴다)에서는 위치 차이를 쓴다 — 등록 성공만 믿으면 시선이 멈췄다(감사 P-1). SDL 도 원시 입력이 없으면
         *          커서를 가운데로 되돌리는 상대 모드(`SDL_HINT_MOUSE_RELATIVE_MODE_WARP`)로 읽는다.
         *          스무딩과 InputMap 의 마우스 델타 바인딩이 같은 규칙으로 읽습니다.
         */
        float2 getMovementDelta() const;
        /**
         * @brief 플랫폼이 원시 마우스 입력을 등록했는지 선언합니다(Win32 `RegisterRawInputDevices` 성공 · 해제). 원시 보고를 기다리는 표시는 바꿀 때마다 지운다.
         * @details 등록만으로는 원천이 되지 않는다 — 등록 뒤 첫 원시 이동 보고(`addRawDelta`)가 원천을 확정한다(`getMovementDelta`).
         */
        void setRawMotionSource( bool bActive )
        {
            _bRawMotionSource    = bActive ? SW_TRUE : SW_FALSE;
            _bRawMotionConfirmed = SW_FALSE;
        }
        /** @brief 플랫폼이 원시 입력을 등록해 두었으면 true 입니다(보고가 왔는지와 무관 — `isRawMotionConfirmed`). */
        bool isRawMotionSource() const { return _bRawMotionSource == SW_TRUE; }
        /** @brief 등록 뒤 원시 이동 보고가 왔으면 true 입니다. 이 동안 원시 델타만 이동으로 쓴다. */
        bool isRawMotionConfirmed() const { return _bRawMotionSource == SW_TRUE && _bRawMotionConfirmed == SW_TRUE; }
        /** @brief 가속과 스무딩을 적용한 이번 프레임의 이동량입니다. 프레임당 한 번 갱신합니다(`onEventsDispatched`). */
        float2 getSmoothDelta() const { return _smoothDelta; }

        /**
         * @brief 스무딩 설정값 [0, 0.99] 입니다. 0 이면 스무딩하지 않습니다.
         * @details 값은 `kSmoothingReferenceSeconds`(1/60 초) 동안 이전 속도를 남기는 비율이다. 시간 상수는
         *          τ = -kSmoothingReferenceSeconds / ln( factor ) 이고(0.5 → 24 ms, 0.9 → 158 ms), 한 프레임의 계수는
         *          1 - exp( -dt / τ ) = 1 - factor^( dt / kSmoothingReferenceSeconds ) 이다. 60 Hz 에서는 계수가 1 - factor 이며,
         *          프레임 레이트와 폴링 레이트에는 영향받지 않는다.
         */
        float32 getSmoothing() const { return _smoothingFactor; }
        void    setSmoothing( float32 factor ) { _smoothingFactor = factor < 0.0f ? 0.0f : ( factor > kMaxSmoothing ? kMaxSmoothing : factor ); }
        /**
         * @brief 가속 지수입니다. 1 이면 가속하지 않습니다.
         * @details 속도를 `kSmoothingReferenceSeconds` 당 픽셀로 측정한 값 s 가 1 보다 크면 이동에 s^( power - 1 ) 을 곱한다.
         *          시간 기준이라 프레임 레이트와 폴링 레이트에는 영향받지 않는다.
         */
        float32 getAcceleration() const { return _accelerationPower; }
        void    setAcceleration( float32 power ) { _accelerationPower = power < 1.0f ? 1.0f : power; }

        float32 getMouseWheel() const { return _mouseWheelDelta; }
        float32 getMouseWheelHorizontal() const { return _mouseWheelHorizontalDelta; }

        bool isPointerInside() const { return _bPointerInside == SW_TRUE; }
        bool wasPointerEntered() const { return _bPointerEntered == SW_TRUE; }
        bool wasPointerLeft() const { return _bPointerLeft == SW_TRUE; }

        MouseLockMode getLockMode() const { return _lockMode; }
        void          setLockMode( MouseLockMode mode ) { _lockMode = mode; }
        bool          isCursorVisible() const { return _bCursorVisible == SW_TRUE; }
        void          setCursorVisible( bool bVisible ) { _bCursorVisible = bVisible ? SW_TRUE : SW_FALSE; }

        void setClipSubRect( int32 left, int32 top, int32 right, int32 bottom )
        {
            _clipSubRectLeft   = left;
            _clipSubRectTop    = top;
            _clipSubRectRight  = right;
            _clipSubRectBottom = bottom;
            _bHasSubRect       = SW_TRUE;
        }
        void clearClipSubRect()
        {
            _clipSubRectLeft   = 0;
            _clipSubRectTop    = 0;
            _clipSubRectRight  = 0;
            _clipSubRectBottom = 0;
            _bHasSubRect       = SW_FALSE;
        }
        bool hasClipSubRect() const { return _bHasSubRect == SW_TRUE; }
        bool tryGetClipSubRect( int32& outLeft, int32& outTop, int32& outRight, int32& outBottom ) const
        {
            outLeft   = _clipSubRectLeft;
            outTop    = _clipSubRectTop;
            outRight  = _clipSubRectRight;
            outBottom = _clipSubRectBottom;
            return _bHasSubRect == SW_TRUE;
        }

        // ------------------------------------------------------------------------------
        // 3) OS 이벤트 처리기
        // ------------------------------------------------------------------------------
        void setButtonDown( MouseButton button, bool bDown ) { _buttons.setDown( static_cast<size_t>( button ), bDown ); }
        void setPosition( int32 x, int32 y );
        /**
         * @brief 이번 프레임의 델타를 바꾸지 않고 위치만 옮깁니다.
         * @details 가운데 고정 잠금이 커서를 가운데로 되돌릴 때 쓴다. 되돌림은 사용자가 움직인 것이 아니므로 델타가 되면
         *          안 된다. 다음 프레임의 델타는 이 위치에서부터 측정한다.
         */
        void setPositionWithoutDelta( int32 x, int32 y );
        void addRawDelta( float32 dx, float32 dy );
        void addWheelDelta( float32 delta );
        void addHorizontalWheelDelta( float32 delta );
        void setPointerInsideState( bool bInside );

    private:
        /** @brief 이번 프레임에 쌓인 원시 이동 · 휠을 지웁니다(프레임 시작 · 끝, 리셋, 순간 값 숨기기). */
        void clearFrameMotion();

    private:
        static constexpr size_t kButtonCount = kEnumCount<MouseButton>;

        /** @brief `hideFrameEdges` 가 따로 둔 이번 프레임의 순간 값입니다. */
        struct HiddenFrame
        {
            InputButtonState<kButtonCount> _buttons{};
            int2                           _delta{};
            float2                         _rawDelta{};
            float2                         _smoothDelta{};
            float32                        _wheel{ 0.0f };
            float32                        _wheelHorizontal{ 0.0f };
            uint8                          _bRawMotionThisFrame{ SW_FALSE };
            uint8                          _bPointerEntered{ SW_FALSE };
            uint8                          _bPointerLeft{ SW_FALSE };
        };

        HiddenFrame                    _hiddenFrame;
        InputButtonState<kButtonCount> _buttons;                   /**< MouseButton 번호의 눌림 · 순간 비트입니다. 순간은 onFrameBegin/onFrameEnd 에서 지운다. */
        int2                           _mouse;                     /**< 현재 프레임의 마우스 화면 좌표입니다(창 클라이언트 기준). */
        int2                           _previousMouse;             /**< 직전 프레임의 마우스 좌표입니다. 델타 계산에 씁니다. */
        int2                           _delta;                     /**< 이번 프레임의 좌표 이동량(_mouse - _previousMouse)입니다. 화면 경계에 막히면 실제 이동보다 작습니다. */
        float2                         _rawDelta;                  /**< OS 원시(Raw Input) 델타 누적값입니다. 화면 경계에 막히지 않는 실제 이동량이라 FPS 카메라 룩에 알맞습니다. */
        float2                         _smoothDelta;               /**< 가속과 스무딩(EMA)을 적용한 이번 프레임 이동량입니다. getSmoothDelta() 가 반환하는 값입니다. */
        float2                         _smoothVelocity;            /**< 스무딩한 속도(픽셀/초)입니다. EMA 를 속도에 걸기 때문에 프레임 길이가 달라도 단위가 섞이지 않습니다. */
        float32                        _smoothingFactor;           /**< 스무딩 설정값 [0.0, 0.99] 입니다. 1/60 초 동안 남기는 비율이며, 0 이면 스무딩 없이 이동을 그대로 씁니다. */
        float32                        _accelerationPower;         /**< 마우스 가속 지수입니다. 1.0 이면 가속이 없고, 클수록 빠르게 움직일 때 델타가 더 커집니다. */
        float32                        _mouseWheelDelta;           /**< 이번 프레임 세로 휠 회전량. getMouseWheel() 이 반환하는 값. */
        float32                        _mouseWheelHorizontalDelta; /**< 이번 프레임 가로 휠(틸트) 회전량. */
        int32                          _clipSubRectLeft;           /**< 마우스 클리핑 서브 영역입니다(클라이언트 좌표 기준, setClipSubRect 로 설정). */
        int32                          _clipSubRectTop;
        int32                          _clipSubRectRight;
        int32                          _clipSubRectBottom;
        MouseLockMode                  _lockMode; /**< 커서 잠금 모드(None/ConfinedToWindow/LockedInCenter)입니다. 실제 OS 클리핑은 InputSubsystem::syncMouseLock() 이 적용합니다(조건은 isMouseLockActive). */
        uint8                          _bCursorVisible      : 1;
        uint8                          _bPointerInside      : 1; /**< 마우스 포인터가 지금 창 클라이언트 영역 안에 있는지 나타냅니다. */
        uint8                          _bPointerEntered     : 1; /**< 이번 프레임에 포인터가 창 안으로 새로 들어왔는지 나타냅니다(엣지). */
        uint8                          _bPointerLeft        : 1; /**< 이번 프레임에 포인터가 창 밖으로 새로 나갔는지 나타냅니다(엣지). */
        uint8                          _bHasSubRect         : 1; /**< _clipSubRectXxx 로 지정한 서브 영역 클리핑이 켜져 있는지 나타냅니다. */
        uint8                          _bHasPosition        : 1; /**< 위치를 한 번이라도 받았는지 나타냅니다. 첫 위치는 기준점이 없어서 이동량을 내지 않습니다. */
        uint8                          _bRawMotionSource    : 1; /**< 플랫폼이 원시 마우스 입력을 받고 있는지입니다(`setRawMotionSource`). 프레임이 바뀌어도 남는다. */
        uint8                          _bRawMotionThisFrame : 1; /**< 이번 프레임에 원시 이동 이벤트(`addRawDelta`)가 왔는지입니다. 가상 입력 · 다른 플랫폼의 잠금 이동이 여기로 온다. */
        uint8                          _bRawMotionConfirmed : 1; /**< 등록(`setRawMotionSource`) 뒤 원시 이동 보고가 한 번이라도 왔는지입니다. 등록을 바꾸면 지운다. */
    };

    /**
     * @class TouchDevice
     * @brief 터치 스크린 장치입니다. 손가락 눌림과 위치를 맡고, 손가락 번호가 컨트롤 번호라 입력 맵은 키처럼 `Touch.0` 슬롯으로 묶습니다.
     * @details 언리얼 `EKeys::Touch1` … 처럼 손가락을 키로 둔다(기억). 새 바인딩 종류를 더하지 않아 충돌 검사 · 재바인딩 · 저장이 그대로 돈다. 모바일 · 웹 창이 `RawInputEventType::Touch*` 를 낸다.
     */
    class SW_API TouchDevice : public IInputDevice
    {
    public:
        static constexpr uint16 kMaxPointerCount = kMaxTouchPointerCount;

        TouchDevice();
        ~TouchDevice() override = default;

        TouchDevice( const TouchDevice& )            = delete;
        TouchDevice& operator=( const TouchDevice& ) = delete;

        InputDeviceType getDeviceType() const override { return InputDeviceType::Touch; }
        string_view     getDeviceName() const override { return "Touch"; }

        void poll( float32 deltaTime ) override;
        void onFrameBegin( float32 deltaTime ) override;
        void onFrameEnd() override;
        void resetState() override;
        void hideFrameEdges() override;
        void restoreFrameEdges() override { _pointers = _hiddenPointers; }

        bool isControlDown( uint16 controlIndex ) const override;
        bool wasControlPressed( uint16 controlIndex ) const override;
        bool wasControlReleased( uint16 controlIndex ) const override;

        /** @brief 손가락의 눌림과 위치(클라이언트 픽셀)를 적습니다. */
        void setPointerState( uint16 pointerIndex, int32 x, int32 y, bool bDown );
        /** @brief 손가락의 마지막 위치(클라이언트 픽셀)입니다. */
        int2 getPointerPosition( uint16 pointerIndex ) const;

    private:
        int2                               _arrPosition[kMaxPointerCount];
        InputButtonState<kMaxPointerCount> _pointers;       ///< 손가락 번호의 눌림 · 순간 비트입니다
        InputButtonState<kMaxPointerCount> _hiddenPointers; ///< `hideFrameEdges` 가 따로 둔 값
    };
} // namespace sw
