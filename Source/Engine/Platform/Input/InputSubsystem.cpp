#include "pch.h"

#include "Engine/Platform/Input/InputSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Devices/KeyboardDevice.h"
#include "Engine/Platform/Input/Devices/MouseDevice.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"
#include "Engine/System/Config/EngineConfig.h"

// 이 파일은 플랫폼에 독립적이다. 플랫폼별 구현(게임패드 백엔드, 커서 잠금과 표시,
// 접근성 단축키 억제)은 InputSubsystem.h 의 "플랫폼별 구현" 절에 있는 훅(registerPlatformGamepads() 등)으로만
// 연결하고, 실제 구현은 Windows/InputSubsystemWin32.cpp 와 Linux/InputSubsystemX11.cpp 에 있다.
// 새 플랫폼을 추가하거나 플랫폼 동작을 바꿀 때 이 파일을 건드릴 필요가 없어야 한다.

namespace sw
{
    namespace
    {
        struct InputSubsystemInternal
        {
            static constexpr uint32 kLeftTriggerBit  = EnumUtil::bit<uint32>( GamepadButton::Count );
            static constexpr uint32 kRightTriggerBit = kLeftTriggerBit << 1;

            /** @brief 컨트롤 하나의 가림 비트입니다(버튼은 열거자 번호, 트리거는 버튼 뒤 두 비트). 모르는 컨트롤은 0 입니다. */
            static uint32 makeGamepadControlBit( uint16 controlIndex )
            {
                if ( controlIndex == GamepadDevice::kLeftTriggerControl )
                    return kLeftTriggerBit;
                if ( controlIndex == GamepadDevice::kRightTriggerControl )
                    return kRightTriggerBit;
                if ( controlIndex < static_cast<uint16>( GamepadButton::Count ) )
                    return 1u << controlIndex;
                return 0;
            }

            /** @brief 패드 하나에서 눌려 있는 컨트롤(버튼과 두 트리거)의 비트를 모읍니다. */
            static uint32 collectDownMask( const GamepadDevice& pad )
            {
                uint32 mask = 0;
                for ( uint16 control = 0; control < kEnumCount<GamepadButton>; ++control )
                {
                    if ( pad.isControlDown( control ) )
                        mask |= makeGamepadControlBit( control );
                }
                if ( pad.isControlDown( GamepadDevice::kLeftTriggerControl ) )
                    mask |= kLeftTriggerBit;
                if ( pad.isControlDown( GamepadDevice::kRightTriggerControl ) )
                    mask |= kRightTriggerBit;
                return mask;
            }

            /** @brief 목록에서 @p kind 종류의 첫 장치입니다(등록 순서). 없으면 nullptr 입니다. */
            template <typename TDevice>
            static TDevice* findFirstDevice( const vector<unique_ptr<IInputDevice>>& listDevice, InputDeviceKind kind )
            {
                for ( const unique_ptr<IInputDevice>& pDevice : listDevice )
                {
                    if ( pDevice != nullptr && pDevice->getDeviceKind() == kind )
                        return static_cast<TDevice*>( pDevice.get() );
                }
                return nullptr;
            }

            /** @brief 시각을 이벤트 시각(`RawInputEvent::_timeMicroseconds`)으로 바꿉니다. 녹화 파일에 저장되는 칸이라 정수 마이크로초다. */
            static int64 toEventMicroseconds( MonotonicNanoseconds time ) { return time.count() / constant::time::kNanosecondsPerMicrosecond; }
        };
    } // namespace

    InputSubsystem::InputSubsystem()
        : _queueRawEvent{}
        , _droppedRawEventCount{ 0 }
        , _collectingInputFrame{ 1 }
        , _unsupportedReportedMask{ 0 }
        , _bTrackingPointerLeave{ false }
        , _listDevice{}
        , _pKeyboard{ nullptr }
        , _pMouse{ nullptr }
        , _pTouch{ nullptr }
        , _pGamepad{ nullptr }
        , _pTriggerRules{ nullptr }
        , _pInputMap{ nullptr }
        , _listUserMap{}
        , _listUserDevices{}
        , _listConnectedPad{}
        , _listMouseLockClaim{}
        , _lastMouseLockID{ 0 }
        , _listTriggerEffectClaim{}
        , _lastTriggerEffectID{ 0 }
        , _listSharedLayer{}
        , _lastSharedLayerID{ 0 }
        , _listPolledEvent{}
        , _listQueuedEvent{}
        , _listFramePress{}
        , _frameLookDelta{}
        , _listHiddenFramePress{}
        , _hiddenFrameLookDelta{}
        , _hiddenEdgeDepth{ 0 }
        , _lastRawMouseAbsolute{ nullopt }
        , _pfnNow{ &MonotonicClock::now }
        , _frameEndMicroseconds{ 0 }
        , _listVirtualInput{}
        , _lastVirtualInputID{ 0 }
        , _beginFrameCount{ 0 }
        , _activeGlyphStyle{ InputGlyphStyle::KeyboardMouse }
        , _onActiveDeviceChanged{}
        , _onGamepadConnectionChanged{}
        , _arrOnTextInput{}
        , _arrOnTextComposition{}
        , _pendingComposition{}
        , _arrCapturedKeyMask{}
        , _arrCapturedGamepadMask{}
        , _arrSavedAccessibilityFlags{}
        , _arrKeyboardClaimCount{}
        , _keyboardFocus{ InputKeyboardFocus::Game }
        , _cursorShape{ CursorShape::Arrow }
        , _pendingHighSurrogate{ 0 }
        , _consumedButtonMask{ 0 }
        , _bInitialized{ SW_FALSE }
        , _bInputMuted{ SW_FALSE }
        , _bWindowFocused{ SW_TRUE }
        , _bMouseLockEngaged{ SW_FALSE }
        , _bAltHeld{ SW_FALSE }
        , _bCursorHiddenApplied{ SW_FALSE }
        , _bNativeWindowFocused{ SW_FALSE }
        , _bAccessibilityShortcutsDisabled{ SW_FALSE }
        , _bBackgroundGamepadInput{ SW_TRUE }
        , _mouseLockSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputSubsystem::releaseMouseLock, this ) }
        , _triggerEffectSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputSubsystem::releaseTriggerEffects, this ) }
        , _sharedLayerSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputSubsystem::releaseSharedLayer, this ) }
        , _keyboardFocusSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputSubsystem::releaseKeyboardFocus, this ) }
        , _virtualInputSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputSubsystem::releaseVirtualInput, this ) }
    {
    }

    SubsystemInitResult InputSubsystem::initializeSubsystem()
    {
        const EngineConfig& config = engine::getSubsystem<EngineConfig>();
        if ( initialize( config._input ) == false )
            return SubsystemInitResult::Failed;
        setBackgroundGamepadInput( config._bBackgroundGamepadInput );
        return SubsystemInitResult::Succeeded;
    }

    const InputTriggerEvaluator& InputSubsystem::getTriggerRules() const
    {
        SW_ASSERT( _pTriggerRules != nullptr );
        return *_pTriggerRules;
    }

    InputSubsystem::~InputSubsystem()
    {
        shutdown();
    }

    bool InputSubsystem::initialize( const InputSettings& settings )
    {
        if ( _bInitialized == SW_TRUE )
            return true;

        _pTriggerRules               = make_unique<InputTriggerEvaluator>( settings );
        VirtualCursorSettings cursor = _virtualCursor.getSettings();
        cursor._speed                = settings._virtualCursorSpeed;
        cursor._deadzone             = settings._virtualCursorDeadzone;
        cursor._exponent             = settings._virtualCursorExponent;
        _virtualCursor.setSettings( cursor );
        _listDevice.clear();
        _queueRawEvent.clear();
        _droppedRawEventCount.store( 0, std::memory_order_relaxed );
        _listPolledEvent.clear();
        _listQueuedEvent.clear();

        // 1) 표준 키보드 장치를 등록한다
        unique_ptr<KeyboardDevice> pKeyboard = make_unique<KeyboardDevice>();
        _pKeyboard                           = pKeyboard.get();
        registerDevice( std::move( pKeyboard ) );

        // 2) 표준 마우스 장치를 등록한다
        unique_ptr<MouseDevice> pMouse = make_unique<MouseDevice>();
        _pMouse                        = pMouse.get();
        registerDevice( std::move( pMouse ) );
        registerDevice( make_unique<TouchDevice>() ); // 하드웨어가 없는 플랫폼에서는 이벤트가 오지 않아 눌리지 않을 뿐이다

        // 3) 표준 게임패드 장치를 등록한다(플랫폼별 구현은 registerPlatformGamepads() 참고)
        registerPlatformGamepads();

        // 4) 통합 InputMap 인스턴스를 만들어 연결한다
        _pInputMap = make_unique<InputMap>();
        _pInputMap->setInputSubsystem( this );

        _bInitialized = SW_TRUE;
        SW_LOG_INFO_ID( "InputSubsystem.InputManagerInitializedDevices", "InputSubsystem initialized with %# devices.", static_cast<int32>( _listDevice.size() ) );
        return true;
    }

    void InputSubsystem::shutdown()
    {
        if ( _bInitialized == SW_FALSE )
            return;

        _mouseLockSubscriptions.detachAll();
        _listMouseLockClaim.clear();
        _triggerEffectSubscriptions.detachAll();
        _listTriggerEffectClaim.clear();
        _sharedLayerSubscriptions.detachAll();
        _listSharedLayer.clear();
        _keyboardFocusSubscriptions.detachAll();
        for ( uint32& claimCount : _arrKeyboardClaimCount )
        {
            claimCount = 0;
        }
        _keyboardFocus = InputKeyboardFocus::Game;
        _virtualInputSubscriptions.detachAll();
        _listVirtualInput.clear();
        releaseMouseLockMode();
        if ( _bCursorHiddenApplied == SW_TRUE )
        {
            setCursorVisiblePlatform( true );
            _bCursorHiddenApplied = SW_FALSE;
        }
        _consumedButtonMask = 0;
        restoreWindowsAccessibilityShortcuts();
        resetAllDeviceState();

        _listDevice.clear();
        _pKeyboard = nullptr;
        _pMouse    = nullptr;
        _pTouch    = nullptr;
        _pGamepad  = nullptr;
        _pInputMap = nullptr;
        _listUserMap.clear();
        _listUserDevices.clear();
        _queueRawEvent.clear();
        _droppedRawEventCount.store( 0, std::memory_order_relaxed );
        _listPolledEvent.clear();
        _listQueuedEvent.clear();

        _bInitialized = SW_FALSE;
        SW_LOG_INFO_ID( "InputSubsystem.InputManagerShutDown", "InputSubsystem shut down." );
    }

    bool InputSubsystem::postRawEvent( const RawInputEvent& rawEvent )
    {
        return postRawEventAt( rawEvent, getCollectingInputFrame() );
    }

    bool InputSubsystem::postRawEventAt( const RawInputEvent& rawEvent, uint32 inputFrame )
    {
        if ( _bInputMuted == SW_TRUE )
            return false;
        return enqueueRawEvent( rawEvent, inputFrame, RawEventOrigin::Platform );
    }

    bool InputSubsystem::postEditorRawEvent( const RawInputEvent& rawEvent )
    {
        if ( _bInputMuted == SW_TRUE )
            return false;
        return enqueueRawEvent( rawEvent, getCollectingInputFrame(), RawEventOrigin::EditorUI );
    }

    bool InputSubsystem::postWindowStateEvent( const RawInputEvent& rawEvent )
    {
        // 음소거는 "입력을 무시한다" 는 뜻이지 "창이 포커스를 잃은 것도 모른다" 는 뜻이 아니다. 음소거 중에 포커스를 잃고
        // 음소거가 풀린 뒤에도 그 전의 눌림이 남아 있으면 안 된다.
        return enqueueRawEvent( rawEvent, getCollectingInputFrame(), RawEventOrigin::Platform );
    }

    bool InputSubsystem::enqueueRawEvent( const RawInputEvent& rawEvent, uint32 inputFrame, RawEventOrigin origin )
    {
        QueuedRawEvent queued{ rawEvent, inputFrame, origin };
        queued._event._timeMicroseconds = InputSubsystemInternal::toEventMicroseconds( _pfnNow() );
        const bool bPushed              = _queueRawEvent.enqueue( queued );
        if ( bPushed == false )
            _droppedRawEventCount.fetch_add( 1, std::memory_order_relaxed );
        return bPushed;
    }

    void InputSubsystem::setClock( ClockFunction pfnNow )
    {
        SW_ASSERT( pfnNow != nullptr );
        _pfnNow = pfnNow;
    }

    void InputSubsystem::assignFrameFractions( size_t osEventCount, float32 deltaSeconds )
    {
        // 창은 지난 프레임 길이만큼이다 — 엔진이 측정한 델타와 같은 시계(QPC)를 본다. 창 밖(그보다 먼저 들어온 이벤트)은 0, 시계 앞은 1 로 자른다.
        const int64   windowMicroseconds = MathUtil::max( int64{ 1 }, static_cast<int64>( static_cast<float64>( deltaSeconds ) * 1.0e6 ) );
        const int64   windowStart        = _frameEndMicroseconds - windowMicroseconds;
        const float64 inverseWindow      = 1.0 / static_cast<float64>( windowMicroseconds );
        for ( size_t eventIndex = 0; eventIndex < osEventCount; ++eventIndex )
        {
            RawInputEvent& event = _listPolledEvent[eventIndex];
            const float64  place = static_cast<float64>( event._timeMicroseconds - windowStart ) * inverseWindow;
            event._frameFraction = static_cast<float32>( MathUtil::clamp( place, 0.0, 1.0 ) );
        }
    }

    void InputSubsystem::recordFramePress( const RawInputEvent& rawEvent )
    {
        InputKey   slot{};
        const bool bKeyPress     = rawEvent._type == RawInputEventKind::KeyDown && rawEvent._bRepeat == SW_FALSE;
        const bool bMousePress   = rawEvent._type == RawInputEventKind::MouseButtonDown || rawEvent._type == RawInputEventKind::MouseDoubleClick;
        const bool bGamepadPress = rawEvent._type == RawInputEventKind::GamepadButtonDown;
        if ( bKeyPress )
            slot = InputKey::fromKey( rawEvent._payload._keyData._key );
        else if ( bMousePress )
            slot = InputKey::fromMouseButton( rawEvent._payload._mouseData._button );
        else if ( bGamepadPress )
            slot = InputKey{ InputDeviceKind::Gamepad, rawEvent._deviceIndex, static_cast<uint16>( rawEvent._payload._gamepadData._button ) };
        else
            return;
        for ( const FramePress& press : _listFramePress )
        {
            if ( press._slot == slot )
                return; // 첫 누름만 남긴다
        }
        _listFramePress.push_back( FramePress{
            slot, InputPressInstant{ _frameLookDelta, rawEvent._frameFraction, rawEvent._timeMicroseconds }
        } );
    }

    bool InputSubsystem::tryGetPressInstant( const InputKey& slot, InputPressInstant& outInstant ) const
    {
        for ( const FramePress& press : _listFramePress )
        {
            if ( press._slot == slot )
            {
                outInstant = press._instant;
                return true;
            }
        }
        // 이벤트 없이 눌렸다 — 폴링하는 장치(패드 · 트리거)는 `beginFrame` 의 폴링이 본 순간, 곧 프레임 끝이다.
        const IInputDevice* pDevice = getDevice( slot._deviceKind, slot._deviceIndex );
        if ( pDevice == nullptr || pDevice->wasControlPressed( slot._controlIndex ) == false )
            return false;
        outInstant = InputPressInstant{ _frameLookDelta, 1.0f, _frameEndMicroseconds };
        return true;
    }

    void InputSubsystem::registerDevice( unique_ptr<IInputDevice> pDevice )
    {
        if ( pDevice == nullptr )
            return;
        _listDevice.push_back( std::move( pDevice ) );
        cacheFirstDevices();
    }

    void InputSubsystem::unregisterDevice( IInputDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return;
        for ( auto it = _listDevice.begin(); it != _listDevice.end(); ++it )
        {
            if ( it->get() == pDevice )
            {
                _listDevice.erase( it );
                break;
            }
        }
        cacheFirstDevices(); // 대표 장치가 빠졌으면 남은 같은 종류의 첫 장치로 다시 잡는다(터치 포함)
    }

    void InputSubsystem::cacheFirstDevices()
    {
        _pKeyboard = InputSubsystemInternal::findFirstDevice<KeyboardDevice>( _listDevice, InputDeviceKind::Keyboard );
        _pMouse    = InputSubsystemInternal::findFirstDevice<MouseDevice>( _listDevice, InputDeviceKind::Mouse );
        _pTouch    = InputSubsystemInternal::findFirstDevice<TouchDevice>( _listDevice, InputDeviceKind::Touch );
        _pGamepad  = InputSubsystemInternal::findFirstDevice<GamepadDevice>( _listDevice, InputDeviceKind::Gamepad );
    }

    IInputDevice* InputSubsystem::getDevice( InputDeviceKind kind, uint32 deviceIndex ) const
    {
        for ( const unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            const bool bMatchingDevice = pDev != nullptr && pDev->getDeviceKind() == kind && pDev->getDeviceIndex() == deviceIndex;
            if ( bMatchingDevice )
                return pDev.get();
        }
        return nullptr;
    }

    void InputSubsystem::applyGamepadSettings( GamepadDevice& pad ) const
    {
        const InputSettings& settings = getTriggerRules().getSettings();
        pad.setTriggerSettings( settings._triggerDeadzone, settings._triggerPressThreshold );
    }

    GamepadDevice* InputSubsystem::getGamepad( uint32 deviceIndex ) const
    {
        IInputDevice* pDev = getDevice( InputDeviceKind::Gamepad, deviceIndex );
        return static_cast<GamepadDevice*>( pDev );
    }

    // 프레임 단계(폴링 → 큐 비우기 → 가상 입력 → 적용 → 마무리 → 글리프 감지 → 맵 갱신)의 순서가 곧 의미인 선형 본문이라 나누지 않는다.
    void InputSubsystem::beginFrame( RealSeconds unscaledDeltaTime )
    {
        const float32         unscaledDeltaSeconds = unscaledDeltaTime.count();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        ++_beginFrameCount;
        const uint32 droppedCount = _droppedRawEventCount.exchange( 0, std::memory_order_relaxed );
        if ( droppedCount > 0 )
            SW_LOG_WARNING_ID( "InputSubsystem.RawInputEventQueue", "Raw input event queue full (capacity=%#). %# event(s) dropped in previous frame.", static_cast<int32>( _queueRawEvent.capacity() ), droppedCount );

        // 지난 프레임까지 뗀 패드 컨트롤은 가림을 푼다(폴링 전이라 지난 프레임의 상태다 — 키와 같은 규칙).
        releaseCapturedGamepadControls();

        // 1) 등록된 모든 장치의 프레임을 시작하고(이전 프레임 엣지 초기화) 폴링한다. 배타 가상 입력이면 폴링하지 않는다.
        //    패드 폴링(XInput, 조이스틱)이 가상 패드 상태를 실제 패드 값으로 덮어쓰기 때문이다.
        const bool bOSSuppressed = isOSInputSuppressed();
        // 배경 창은 패드를 읽지 않는다(정책 — XInput · evdev 는 창과 상관없이 읽힌다). 포커스를 잃을 때 눌린 버튼은 이미 놓았다(`onWindowFocusLost`).
        const bool bPadSuppressed = canPollGamepad( _bWindowFocused == SW_TRUE, _bBackgroundGamepadInput == SW_TRUE ) == false;
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
            {
                pDev->onFrameBegin( unscaledDeltaSeconds );
                const bool bGamepad  = pDev->getDeviceKind() == InputDeviceKind::Gamepad;
                const bool bSkipPoll = bOSSuppressed || ( bPadSuppressed && bGamepad );
                if ( bSkipPoll == false )
                    pDev->poll( unscaledDeltaSeconds );
                else if ( bGamepad )
                    static_cast<GamepadDevice*>( pDev.get() )->pauseOutput( unscaledDeltaSeconds ); // 읽지 않는 패드는 진동 · 방아쇠도 끈다
                pDev->onPolled();
            }
        }

        // 지난 프레임까지 뗀 키는 가림을 푼다. 뗀 프레임에는 아직 가린다. 게임이 누른 적 없는 키의 "뗌" 을 보지 않게 하기 위해서다.
        releaseCapturedKeys();

        // 2) 락프리 큐에 비동기로 들어온 이번 입력 프레임의 원시 이벤트를 넣은 순서대로 꺼낸다. 뒤 프레임 번호가 붙은 칸(`postRawEventAt`)은 그 프레임까지 남긴다.
        //    번호를 먼저 올린다 — 올리기 전에 번호를 읽고 꺼낸 뒤에 넣은 이벤트는 지난 번호라 다음 프레임에 적용된다(잃지 않는다).
        const uint32 inputFrame = _collectingInputFrame.fetch_add( 1, std::memory_order_acq_rel );
        _queueRawEvent.takeAll( _listQueuedEvent );
        _listPolledEvent.clear();
        size_t keptCount = 0;
        for ( const QueuedRawEvent& queued : _listQueuedEvent )
        {
            // 배타 가상 입력: OS 가 낸 장치 이벤트와 창 포커스 이벤트를 버린다(글자 입력도 버리며, 가상 원천이 `makeTextInput` 으로 따로 낸다).
            // 에디터 UI 가 ImGui 키를 넘긴 이벤트(`postEditorRawEvent`)는 OS 입력이 아니라 에디터의 것이라 남긴다 — 시나리오가 ImGui 에 넣은 키가 같은 길로 닿는다.
            if ( queued._inputFrame <= inputFrame )
            {
                if ( bOSSuppressed == false || queued._origin == RawEventOrigin::EditorUI )
                    _listPolledEvent.push_back( queued._event );
            }
            else
            {
                _listQueuedEvent[keptCount++] = queued;
            }
        }
        _listQueuedEvent.resize( keptCount );
        // OS 이벤트에 프레임 안 자리를 채운다(서브틱 입력). 가상 이벤트는 녹화된 자리를 그대로 쓴다 — 재생이 녹화와 같은 순간을 본다.
        _frameEndMicroseconds = InputSubsystemInternal::toEventMicroseconds( _pfnNow() );
        assignFrameFractions( _listPolledEvent.size(), unscaledDeltaSeconds );
        // 2-1) 맨 위 가상 입력 원천의 이번 프레임 이벤트를 OS 이벤트 뒤에 붙인다. 같은 재생 경로(3)를 탄다. 멈춘 아래 원천도 프레임은 센다.
        if ( isVirtualInputAttached() )
        {
            const size_t firstVirtual = _listPolledEvent.size();
            _listVirtualInput.back()._pSource->emitFrame( _listVirtualInput.back()._frameIndex, _listPolledEvent );
            for ( size_t eventIndex = firstVirtual; eventIndex < _listPolledEvent.size(); ++eventIndex )
            {
                _listPolledEvent[eventIndex]._bSynthetic = SW_TRUE;
            }
            for ( VirtualInputAttachment& attachment : _listVirtualInput )
            {
                ++attachment._frameIndex;
            }
        }

        // 2-2) 가상 커서(패드 스틱 → 마우스 이동 · 버튼)의 이벤트를 붙인다. 가상 입력이 붙어 있어도 배타 모드(OS 입력을 버려 패드가 스크립트의 것뿐)면 돈다 —
        //      시나리오의 `GamepadAxis` 가 만든 스틱이 커서를 움직이는 길(실기와 같은 길)을 시나리오가 볼 수 있어야 한다. 배타가 아니면 사람의 패드와 스크립트가
        //      섞이므로 쉰다. 켜고 끄기와 스틱은 게임플레이 입력 맵이 정한다(`<InputMap virtualCursor>`) — 맵을 바꾸면 이 프레임부터 따른다.
        syncVirtualCursorToMap();
        const bool bVirtualInputOwnsPad = isVirtualInputAttached() && isOSInputSuppressed() == false;
        const bool bVirtualCursorActive = _virtualCursor.isEnabled() && bVirtualInputOwnsPad == false && _pMouse != nullptr;
        if ( bVirtualCursorActive )
        {
            // 커서는 게임 화면 안에 머문다(창 전체가 아니다 — 에디터 게임 뷰는 창의 일부다).
            const size_t firstCursorEvent = _listPolledEvent.size();
            _virtualCursor.emitFrame( getGamepad( VirtualCursorSettings::kPadIndex ), _pMouse->getPosition(), _gameView, unscaledDeltaSeconds, _listPolledEvent );
            for ( size_t eventIndex = firstCursorEvent; eventIndex < _listPolledEvent.size(); ++eventIndex )
            {
                _listPolledEvent[eventIndex]._frameFraction = 1.0f; // 패드를 지금 폴링해 만든 이벤트다 — 프레임 끝의 순간이다
            }
        }

        // 3) 꺼낸 원시 이벤트를 들어온 순서대로 장치에 적용한다(새 프레임 엣지 플래그 설정). 포커스를 잃는 이벤트도 이 순서 안에서
        //    적용해야 그보다 먼저 들어온 키 누름이 리셋 뒤에 다시 적용되지 않는다(알트탭하면 캐릭터가 계속 달리는 문제가 생긴다).
        //    적용하면서 누름마다 그 순간과 그 앞까지의 시선 누적을 적는다(`tryGetPressInstant`).
        _listFramePress.clear();
        _frameLookDelta = float2{};
        for ( RawInputEvent& rawEvent : _listPolledEvent )
        {
            // 키 반복은 여기 한 곳에서 가른다: 이미 눌린 키의 누름이 반복이다. 반복을 알리는 길이 플랫폼마다 달라(Win32 lParam 비트, X11 감지 가능한 자동 반복,
            // Wayland 는 창이 만든다, ImGui 자동 반복) 이벤트가 들고 온 값을 믿지 않는다. 녹화(`getLastFrameEvents`)도 이 값을 본다.
            if ( rawEvent._type == RawInputEventKind::KeyDown )
                rawEvent._bRepeat = _pKeyboard != nullptr && _pKeyboard->isKeyDown( rawEvent._payload._keyData._key ) ? SW_TRUE : SW_FALSE;
            recordFramePress( rawEvent );
            dispatchRawEvent( rawEvent );
            if ( rawEvent._type == RawInputEventKind::MouseRawDelta )
                _frameLookDelta += rawEvent._payload._mouseData._rawDelta;
        }

        // 콘솔이 키보드를 쥔 프레임에 눌려 있는 패드 컨트롤은 콘솔을 닫은 뒤에도 뗄 때까지 게임에 가린다(닫는 B 가 게임의 B 로 새지 않게).
        if ( _keyboardFocus == InputKeyboardFocus::DevConsole )
            captureHeldGamepadControls();

        // 이벤트를 모두 적용한 뒤 장치마다 한 번 마무리한다. 마우스 스무딩은 이벤트 수가 아니라 흐른 시간으로 한 번 적용한다.
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
                pDev->onEventsDispatched( unscaledDeltaSeconds );
        }

        // 가운데 고정 잠금: 이번 프레임의 델타를 측정한 뒤에 커서를 되돌린다. 잠금이 쉬는 동안(포커스 밖, Alt, 콘솔)은 되돌리지 않는다.
        // 되돌리면 잠금이 풀린 커서도 프레임마다 가운데로 끌려와서 제목 표시줄이나 X 에 닿지 못한다.
        const bool bRecenterLockedCursor = _pMouse != nullptr && _pMouse->getLockMode() == MouseLockMode::LockedInCenter && isMouseLockActive();
        if ( bRecenterLockedCursor )
            recenterLockedCursorPlatform();

        // 4) 활성 장치 자동 감지(O(1) 플래그 조회)
        if ( _pGamepad != nullptr && _pGamepad->isConnected() )
        {
            const InputSettings& settings              = getTriggerRules().getSettings();
            const float2         stick                 = _pGamepad->getLeftStick();
            const float32        triggerMagnitude      = settings._activeDeviceTriggerMagnitude;
            const bool           bStickActive          = stick.getLengthSquared() > settings._activeDeviceStickMagnitude * settings._activeDeviceStickMagnitude;
            const bool           bGamepadInputDetected = bStickActive || _pGamepad->getLeftTrigger() > triggerMagnitude || _pGamepad->getRightTrigger() > triggerMagnitude || _pGamepad->wasAnyButtonPressed();
            if ( bGamepadInputDetected )
                setActiveGlyphStyle( InputGlyphStyle::GamepadXbox );
        }

        if ( _pKeyboard != nullptr && _pKeyboard->wasAnyKeyPressed() )
            setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );

        if ( _pMouse != nullptr )
        {
            const int2 mouseDelta          = _pMouse->getDelta();
            const bool bMouseInputDetected = _pMouse->wasAnyButtonPressed() || mouseDelta != int2{} || _pMouse->getMouseWheel() != 0.0f;
            if ( bMouseInputDetected )
                setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
        }

        // 패드가 낸 마우스 이벤트는 마우스를 만졌다는 뜻이 아니다 — 글리프는 패드로 남긴다.
        if ( _virtualCursor.hasEmittedLastFrame() )
            setActiveGlyphStyle( InputGlyphStyle::GamepadXbox );

        // 5) 통합 InputMap 을 이번 프레임 입력으로 갱신한다(게임플레이가 읽는 맵). 갱신은 맵의 주인이 한다.
        //    엔진 루프, 리플레이 재동기화, 테스트가 같은 경로를 탄다.
        pairLocalUsers();
        // 건 방아쇠 효과를 지금의 짝 · 포커스 · UI 에 맞춘다(패드가 든 값과 같으면 아무것도 하지 않는다). 건 것이 없으면 패드를 건드리지 않는다.
        if ( _listTriggerEffectClaim.empty() == false )
            syncTriggerEffects();
        if ( _pInputMap != nullptr )
            _pInputMap->update( unscaledDeltaSeconds );
        for ( const unique_ptr<InputMap>& pUserMap : _listUserMap )
        {
            pUserMap->update( unscaledDeltaSeconds );
        }

        // 자이로 조준을 끄지 않았을 때만 기기 · 패드 센서를 원한다. 설정 적용이 창보다 먼저일 수 있어 적용 시점이 아니라 프레임마다 맞춘다(같은 값이면 창이 아무것도 하지 않는다).
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow != nullptr && _pInputMap != nullptr )
            pWindow->requestMotionSensor( _pInputMap->getAccessibilitySettings()._gyroMode != GyroAimMode::Off );
    }

    bool InputSubsystem::openLocalUsers( uint32 userCount )
    {
        const bool bCanOpen      = _pInputMap != nullptr && _listUserDevices.empty();
        const bool bCountInRange = 2 <= userCount && userCount <= kMaxLocalUsers;
        if ( bCanOpen == false || bCountInRange == false )
        {
            SW_LOG_ERROR_ID( "InputSubsystem.LocalUsersRefused", "Local users (%#) could not be opened - the count must be 2 to %#, the input map must exist and no local users may be open (open: %#)", userCount,
                             kMaxLocalUsers, getLocalUserCount() );
            return false;
        }
        // 사용자마다 통합 맵의 묶음을 글로 베낀다 — 파일을 다시 읽지 않아 플레이어 재배치(바뀐 바인딩)도 따라온다.
        vector<InputMapSourceText> listSource;
        for ( uint32 sourceIndex = 0; sourceIndex < _pInputMap->getSourceCount(); ++sourceIndex )
        {
            InputMapSourceText source;
            source._assetPath = _pInputMap->getSourceAssetPath( sourceIndex );
            if ( _pInputMap->writeSourceText( sourceIndex, source._text ) == false )
                return false; // 담지 못하는 바인딩은 맵이 알렸다
            listSource.push_back( std::move( source ) );
        }
        vector<hashed_string> listEnabledLayer;
        _pInputMap->collectEnabledLayers( listEnabledLayer );
        vector<unique_ptr<InputMap>> listUserMap;
        for ( uint32 userIndex = 1; userIndex < userCount; ++userIndex )
        {
            unique_ptr<InputMap> pUserMap = make_unique<InputMap>();
            pUserMap->setInputSubsystem( this );
            if ( pUserMap->loadSourceTexts( listSource ) == false )
                return false;                                    // 까닭은 맵이 남겼다
            pUserMap->shareAccessibilitySettings( *_pInputMap ); // 베끼면 열린 동안 바꾼 설정이 주 사용자에게만 듣는다
            for ( const hashed_string& layer : _pInputMap->getLayerNames() )
            {
                pUserMap->setLayerEnabled( layer, VectorUtil::contains( listEnabledLayer, layer ) ); // 스택(주 사용자 폰의 레이어)은 베끼지 않는다 — 그 사람의 것이다
            }
            listUserMap.push_back( std::move( pUserMap ) );
        }
        _listUserMap = std::move( listUserMap );
        for ( SharedLayer& shared : _listSharedLayer )
        {
            for ( const unique_ptr<InputMap>& pUserMap : _listUserMap )
            {
                applySharedLayer( shared, *pUserMap );
            }
        }
        _listUserDevices.resize( userCount );
        _listUserDevices[0]._bKeyboardMouse = SW_TRUE;
        pairLocalUsers();
        SW_LOG_INFO_ID( "InputSubsystem.LocalUsersOpened", "%# local users share this screen - user 0 uses the keyboard and mouse", userCount );
        return true;
    }

    void InputSubsystem::closeLocalUsers()
    {
        if ( _listUserDevices.empty() )
            return;
        _listUserMap.clear();
        _listUserDevices.clear();
        if ( _pInputMap != nullptr )
            _pInputMap->setUserDevices( nullopt );
    }

    Subscription InputSubsystem::pushSharedLayer( const hashed_string& layer, bool bBlockLower )
    {
        return addSharedLayer( layer, true, bBlockLower );
    }

    Subscription InputSubsystem::enableSharedLayer( const hashed_string& layer )
    {
        return addSharedLayer( layer, false, false );
    }

    Subscription InputSubsystem::addSharedLayer( const hashed_string& layer, bool bStacked, bool bBlockLower )
    {
        SharedLayer shared;
        shared._layer       = layer;
        shared._id          = ++_lastSharedLayerID;
        shared._bStacked    = bStacked;
        shared._bBlockLower = bBlockLower;
        if ( _pInputMap != nullptr )
            applySharedLayer( shared, *_pInputMap );
        for ( const unique_ptr<InputMap>& pUserMap : _listUserMap )
        {
            applySharedLayer( shared, *pUserMap );
        }
        _listSharedLayer.push_back( std::move( shared ) );
        return _sharedLayerSubscriptions.issue( _lastSharedLayerID );
    }

    void InputSubsystem::applySharedLayer( SharedLayer& shared, InputMap& map )
    {
        shared._listMapLayer.push_back( shared._bStacked ? map.pushLayer( shared._layer, shared._bBlockLower ) : map.enableLayer( shared._layer ) );
    }

    void InputSubsystem::releaseSharedLayer( uint64 id )
    {
        (void)VectorUtil::removeIf( _listSharedLayer, [id]( const SharedLayer& shared )
        { return shared._id == id; } ); // 맵마다의 구독이 함께 풀린다
    }

    InputMap* InputSubsystem::findUserMap( uint32 userIndex )
    {
        if ( userIndex == 0 )
            return _pInputMap.get();
        return userIndex - 1 < _listUserMap.size() ? _listUserMap[userIndex - 1].get() : nullptr;
    }

    bool InputSubsystem::isLocalUserConnected( uint32 userIndex ) const
    {
        if ( userIndex == 0 )
            return true;
        if ( userIndex >= _listUserDevices.size() || _listUserDevices[userIndex]._padIndex.has_value() == false )
            return false;
        const GamepadDevice* const pPad = getGamepad( *_listUserDevices[userIndex]._padIndex );
        return pPad != nullptr && pPad->isConnected();
    }

    void InputSubsystem::pairLocalUsers()
    {
        if ( _listUserDevices.empty() )
            return;
        _listConnectedPad.clear();
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            const GamepadDevice* const pPad = getGamepad( padIndex );
            if ( pPad != nullptr && pPad->isConnected() )
                _listConnectedPad.push_back( padIndex );
        }
        InputUserDevices::pairDevices( _listUserDevices, _listConnectedPad );
        _pInputMap->setUserDevices( _listUserDevices[0] );
        for ( size_t index = 0; index < _listUserMap.size(); ++index )
        {
            _listUserMap[index]->setUserDevices( _listUserDevices[index + 1] );
        }
    }

    void InputSubsystem::syncVirtualCursorToMap()
    {
        const InputMapVirtualCursor stick   = _pInputMap != nullptr ? _pInputMap->getVirtualCursorStick() : InputMapVirtualCursor::Off;
        const bool                  bWanted = stick != InputMapVirtualCursor::Off;
        if ( bWanted != _virtualCursor.isEnabled() )
            _virtualCursor.setEnabled( bWanted );
        if ( bWanted == false )
            return;
        VirtualCursorSettings settings = _virtualCursor.getSettings();
        settings._bRightStick          = stick == InputMapVirtualCursor::RightStick;
        _virtualCursor.setSettings( settings );
    }

    // 이벤트 종류마다 장치 한 곳에 적용하는 짧은 switch 디스패처라 나누지 않는다.
    void InputSubsystem::dispatchRawEvent( const RawInputEvent& rawEvent )
    {
        switch ( rawEvent._type )
        {
            case RawInputEventKind::KeyDown:
            {
                const Key    key      = rawEvent._payload._keyData._key;
                const size_t keyIndex = static_cast<size_t>( key );
                const uint64 keyBit   = uint64{ 1 } << ( keyIndex % 64 );
                if ( keyIndex < kEnumCount<Key> )
                {
                    // 게임이 아닌 쪽이 키보드를 가진 동안 눌린 키는 뗄 때까지 게임에 가린다. 게임이 가진 동안 새로 누르면 가림을 해제한다.
                    if ( _keyboardFocus != InputKeyboardFocus::Game )
                        _arrCapturedKeyMask[keyIndex / 64] |= keyBit;
                    else
                        _arrCapturedKeyMask[keyIndex / 64] &= ~keyBit;
                }
                if ( _pKeyboard != nullptr )
                    _pKeyboard->setKeyDown( key, true );
                setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
                break;
            }

            case RawInputEventKind::KeyUp:
            {
                if ( _pKeyboard != nullptr )
                    _pKeyboard->setKeyDown( rawEvent._payload._keyData._key, false );
                break;
            }

            case RawInputEventKind::MouseMove:
            {
                if ( _pMouse != nullptr )
                    _pMouse->setPosition( rawEvent._payload._mouseData._x, rawEvent._payload._mouseData._y );
                setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
                break;
            }

            case RawInputEventKind::MouseButtonDown:
            case RawInputEventKind::MouseDoubleClick: // 장치에는 두 번째 누름이다
            {
                if ( _pMouse != nullptr )
                {
                    _pMouse->setPosition( rawEvent._payload._mouseData._x, rawEvent._payload._mouseData._y );
                    _pMouse->setButtonDown( rawEvent._payload._mouseData._button, true );
                }
                setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
                break;
            }

            case RawInputEventKind::MouseButtonUp:
            {
                if ( _pMouse != nullptr )
                {
                    _pMouse->setPosition( rawEvent._payload._mouseData._x, rawEvent._payload._mouseData._y );
                    _pMouse->setButtonDown( rawEvent._payload._mouseData._button, false );
                }
                break;
            }

            case RawInputEventKind::MouseWheel:
            {
                if ( _pMouse != nullptr )
                    _pMouse->addWheelDelta( rawEvent._payload._mouseData._wheelDelta );
                break;
            }

            case RawInputEventKind::MouseWheelHorizontal:
            {
                if ( _pMouse != nullptr )
                    _pMouse->addHorizontalWheelDelta( rawEvent._payload._mouseData._wheelDelta );
                break;
            }

            case RawInputEventKind::GamepadButtonDown:
            {
                GamepadDevice* pPad = getGamepad( rawEvent._deviceIndex );
                if ( pPad != nullptr )
                    pPad->setButtonDown( rawEvent._payload._gamepadData._button, true );
                setActiveGlyphStyle( InputGlyphStyle::GamepadXbox );
                break;
            }

            case RawInputEventKind::GamepadButtonUp:
            {
                GamepadDevice* pPad = getGamepad( rawEvent._deviceIndex );
                if ( pPad != nullptr )
                    pPad->setButtonDown( rawEvent._payload._gamepadData._button, false );
                break;
            }

            case RawInputEventKind::GamepadAxis:
            {
                // 축 번호는 녹화 파일에서도 오는 값이라 모르는 번호는 버린다.
                GamepadDevice* pPad       = getGamepad( rawEvent._deviceIndex );
                const uint16   axisIndex  = rawEvent._payload._gamepadData._axisIndex;
                const bool     bKnownAxis = axisIndex <= static_cast<uint16>( GamepadDevice::Axis::DeviceGyroRoll );
                if ( pPad != nullptr && bKnownAxis )
                    pPad->setAxis( static_cast<GamepadDevice::Axis>( axisIndex ), rawEvent._payload._gamepadData._axisValue );
                break;
            }

            case RawInputEventKind::GamepadConnectionChanged:
            {
                // 가상 연결 이벤트가 가상 세션 동안 패드의 연결 여부를 정한다(실제 연결은 폴링이 정한다).
                GamepadDevice* pPad = getGamepad( rawEvent._deviceIndex );
                if ( rawEvent._bSynthetic == SW_TRUE && pPad != nullptr )
                    pPad->setVirtualConnected( rawEvent._payload._gamepadData._bConnected == SW_TRUE );
                if ( _onGamepadConnectionChanged.isBound() )
                    _onGamepadConnectionChanged.get()( rawEvent._deviceIndex, rawEvent._payload._gamepadData._bConnected == SW_TRUE );
                break;
            }

            case RawInputEventKind::TextInput:
            {
                onTextInput( rawEvent.getText() );
                break;
            }

            case RawInputEventKind::TextComposition:
            {
                _pendingComposition += rawEvent.getText();
                if ( rawEvent._bTextContinued == SW_FALSE )
                {
                    onTextComposition( _pendingComposition );
                    _pendingComposition.clear();
                }
                break;
            }

            case RawInputEventKind::FocusGained:
            {
                syncMouseLock(); // 잠금은 다시 잡지 않으며, 클라이언트 영역을 눌러야 잡는다(`isMouseLockActive`)
                break;
            }

            case RawInputEventKind::FocusLost:
            {
                onWindowFocusLost();
                break;
            }

            case RawInputEventKind::PointerEntered:
            case RawInputEventKind::PointerLeft:
            {
                if ( _pMouse != nullptr )
                    _pMouse->setPointerInsideState( rawEvent._type == RawInputEventKind::PointerEntered );
                break;
            }

            case RawInputEventKind::MouseRawDelta:
            {
                if ( _pMouse != nullptr )
                    _pMouse->addRawDelta( rawEvent._payload._mouseData._rawDelta._x, rawEvent._payload._mouseData._rawDelta._y );
                setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
                break;
            }

            case RawInputEventKind::TouchDown:
            case RawInputEventKind::TouchMove:
            case RawInputEventKind::TouchUp:
            {
                if ( _pTouch != nullptr )
                {
                    const bool bDown = rawEvent._type != RawInputEventKind::TouchUp;
                    _pTouch->setPointerState( rawEvent._payload._touchData._pointerIndex, rawEvent._payload._touchData._x, rawEvent._payload._touchData._y, bDown );
                }
                break;
            }

            case RawInputEventKind::None:
            {
                break;
            }
        }
    }

    void InputSubsystem::endFrame()
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
                pDev->onFrameEnd();
        }
    }

    void InputSubsystem::hideFrameEdges()
    {
        if ( _hiddenEdgeDepth++ > 0 )
            return;
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
                pDev->hideFrameEdges();
        }
        _listHiddenFramePress.clear();
        _listHiddenFramePress.swap( _listFramePress );
        _hiddenFrameLookDelta = _frameLookDelta;
        _frameLookDelta       = float2{};
        // 맵은 숨긴 장치를 다시 읽는다(장치보다 뒤).
        if ( _pInputMap != nullptr )
            _pInputMap->hideFrameEdges();
        for ( const unique_ptr<InputMap>& pUserMap : _listUserMap )
        {
            pUserMap->hideFrameEdges();
        }
    }

    void InputSubsystem::restoreFrameEdges()
    {
        SW_ASSERT( _hiddenEdgeDepth > 0 && "hideFrameEdges 없이 restoreFrameEdges 를 불렀다" );
        if ( --_hiddenEdgeDepth > 0 )
            return;
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
                pDev->restoreFrameEdges();
        }
        _listFramePress.swap( _listHiddenFramePress );
        _frameLookDelta = _hiddenFrameLookDelta;
        if ( _pInputMap != nullptr )
            _pInputMap->restoreFrameEdges();
        for ( const unique_ptr<InputMap>& pUserMap : _listUserMap )
        {
            pUserMap->restoreFrameEdges();
        }
    }

    void InputSubsystem::onWindowFocusLost()
    {
        syncMouseLock();
        resetAllDeviceState();
    }

    void InputSubsystem::onAppSuspended()
    {
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            GamepadDevice* const pPad = getGamepad( padIndex );
            if ( pPad == nullptr )
                continue;
            pPad->stopVibration();
            pPad->pauseOutput( 0.0f ); // 멈춘 동안은 프레임이 돌지 않아 끄기 명령을 지금 내보낸다. 돌아온 첫 폴링이 방아쇠 효과를 되돌린다
        }
        postWindowStateEvent( RawInputEvent::makeFocusChange( false ) );
    }

    void InputSubsystem::resetAllDeviceState()
    {
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr )
                pDev->resetState();
        }
        // 키가 모두 떼어졌으니 가릴 키도 없다.
        for ( uint64& word : _arrCapturedKeyMask )
        {
            word = 0;
        }
        for ( uint32& mask : _arrCapturedGamepadMask )
        {
            mask = 0;
        }
    }

    void InputSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary != GameInstanceBoundary::Ended )
            return;
        resetAllDeviceState(); // 누른 키 · 진동
        closeLocalUsers();
        setCursorShape( CursorShape::Arrow );
        clearMouseClipSubRect();
    }

    const utf8* InputSubsystem::findGameInstanceStateName() const
    {
        return _listUserDevices.empty() ? nullptr : "local users";
    }

    Subscription InputSubsystem::claimKeyboardFocus( InputKeyboardFocus owner )
    {
        SW_ASSERT( owner != InputKeyboardFocus::Game && owner != InputKeyboardFocus::Count );
        if ( owner == InputKeyboardFocus::Game || owner == InputKeyboardFocus::Count )
            return Subscription{};
        ++_arrKeyboardClaimCount[static_cast<size_t>( owner )];
        syncKeyboardFocus();
        return _keyboardFocusSubscriptions.issue( static_cast<uint64>( owner ) );
    }

    void InputSubsystem::releaseKeyboardFocus( uint64 ownerID )
    {
        --_arrKeyboardClaimCount[static_cast<size_t>( ownerID )];
        syncKeyboardFocus();
    }

    void InputSubsystem::syncKeyboardFocus()
    {
        InputKeyboardFocus focus = InputKeyboardFocus::Game;
        for ( size_t ownerIndex = 0; ownerIndex < kKeyboardFocusCount; ++ownerIndex )
        {
            if ( _arrKeyboardClaimCount[ownerIndex] > 0 )
                focus = static_cast<InputKeyboardFocus>( ownerIndex );
        }
        if ( _keyboardFocus == focus )
            return;
        _keyboardFocus = focus;
        // 글을 받는 포커스만 입력기를 켠다 - 게임이 키보드를 가진 동안 입력기가 WASD 를 조합으로 가져가지 않는다(언리얼 · SDL 도 글 칸에서만 켠다). 도구 창은 에디터가 글 칸마다 따로 알린다.
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow != nullptr )
            pWindow->requestTextInput( WindowTextInputClient::Engine, focus == InputKeyboardFocus::UI || focus == InputKeyboardFocus::DevConsole );
        // 개발 콘솔이나 텍스트 입력이 키보드를 가진 동안은 마우스도 놓는다(커서로 창 밖이나 제목 표시줄에 갈 수 있게).
        syncMouseLock();
    }

    bool InputSubsystem::isKeyVisibleToGame( Key key ) const
    {
        if ( _keyboardFocus != InputKeyboardFocus::Game )
            return false;
        const size_t keyIndex = static_cast<size_t>( key );
        if ( keyIndex >= kEnumCount<Key> )
            return true;
        return ( _arrCapturedKeyMask[keyIndex / 64] & ( uint64{ 1 } << ( keyIndex % 64 ) ) ) == 0;
    }

    bool InputSubsystem::isGamepadControlVisibleToGame( uint32 deviceIndex, uint16 controlIndex ) const
    {
        if ( _keyboardFocus == InputKeyboardFocus::DevConsole )
            return false;
        if ( deviceIndex >= kMaxGamepadSlot )
            return true;
        return ( _arrCapturedGamepadMask[deviceIndex] & InputSubsystemInternal::makeGamepadControlBit( controlIndex ) ) == 0;
    }

    void InputSubsystem::captureHeldGamepadControls()
    {
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            const GamepadDevice* pPad = getGamepad( padIndex );
            if ( pPad != nullptr )
                _arrCapturedGamepadMask[padIndex] |= InputSubsystemInternal::collectDownMask( *pPad );
        }
    }

    void InputSubsystem::releaseCapturedGamepadControls()
    {
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            if ( _arrCapturedGamepadMask[padIndex] == 0 )
                continue;
            const GamepadDevice* pPad = getGamepad( padIndex );
            // 패드가 없어졌으면 가릴 컨트롤도 없다. 있으면 아직 누르고 있는 것만 남긴다.
            _arrCapturedGamepadMask[padIndex] &= pPad != nullptr ? InputSubsystemInternal::collectDownMask( *pPad ) : 0u;
        }
    }

    void InputSubsystem::releaseCapturedKeys()
    {
        if ( _pKeyboard == nullptr )
            return;
        for ( size_t wordIndex = 0; wordIndex < kKeyMaskWordCount; ++wordIndex )
        {
            MathUtil::forEachSetBit( _arrCapturedKeyMask[wordIndex], [this, wordIndex]( uint32 bitIndex )
            {
                const Key key = static_cast<Key>( wordIndex * 64 + bitIndex );
                if ( _pKeyboard->isKeyDown( key ) == false )
                    _arrCapturedKeyMask[wordIndex] &= ~( uint64{ 1 } << bitIndex );
            } );
        }
    }

    Subscription InputSubsystem::registerTextInputCallback( TextInputDelegate callback, InputKeyboardFocus owner )
    {
        SW_ASSERT( owner != InputKeyboardFocus::Count );
        if ( owner == InputKeyboardFocus::Count )
            return Subscription{};
        return _arrOnTextInput[static_cast<size_t>( owner )].bind( std::move( callback ) );
    }

    Subscription InputSubsystem::registerTextCompositionCallback( TextInputDelegate callback, InputKeyboardFocus owner )
    {
        SW_ASSERT( owner != InputKeyboardFocus::Count );
        if ( owner == InputKeyboardFocus::Count )
            return Subscription{};
        return _arrOnTextComposition[static_cast<size_t>( owner )].bind( std::move( callback ) );
    }

    void InputSubsystem::setActiveGlyphStyle( InputGlyphStyle type )
    {
        if ( _activeGlyphStyle != type )
        {
            _activeGlyphStyle = type;
            if ( _onActiveDeviceChanged.isBound() )
                _onActiveDeviceChanged.get()( type );
        }
    }

    bool InputSubsystem::wasAnyInputPressed() const
    {
        // 키보드는 게임이 포커스를 가질 때만 "아무 키" 로 본다. 콘솔에 치는 글자가 "Press Any Key" 를 넘기지 않게 하기 위해서다.
        const bool bKeyboardAnyKey = _pKeyboard != nullptr && _keyboardFocus == InputKeyboardFocus::Game && _pKeyboard->wasAnyKeyPressed();
        if ( bKeyboardAnyKey )
            return true;

        if ( _pMouse != nullptr && _pMouse->wasAnyButtonPressed() )
            return true;

        const bool bGamepadAnyButton = _pGamepad != nullptr && _pGamepad->isConnected() && _pGamepad->wasAnyButtonPressed();
        if ( bGamepadAnyButton )
            return true;

        return false;
    }

    bool InputSubsystem::findFirstPressedSlot( InputKey& outSlot ) const
    {
        if ( _pKeyboard != nullptr && _keyboardFocus != InputKeyboardFocus::DevConsole )
        {
            for ( uint32 index = static_cast<uint32>( Key::Unknown ) + 1; index < kEnumCount<Key>; ++index )
            {
                if ( _pKeyboard->wasKeyPressed( static_cast<Key>( index ) ) )
                {
                    outSlot = InputKey::fromKey( static_cast<Key>( index ) );
                    return true;
                }
            }
        }
        if ( _pMouse != nullptr )
        {
            for ( const MouseButton mouseButton : EnumRange<MouseButton>{} )
            {
                if ( _pMouse->wasButtonPressed( mouseButton ) )
                {
                    outSlot = InputKey::fromMouseButton( mouseButton );
                    return true;
                }
            }
        }
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            const GamepadDevice* pPad = getGamepad( padIndex );
            if ( pPad == nullptr || pPad->isConnected() == false )
                continue;
            for ( const GamepadButton gamepadButton : EnumRange<GamepadButton>{} )
            {
                if ( pPad->wasButtonPressed( gamepadButton ) )
                {
                    outSlot = InputKey::fromGamepadButton( gamepadButton, static_cast<uint8>( padIndex ) );
                    return true;
                }
            }
        }
        return false;
    }

    void InputSubsystem::onTextInput( string_view text )
    {
        const TextInputDelegate& onTextInput = _arrOnTextInput[static_cast<size_t>( _keyboardFocus )].get();
        if ( text.empty() == false && onTextInput.isBound() )
            onTextInput( text );
    }

    void InputSubsystem::onTextComposition( string_view text )
    {
        // 빈 글도 넘긴다 - 조합이 취소됐다는 소식이다. 막으면 위젯에 지운 조합 글이 남는다.
        const TextInputDelegate& onTextComposition = _arrOnTextComposition[static_cast<size_t>( _keyboardFocus )].get();
        if ( onTextComposition.isBound() )
            onTextComposition( text );
    }

    void InputSubsystem::postWindowTextInput( const WindowTextInputEvent& event )
    {
        if ( event._kind == WindowTextInputKind::Composition )
        {
            postTextComposition( event._text );
            return;
        }
        string_view rest = event._text;
        while ( rest.empty() == false )
        {
            // 글자 중간에서 자르지 않는다. 경계가 없으면(UTF-8 이 아니다) 0 이다.
            const size_t length = StringUtil::floorToUTF8Boundary( rest, RawInputEvent::kMaxTextBytes );
            if ( length == 0 )
                return; // UTF-8 이 아닌 글이다(연속 바이트만 있다) - 나눌 경계가 없다
            (void)postRawEvent( RawInputEvent::makeTextInput( rest.substr( 0, length ) ) );
            rest.remove_prefix( length );
        }
    }

    void InputSubsystem::postTextComposition( string_view text )
    {
        string_view rest = text;
        do
        {
            size_t length = StringUtil::floorToUTF8Boundary( rest, RawInputEvent::kMaxTextBytes );
            if ( length == 0 && rest.empty() == false )
                length = rest.size(); // UTF-8 이 아닌 글이다(나눌 경계가 없다) - 마지막 조각으로 넣어 칸에서 잘린다, 이어짐을 남기지 않는다
            const string_view piece = rest.substr( 0, length );
            rest.remove_prefix( length );
            (void)postRawEvent( RawInputEvent::makeTextComposition( piece, rest.empty() == false ) ); // 빈 글도 넣는다 - 조합 취소다
        } while ( rest.empty() == false );
    }

    void InputSubsystem::setTextInputArea( const WindowTextInputArea& area )
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow != nullptr )
            pWindow->setTextInputArea( area );
    }

    float2 InputSubsystem::getMousePositionNormalized() const
    {
        if ( _pMouse == nullptr || _gameView.isEmpty() )
            return float2{};
        const float32 localX = static_cast<float32>( _pMouse->getPositionX() - _gameView._origin._x );
        const float32 localY = static_cast<float32>( _pMouse->getPositionY() - _gameView._origin._y );
        return float2{ MathUtil::clamp( localX / static_cast<float32>( _gameView._size._x ), 0.0f, 1.0f ),
                       MathUtil::clamp( localY / static_cast<float32>( _gameView._size._y ), 0.0f, 1.0f ) };
    }

    int2 InputSubsystem::getMouseDelta() const
    {
        return _pMouse != nullptr ? _pMouse->getDelta() : int2{};
    }

    bool InputSubsystem::isPointerOwnedByGame() const
    {
        // 배타 가상 입력 중에는 게임이 OS 포인터를 잡지 않는다(사람이 같은 기계를 쓴다). 잠금 모드(장치 상태)는 남겨 두고, 가상 입력을 떼면 `syncMouseLock` 이 다시 건다.
        if ( isOSInputSuppressed() )
            return false;
        const bool bInputWindowInactive = _bWindowFocused == SW_FALSE || _bAltHeld == SW_TRUE || _keyboardFocus != InputKeyboardFocus::Game;
        if ( bInputWindowInactive )
            return false;
        return _pMouse == nullptr || _pMouse->getLockMode() == MouseLockMode::None || _bMouseLockEngaged == SW_TRUE;
    }

    bool InputSubsystem::isMouseLockActive() const
    {
        return _pMouse != nullptr && _pMouse->getLockMode() != MouseLockMode::None && isPointerOwnedByGame();
    }

    bool InputSubsystem::markUnsupportedReported( UnsupportedWindowFeature feature )
    {
        const uint32 featureBit = EnumUtil::bit<uint32>( feature );
        return ( _unsupportedReportedMask.fetch_or( featureBit ) & featureBit ) == 0;
    }

    WindowPointerLock InputSubsystem::toWindowPointerLock( MouseLockMode mode )
    {
        switch ( mode )
        {
            case MouseLockMode::LockedInCenter:
                return WindowPointerLock::Locked;
            case MouseLockMode::ConfinedToWindow:
                return WindowPointerLock::Confined;
            case MouseLockMode::None:
                return WindowPointerLock::Released;
        }
        return WindowPointerLock::Released;
    }

    void InputSubsystem::syncMouseLock()
    {
        if ( isMouseLockActive() )
            applyMouseLockMode();
        else
            releaseMouseLockMode();

        // `ShowCursor` 는 카운터다. 바뀔 때만 부른다. 부를 때마다 더하면 레이어 하나를 올릴 때마다 숨김을 해제하는 호출이 한 번 더 필요해진다.
        const bool bHide = _pMouse != nullptr && _pMouse->isCursorVisible() == false && isPointerOwnedByGame();
        if ( bHide == ( _bCursorHiddenApplied == SW_TRUE ) )
            return;
        setCursorVisiblePlatform( bHide == false );
        _bCursorHiddenApplied = bHide ? SW_TRUE : SW_FALSE;
        if ( bHide == false )
            applyCursorShapePlatform(); // 숨긴 동안 바뀐 모양을 다시 보일 때 적용한다(X11 은 보이기가 기본 커서로 되돌린다)
    }

    void InputSubsystem::setCursorShape( CursorShape shape )
    {
        if ( _cursorShape == shape )
            return;
        _cursorShape = shape;
        if ( _bCursorHiddenApplied == SW_FALSE )
            applyCursorShapePlatform();
    }

    void InputSubsystem::onPlatformFocusChanged( bool bFocused )
    {
        _bWindowFocused = bFocused ? SW_TRUE : SW_FALSE;
        if ( bFocused == false )
        {
            _bMouseLockEngaged = SW_FALSE;
            _bAltHeld          = SW_FALSE; // Alt+Tab 의 Alt 뗌은 다른 창으로 간다
        }
        // OS 접근성 단축키(Shift 다섯 번 등)는 창이 앞에 있는 동안만 끈다 — 다른 창으로 가면 사용자의 설정으로 되돌린다(감사 P-11, 언리얼 FWindowsApplication 의 활성화 처리와 같다).
        // 배포 빌드만 한다: OS 전역 설정이라 병렬로 도는 테스트 · 개발 프로세스가 서로의 "끈 상태" 를 원래 값으로 적어 꺼진 채 남길 수 있다.
#if defined( SW_SHIPPING )
        if ( bFocused )
            disableWindowsAccessibilityShortcuts();
        else
            restoreWindowsAccessibilityShortcuts();
#endif
        syncMouseLock();
    }

    bool InputSubsystem::onPlatformPointerPressed( MouseButton button )
    {
        if ( _bWindowFocused == SW_FALSE || _bMouseLockEngaged == SW_TRUE )
            return false;
        const bool bWasActive = isMouseLockActive();
        _bMouseLockEngaged    = SW_TRUE;
        syncMouseLock();
        // 잠금을 건 그 누름은 "창으로 돌아온다" 는 뜻이라 게임에 넘기지 않는다(언리얼 뷰포트의 마우스 캡처 클릭과 같다).
        const bool bIgnoreLockClick = bWasActive || isMouseLockActive() == false || button >= MouseButton::Count;
        if ( bIgnoreLockClick )
            return false;
        _consumedButtonMask = static_cast<uint8>( _consumedButtonMask | EnumUtil::bit<uint32>( button ) );
        return true;
    }

    bool InputSubsystem::onPlatformPointerReleased( MouseButton button )
    {
        if ( isMouseButtonConsumed( button ) == false )
            return false;
        _consumedButtonMask = static_cast<uint8>( _consumedButtonMask & ~EnumUtil::bit<uint32>( button ) );
        return true;
    }

    bool InputSubsystem::isMouseButtonConsumed( MouseButton button ) const
    {
        return button < MouseButton::Count && ( _consumedButtonMask & EnumUtil::bit<uint32>( button ) ) != 0;
    }

    void InputSubsystem::onPlatformAltChanged( bool bHeld )
    {
        const uint8 bNewHeld = bHeld ? SW_TRUE : SW_FALSE;
        if ( _bAltHeld == bNewHeld )
            return;
        _bAltHeld = bNewHeld;
        syncMouseLock();
    }

    void InputSubsystem::postPlatformKey( Key key, bool bDown )
    {
        if ( key == Key::Unknown )
            return;
        if ( key == Key::LeftAlt || key == Key::RightAlt )
            onPlatformAltChanged( bDown );
        postRawEvent( bDown ? RawInputEvent::makeKeyDown( key ) : RawInputEvent::makeKeyUp( key ) );
    }

    void InputSubsystem::postPlatformPointerInput( const PlatformInputEvent& input )
    {
        switch ( input._kind )
        {
            case PlatformInputKind::FocusGained:
            case PlatformInputKind::FocusLost:
            {
                // 장치 상태 리셋은 큐 순서 안에서 한다(Win32 · X11 과 같은 규칙 — `InputSubsystem::beginFrame`)
                const bool bFocused   = input._kind == PlatformInputKind::FocusGained;
                _bNativeWindowFocused = bFocused ? SW_TRUE : SW_FALSE;
                onPlatformFocusChanged( bFocused );
                postWindowStateEvent( RawInputEvent::makeFocusChange( bFocused ) );
                break;
            }
            case PlatformInputKind::PointerMove:
            {
                postRawEvent( RawInputEvent::makeMouseMove( input._x, input._y ) );
                break;
            }
            case PlatformInputKind::PointerDown:
            case PlatformInputKind::PointerUp:
            {
                // 버튼 번호는 DOM 순서다(`PlatformInputEvent`): 0 왼쪽 · 1 가운데 · 2 오른쪽 · 3 뒤로 · 4 앞으로.
                static constexpr MouseButton kArrDomButton[]{ MouseButton::Left, MouseButton::Middle, MouseButton::Right, MouseButton::X1, MouseButton::X2 };
                if ( input._button >= SW_COUNT_OF( kArrDomButton ) )
                    break;
                const MouseButton button = kArrDomButton[input._button];
                const bool        bDown  = input._kind == PlatformInputKind::PointerDown;
                if ( bDown ? onPlatformPointerPressed( button ) : onPlatformPointerReleased( button ) )
                    break;
                postRawEvent( bDown ? RawInputEvent::makeMouseButtonDown( button, input._x, input._y ) : RawInputEvent::makeMouseButtonUp( button, input._x, input._y ) );
                break;
            }
            case PlatformInputKind::Wheel:
            {
                if ( input._wheel != 0.0f )
                    postRawEvent( RawInputEvent::makeMouseWheel( input._wheel ) );
                if ( input._horizontalWheel != 0.0f )
                    postRawEvent( RawInputEvent::makeMouseHorizontalWheel( input._horizontalWheel ) );
                break;
            }
            case PlatformInputKind::PointerRelative:
            {
                // 포인터가 잠긴 동안의 이동이다(위치는 서 있다) — Win32 WM_INPUT 과 같이 위치 없이 이동량만 넘긴다.
                postRawEvent( RawInputEvent::makeMouseRawDelta( input._relativeX, input._relativeY ) );
                break;
            }
            case PlatformInputKind::PointerEnter:
            case PlatformInputKind::PointerLeave:
            {
                postWindowStateEvent( RawInputEvent::makePointerCrossing( input._kind == PlatformInputKind::PointerEnter ) );
                break;
            }
            case PlatformInputKind::KeyDown:
            case PlatformInputKind::KeyUp:
            case PlatformInputKind::TouchDown:
            case PlatformInputKind::TouchMove:
            case PlatformInputKind::TouchUp:
            case PlatformInputKind::GamepadKeyDown:
            case PlatformInputKind::GamepadKeyUp:
            case PlatformInputKind::GamepadAxis:
            case PlatformInputKind::GamepadConnected:
            case PlatformInputKind::GamepadDisconnected:
            case PlatformInputKind::DeviceGyro:
            case PlatformInputKind::GamepadGyro:
            {
                break; // 부르는 쪽이 맡는다
            }
        }
    }

    Subscription InputSubsystem::claimMouseLock( MouseLockMode mode )
    {
        _listMouseLockClaim.push_back( MouseLockClaim{ ++_lastMouseLockID, mode } );
        syncMouseLockClaims();
        return _mouseLockSubscriptions.issue( _lastMouseLockID );
    }

    void InputSubsystem::releaseMouseLock( uint64 id )
    {
        (void)VectorUtil::removeIf( _listMouseLockClaim, [id]( const MouseLockClaim& claim )
        { return claim._id == id; } );
        syncMouseLockClaims();
    }

    Subscription InputSubsystem::claimTriggerEffects( uint32 userIndex, const GamepadTriggerEffect& left, const GamepadTriggerEffect& right )
    {
        TriggerEffectClaim claim;
        claim._id                                                      = ++_lastTriggerEffectID;
        claim._userIndex                                               = userIndex;
        claim._arrEffect[static_cast<uint32>( GamepadTrigger::Left )]  = left;
        claim._arrEffect[static_cast<uint32>( GamepadTrigger::Right )] = right;
        _listTriggerEffectClaim.push_back( claim );
        syncTriggerEffects();
        return _triggerEffectSubscriptions.issue( _lastTriggerEffectID );
    }

    void InputSubsystem::releaseTriggerEffects( uint64 id )
    {
        (void)VectorUtil::removeIf( _listTriggerEffectClaim, [id]( const TriggerEffectClaim& claim )
        { return claim._id == id; } );
        syncTriggerEffects();
    }

    bool InputSubsystem::isUserGamepad( uint32 userIndex, uint32 padIndex ) const
    {
        if ( _listUserDevices.empty() )
            return userIndex == 0;
        if ( userIndex >= _listUserDevices.size() )
            return false;
        const optional<uint32>& pairedPad = _listUserDevices[userIndex]._padIndex;
        return pairedPad.has_value() && *pairedPad == padIndex;
    }

    void InputSubsystem::syncTriggerEffects()
    {
        // 배타 가상 입력(시나리오 · 재생)은 창 포커스와 무관하게 게임을 조작한다 — 무인 실행은 창이 숨어 포커스가 없다. 그동안 실물 패드는 `GamepadDevice::pauseOutput` 이 꺼 둔다
        const bool bPadOwned = _bWindowFocused == SW_TRUE || isOSInputSuppressed();
        // 일시정지 메뉴는 모달이 아니라 커서를 바라는 화면이다 — 모달 · 로딩만 묻는 `isGameInputCaptured` 로는 걸리지 않아 둘 다 본다
        const IInputCaptureQuery* const pCapture   = engine::findSubsystem<IInputCaptureQuery>();
        const bool                      bUIOwned   = pCapture != nullptr && ( pCapture->isGameInputCaptured() || pCapture->shouldShowCursor() );
        const bool                      bGameOwned = bPadOwned && bUIOwned == false;
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            GamepadDevice* const pPad = getGamepad( padIndex );
            if ( pPad == nullptr )
                continue;
            // 이 패드를 쓰는 사용자가 마지막으로 건 것이 이긴다. 게임이 패드를 쥐지 않았으면 건 것이 없는 것과 같다
            const TriggerEffectClaim* pClaim = nullptr;
            for ( const TriggerEffectClaim& claim : _listTriggerEffectClaim )
            {
                if ( bGameOwned && isUserGamepad( claim._userIndex, padIndex ) )
                    pClaim = &claim;
            }
            for ( uint32 triggerIndex = 0; triggerIndex < TriggerEffectClaim::kTriggerCount; ++triggerIndex )
            {
                const GamepadTrigger       trigger = static_cast<GamepadTrigger>( triggerIndex );
                const GamepadTriggerEffect effect  = pClaim != nullptr ? pClaim->_arrEffect[triggerIndex] : GamepadTriggerEffect{};
                // 적응형 방아쇠가 없는 패드는 거절하고 값만 든다 — 다음 프레임에는 같은 값이라 다시 묻지 않는다
                if ( pPad->getTriggerEffect( trigger ) != effect )
                    (void)pPad->setTriggerEffect( trigger, effect );
            }
        }
    }

    void InputSubsystem::syncMouseLockClaims()
    {
        if ( _pMouse == nullptr )
            return;
        const MouseLockMode mode       = _listMouseLockClaim.empty() ? MouseLockMode::None : _listMouseLockClaim.back()._mode;
        const bool          bWasLocked = _pMouse->getLockMode() != MouseLockMode::None;
        _pMouse->setLockMode( mode );
        _pMouse->setCursorVisible( mode == MouseLockMode::None );
        // 잠금을 새로 켤 때 창이 지금 전경이면 바로 잡는다(시작 직후나 Esc 로 다시 잠글 때). 아니면 클라이언트를 눌러야 잡는다.
        if ( mode != MouseLockMode::None && bWasLocked == false )
        {
            const bool bFocused = isWindowFocusedPlatform();
            _bWindowFocused     = bFocused ? SW_TRUE : SW_FALSE;
            _bMouseLockEngaged  = bFocused ? SW_TRUE : SW_FALSE;
        }
        syncMouseLock();
    }

    void InputSubsystem::setMouseClipSubRect( int32 left, int32 top, int32 right, int32 bottom )
    {
        if ( _pMouse != nullptr )
            _pMouse->setClipSubRect( left, top, right, bottom );
        syncMouseLock();
    }

    void InputSubsystem::clearMouseClipSubRect()
    {
        if ( _pMouse != nullptr )
            _pMouse->clearClipSubRect();
        syncMouseLock();
    }

    Subscription InputSubsystem::attachVirtualInput( IVirtualInputSource& source, VirtualInputMode mode, bool bResetState )
    {
        const uint64 id = pushVirtualInput( source, mode, bResetState );
        return id != 0 ? _virtualInputSubscriptions.issue( id ) : Subscription{};
    }

    void InputSubsystem::runVirtualFrames( IVirtualInputSource& source, const vector<float32>& listDeltaSecond )
    {
        const size_t index = _listVirtualInput.size();
        if ( pushVirtualInput( source, VirtualInputMode::Exclusive, true ) == 0 )
            return;
        for ( const float32 deltaSeconds : listDeltaSecond )
        {
            beginFrame( RealSeconds{ deltaSeconds } ); // 가상 입력의 프레임도 실제 시간이다
            endFrame();
        }
        popVirtualInputs( index, false );
        for ( VirtualInputAttachment& attachment : _listVirtualInput )
        {
            attachment._frameIndex -= static_cast<uint32>( listDeltaSecond.size() );
        }
    }

    bool InputSubsystem::isOSInputSuppressed() const
    {
        return VectorUtil::containsBy<&VirtualInputAttachment::_mode>( _listVirtualInput, VirtualInputMode::Exclusive );
    }

    bool InputSubsystem::isOSDeviceInputBlocked() const
    {
        return ContainerUtil::containsIf( _listVirtualInput, []( const VirtualInputAttachment& attachment )
        { return attachment._bOSDeviceInputBlocked; } );
    }

    uint32 InputSubsystem::getVirtualFrameIndex( const IVirtualInputSource& source ) const
    {
        const VirtualInputAttachment* pAttachment = findVirtualInput( source );
        return pAttachment != nullptr ? pAttachment->_frameIndex : 0u;
    }

    const InputSubsystem::VirtualInputAttachment* InputSubsystem::findVirtualInput( const IVirtualInputSource& source ) const
    {
        for ( const VirtualInputAttachment& attachment : _listVirtualInput )
        {
            if ( attachment._pSource == &source )
                return &attachment;
        }
        return nullptr;
    }

    uint64 InputSubsystem::pushVirtualInput( IVirtualInputSource& source, VirtualInputMode mode, bool bResetState )
    {
        if ( findVirtualInput( source ) != nullptr )
        {
            SW_LOG_ERROR_ID( "InputSubsystem.VirtualInputAlreadyAttached", "The virtual input source is already attached - release its attachment before attaching it again" );
            return 0;
        }
        const bool bWasExclusive = isOSInputSuppressed();
        _listVirtualInput.push_back( VirtualInputAttachment{ &source, ++_lastVirtualInputID, 0, mode, false } ); // OS 장치 막기는 붙이는 쪽(자동화 실행기)이 켠다
        // 사람이 누르고 있던 입력과 큐에 남은 OS 이벤트가 첫 프레임에 새지 않게 지운다.
        if ( bResetState )
            resetAllDeviceState();
        // 배타 모드는 사람의 장치를 버린다. 포인터도 (0, 0) 에서 시작해야(가상 입력 스크립트의 단추 이벤트 기본 위치와 같다) 붙기 전 실제 마우스 위치가
        // 커서를 따라가는 게임 상태(건설 커서 등)에 새지 않는다. 새면 같은 시나리오가 실행마다 다른 결과를 낸다.
        const bool bExclusive = mode == VirtualInputMode::Exclusive;
        if ( bExclusive )
        {
            _queueRawEvent.clear();
            _listQueuedEvent.clear();
            if ( bResetState && _pMouse != nullptr )
                _pMouse->setPositionWithoutDelta( 0, 0 );
        }
        if ( isOSInputSuppressed() != bWasExclusive )
            setGamepadVirtualSession( true );
        syncMouseLock();
        SW_LOG_INFO_ID( "InputSubsystem.VirtualInputAttached", "Virtual input attached (%#)", bExclusive ? "exclusive" : "mixed" );
        return _lastVirtualInputID;
    }

    void InputSubsystem::popVirtualInputs( size_t index, bool bResetState )
    {
        const bool   bWasExclusive = isOSInputSuppressed();
        const uint32 frameCount    = _listVirtualInput[index]._frameIndex;
        while ( _listVirtualInput.size() > index )
        {
            _virtualInputSubscriptions.detach( _listVirtualInput.back()._id ); // 함께 떨어지는 위 붙임의 구독을 무효화한다(이미 풀린 자신의 구독은 목록에 없다)
            _listVirtualInput.pop_back();
        }
        if ( bResetState )
            resetAllDeviceState();
        if ( isOSInputSuppressed() != bWasExclusive )
            setGamepadVirtualSession( false );
        syncMouseLock();
        SW_LOG_INFO_ID( "InputSubsystem.VirtualInputDetachedAfter", "Virtual input detached after %# frame(s), %# still attached", frameCount, static_cast<uint32>( index ) );
    }

    void InputSubsystem::releaseVirtualInput( uint64 id )
    {
        for ( size_t index = 0; index < _listVirtualInput.size(); ++index )
        {
            if ( _listVirtualInput[index]._id == id )
            {
                popVirtualInputs( index, true );
                return;
            }
        }
    }

    void InputSubsystem::setOSDeviceInputBlocked( bool bBlocked )
    {
        // 배타 가상 입력 없이 막으면 사람도 자동화도 입력을 넣지 못한다. 맨 위 붙임이 배타일 때만 켠다.
        const bool bApply = bBlocked && isVirtualInputAttached() && _listVirtualInput.back()._mode == VirtualInputMode::Exclusive;
        if ( bBlocked && bApply == false )
            SW_LOG_WARNING_ID( "InputSubsystem.OSDeviceInputStays", "OS device input stays live: blocking needs an exclusive virtual input source" );
        if ( isVirtualInputAttached() )
            _listVirtualInput.back()._bOSDeviceInputBlocked = bApply;
    }

    bool InputSubsystem::shouldDropNativeEvent( const NativeWindowEvent& event ) const
    {
        return isOSDeviceInputBlocked() && ( event.isMouseInput() || event.isKeyboardInput() );
    }

    void InputSubsystem::setGamepadVirtualSession( bool bVirtual )
    {
        for ( unique_ptr<IInputDevice>& pDev : _listDevice )
        {
            if ( pDev != nullptr && pDev->getDeviceKind() == InputDeviceKind::Gamepad )
                static_cast<GamepadDevice*>( pDev.get() )->setVirtualSession( bVirtual );
        }
    }

    SW_ENGINE_SUBSYSTEM_SLOT( InputSubsystem );
    SW_ENGINE_SUBSYSTEM( InputSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
