#include "pch.h"

#include "Engine/Platform/Window/Android/AndroidWindow.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Window/Android/AndroidJNIString.h"
#include "Engine/Platform/Window/Android/ScopedAndroidJNI.h"
#include "Engine/Platform/Window/AndroidTrimMemory.h"
#include "Engine/Platform/Window/WindowPlatform.h"

#include <android/configuration.h>
#include <android/input.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/sensor.h>
#include <android_native_app_glue.h>
#include <jni.h>

namespace sw
{
    namespace
    {
        struct AndroidWindowInternal
        {
            static android_app*   s_pApp;
            static AndroidWindow* s_pWindow; ///< 명령 · 입력 콜백이 찾는 창(한 액티비티에 하나)

            static constexpr int32  kEmptyGamepadSlot    = -1;
            static constexpr uint32 kGamepadScanInterval = 60; ///< 패드 장치 대조 간격(메시지 처리 수 — 60 Hz 에서 1 초). JNI 왕복이라 프레임마다 하지 않는다

            /** @brief 패드 · 조이스틱 입력 장치인지입니다(https://developer.android.com/develop/ui/views/touch-and-input/game-controllers/controller-input — 출처 비트가 장치 종류를 모두 담는다). */
            static bool isGamepadSource( int32 source )
            {
                return ( source & AINPUT_SOURCE_GAMEPAD ) == AINPUT_SOURCE_GAMEPAD || ( source & AINPUT_SOURCE_JOYSTICK ) == AINPUT_SOURCE_JOYSTICK;
            }

            /** @brief 지금 붙은 패드 · 조이스틱 입력 장치 번호를 @p outListID 에 담습니다(`InputDevice.getDeviceIds` · `getSources`). 못 읽으면 false 입니다. */
            static bool readGamepadDeviceIDs( vector<int32>& outListID )
            {
                outListID.clear();
                const ScopedAndroidJNI              jni;
                const ScopedAndroidJNI::ClassTable& table      = ScopedAndroidJNI::getClassTable();
                const jclass                        deviceC    = table._inputDevice;
                const jmethodID                     getDevice  = table._inputDeviceGetDevice;
                const jmethodID                     getSources = table._inputDeviceGetSources;
                const jintArray                     arrID      = static_cast<jintArray>( jni.callStaticObject( deviceC, table._inputDeviceGetDeviceIds ) );
                const bool                          bNoMethods = getDevice == nullptr || getSources == nullptr;
                if ( arrID == nullptr || bNoMethods )
                    return false;
                JNIEnv* const pEnv  = jni.getEnv();
                const jsize   count = pEnv->GetArrayLength( arrID );
                jint* const   pId   = pEnv->GetIntArrayElements( arrID, nullptr );
                if ( pId == nullptr )
                    return false;
                for ( jsize index = 0; index < count; ++index )
                {
                    const jobject device = jni.callStaticObject( deviceC, getDevice, pId[index] );
                    if ( device == nullptr )
                        continue;
                    const optional<jint> sources = jni.callInt( device, getSources );
                    if ( sources.has_value() && isGamepadSource( *sources ) )
                        outListID.push_back( static_cast<int32>( pId[index] ) );
                    pEnv->DeleteLocalRef( device );
                }
                pEnv->ReleaseIntArrayElements( arrID, pId, JNI_ABORT );
                return true;
            }

            /**
             * @brief 키 이벤트가 낸 글자(코드 포인트)입니다. 글자가 없거나(기능 키) 못 읽으면 0 입니다.
             * @details `new KeyEvent( downTime, eventTime, action, code, repeat, metaState, deviceId, scancode, flags, source ).getUnicodeChar( metaState )` —
             *          https://developer.android.com/reference/android/view/KeyEvent#getUnicodeChar(int). 조합 악센트(COMBINING_ACCENT 비트)는 글자가 아니다.
             */
            static uint32 readKeyUnicode( AInputEvent* pEvent )
            {
                const ScopedAndroidJNI              jni;
                const ScopedAndroidJNI::ClassTable& table            = ScopedAndroidJNI::getClassTable();
                const int32                         metaState        = AKeyEvent_getMetaState( pEvent );
                const jobject                       keyEvent         = jni.newObject( table._keyEvent, table._keyEventConstruct, static_cast<jlong>( AKeyEvent_getDownTime( pEvent ) / constant::time::kNanosecondsPerMillisecond ),
                                                                                      static_cast<jlong>( AKeyEvent_getEventTime( pEvent ) / constant::time::kNanosecondsPerMillisecond ), AKeyEvent_getAction( pEvent ),
                                                                                      AKeyEvent_getKeyCode( pEvent ), AKeyEvent_getRepeatCount( pEvent ), metaState, AInputEvent_getDeviceId( pEvent ),
                                                                                      AKeyEvent_getScanCode( pEvent ), AKeyEvent_getFlags( pEvent ), AInputEvent_getSource( pEvent ) );
                const optional<jint>                unicode          = jni.callInt( keyEvent, table._keyEventGetUnicodeChar, metaState );
                constexpr uint32                    kCombiningAccent = 0x80000000u; // KeyCharacterMap.COMBINING_ACCENT
                const uint32                        codepoint        = unicode.has_value() ? static_cast<uint32>( *unicode ) : 0u;
                return ( codepoint & kCombiningAccent ) != 0 ? 0 : codepoint;
            }

            /** @brief 지금 화면 회전(`Display.getRotation`, 0 ~ 3)입니다. 못 읽으면 비어 있습니다. */
            static optional<int32> readDisplayRotation()
            {
                const ScopedAndroidJNI              jni;
                const ScopedAndroidJNI::ClassTable& table   = ScopedAndroidJNI::getClassTable();
                const jobject                       manager = jni.getSystemService( "window" );
                const jobject                       display = jni.callObject( manager, table._windowManagerGetDefaultDisplay );
                return jni.callInt( display, table._displayGetRotation );
            }

            /** @brief ALooper 를 한 번 비웁니다. @p timeoutMs 가 0 이면 기다리지 않는다. 끝내라고 하면 false 입니다. */
            static bool pollLooper( int32 timeoutMs )
            {
                int32                events  = 0;
                android_poll_source* pSource = nullptr;
                for ( ;; )
                {
                    pSource            = nullptr;
                    const int32 result = ALooper_pollOnce( timeoutMs, nullptr, &events, reinterpret_cast<void**>( &pSource ) );
                    if ( result == ALOOPER_POLL_CALLBACK )
                    {
                        timeoutMs = 0; // 콜백(자이로)이 이미 처리했다 — 남은 것을 마저 비운다
                        continue;
                    }
                    if ( result < 0 )
                        break;
                    if ( pSource != nullptr )
                        pSource->process( s_pApp, pSource );
                    if ( s_pApp->destroyRequested != 0 )
                        return false;
                    timeoutMs = 0; // 첫 기다림 뒤에는 쌓인 것만 비운다
                }
                return s_pApp->destroyRequested == 0;
            }

            static constexpr int32  kGyroSamplingPeriodMicroseconds = 16667; ///< 60 Hz
            static constexpr size_t kGyroEventBatch                 = 8;

            /** @brief 앱 패키지 이름(`Context.getPackageName`)입니다. 못 읽으면 빈 글입니다. */
            static string readPackageName()
            {
                const ScopedAndroidJNI jni;
                const jobject          name = jni.callObject( jni.getActivity(), ScopedAndroidJNI::getClassTable()._contextGetPackageName );
                return name != nullptr ? AndroidJNIString::toUTF8( jni.getEnv(), static_cast<jstring>( name ) ) : string{};
            }

            static constexpr const utf8* kPadSensorClassName = "com.swengine.engine.SWPadSensor";
            static constexpr jsize       kPadGyroAxisCount   = 3;

            static constexpr const utf8* kMemoryWatcherClassName = "com.swengine.engine.SWMemoryWatcher";
            static constexpr uint32      kPendingMemoryLow       = 1u;
            static constexpr uint32      kPendingMemoryCritical  = 2u;
        };

        android_app*   AndroidWindowInternal::s_pApp    = nullptr;
        AndroidWindow* AndroidWindowInternal::s_pWindow = nullptr;

        const WindowPlatform::Factory s_androidWindowFactory{
            []() -> unique_ptr<GenericWindow>
        { return make_unique<AndroidWindow>(); },
            []() -> unique_ptr<ISplashBackend>
        { return nullptr; } }; // 스플래시는 액티비티 테마(windowSplashScreen)가 그린다
        const WindowPlatform::AutoRegister s_androidWindowAutoRegister{ &s_androidWindowFactory };
    } // namespace

    AndroidWindow::AndroidWindow()
        : CallbackInputWindow{}
        , _arrGamepadDeviceID{}
        , _gamepadScanCountdown{ 0 }
        , _pInputView{}
        , _memoryWatcher{ nullptr }
        , _pendingTrimMemory{ 0 }
        , _gyroSensor{}
        , _arrPadGyro{}
        , _displayQuarterTurns{ 0 }
    {
        for ( int32& deviceId : _arrGamepadDeviceID )
        {
            deviceId = AndroidWindowInternal::kEmptyGamepadSlot;
        }
    }

    string AndroidWindow::readIntentArguments()
    {
        // activity.getIntent().getStringExtra( "args" ) — https://developer.android.com/reference/android/content/Intent#getStringExtra(java.lang.String)
        const ScopedAndroidJNI jni;
        if ( jni.isValid() == false )
            return {};
        const jobject activity  = jni.getActivity();
        const jobject intent    = jni.callObject( activity, jni.getMethod( jni.getObjectClass( activity ), "getIntent", "()Landroid/content/Intent;" ) );
        const jstring extraName = jni.newString( kIntentArgumentsExtra );
        const jstring extra     = static_cast<jstring>( extraName != nullptr ? jni.callObject( intent, jni.getMethod( jni.getObjectClass( intent ), "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;" ), extraName )
                                                                             : nullptr );
        string        arguments = AndroidJNIString::toUTF8( jni.getEnv(), extra ); // 경로 · 시나리오 이름의 평면 밖 글자를 깨뜨리지 않는다
        if ( jni.hadException() )
            SW_LOG_ERROR_ID( "AndroidWindow.IntentArgumentsFailed", "Android: reading the launch intent's '%#' extra threw - starting without a command line", kIntentArgumentsExtra );
        return arguments;
    }

    AndroidWindow::~AndroidWindow()
    {
        destroy();
    }

    void AndroidWindow::setApplication( android_app* pApp )
    {
        AndroidWindowInternal::s_pApp = pApp;
        if ( pApp != nullptr )
            ScopedAndroidJNI::cacheClassTable(); // 범위가 앱으로 JavaVM 을 찾으므로 앱을 정한 뒤다
    }

    android_app* AndroidWindow::getApplication()
    {
        return AndroidWindowInternal::s_pApp;
    }

    bool AndroidWindow::waitForInitialSurface()
    {
        android_app* const pApp = AndroidWindowInternal::s_pApp;
        if ( pApp == nullptr )
            return false;
        // 표면은 `pApp->window` 가 알려 준다 — `process_cmd` 가 `android_app_pre_exec_cmd`(APP_CMD_INIT_WINDOW 에서 window 를 채운다)를 먼저 부르고 `onAppCmd != NULL` 일 때만 처리기를 부른다.
        // 출처: https://android.googlesource.com/platform/ndk/+/refs/heads/main/sources/android/native_app_glue/android_native_app_glue.c
        pApp->onAppCmd                 = nullptr;
        constexpr int32 kPollTimeoutMs = 100;
        while ( pApp->window == nullptr )
        {
            if ( AndroidWindowInternal::pollLooper( kPollTimeoutMs ) == false )
                return false;
        }
        return true;
    }

    bool AndroidWindow::initializeWindow( const utf8* pTitle, uint32 /*width*/, uint32 /*height*/ )
    {
        // 표면 크기는 기기가 정한다(전체 화면) — 설정의 창 크기를 따르지 않는다
        android_app* const pApp   = AndroidWindowInternal::s_pApp;
        const bool         bNoApp = storeTitle( pTitle ) == false || pApp == nullptr;
        if ( bNoApp || pApp->window == nullptr )
        {
            SW_LOG_ERROR_ID( "AndroidWindow.NoNativeWindow", "Android window needs the native window first (AndroidWindow::waitForInitialSurface before App::initialize)" );
            return false;
        }
        AndroidWindowInternal::s_pWindow = this;
        pApp->userData                   = this;
        pApp->onAppCmd                   = &AndroidWindow::onAppCommand;
        pApp->onInputEvent               = &AndroidWindow::onInputEvent;
        _pInputView                      = make_unique<InputView>();
        if ( _pInputView->attach( pApp, &AndroidWindow::onInputViewReady ) == false )
        {
            _pInputView.reset();
            destroy();
            return false; // 입력기 조합 없이 띄우지 않는다 — 이유는 attach 가 남겼다
        }
        if ( attachMemoryWatcher() == false )
        {
            destroy();
            return false; // 메모리 통지 없이 띄우지 않는다 — 배경에서 까닭 없이 죽는다
        }
        syncSurfaceMetrics();
        applyTextInputWanted( isTextInputWanted() );
        applyPlatformFocus( true );
        applyMotionSensorWanted( isMotionSensorWanted() );
        return true;
    }

    void AndroidWindow::queueDeviceGyro()
    {
        float3 deviceRate;
        if ( _gyroSensor.takeAverage( deviceRate ) == false )
            return;
        PlatformInputEvent input{};
        input._type      = PlatformInputType::DeviceGyro;
        input._button    = static_cast<uint8>( _displayQuarterTurns );
        input._relativeX = MathUtil::toDegree( deviceRate._x );
        input._relativeY = MathUtil::toDegree( deviceRate._y );
        input._wheel     = MathUtil::toDegree( deviceRate._z );
        queueInput( input );
    }

    void AndroidWindow::queueGamepadGyro()
    {
        for ( uint32 slot = 0; slot < kMaxGamepadSlot; ++slot )
        {
            float3 rate;
            if ( _arrPadGyro[slot].read( rate ) )
                queueGamepadGyroRate( slot, rate );
        }
    }

    void AndroidWindow::queueGamepadGyroRate( uint32 slot, const float3& rate )
    {
        PlatformInputEvent input{};
        input._type         = PlatformInputType::GamepadGyro;
        input._pointerIndex = static_cast<uint16>( slot );
        input._keyCode      = _arrPadGyro[slot].getVendorID();
        input._relativeX    = MathUtil::toDegree( rate._x );
        input._relativeY    = MathUtil::toDegree( rate._y );
        input._wheel        = MathUtil::toDegree( rate._z );
        queueInput( input );
    }

    void AndroidWindow::syncPadGyro( uint32 slot )
    {
        const bool bPresent = _arrGamepadDeviceID[slot] != AndroidWindowInternal::kEmptyGamepadSlot;
        const bool bWanted  = isMotionSensorWanted() && hasFocus();
        if ( bPresent && bWanted )
            _arrPadGyro[slot].open( _arrGamepadDeviceID[slot] );
        else if ( _arrPadGyro[slot].close() )
            queueGamepadGyroRate( slot, float3{} );
    }

    void AndroidWindow::destroy()
    {
        _gyroSensor.setEnabled( false );
        for ( PadGyro& padGyro : _arrPadGyro )
        {
            (void)padGyro.close();
        }
        _pInputView.reset(); // Java 뷰를 떼고 파이프를 닫는다 — 아래에서 콜백을 풀기 전에
        detachMemoryWatcher();
        android_app* const pApp = AndroidWindowInternal::s_pApp;
        if ( pApp != nullptr && AndroidWindowInternal::s_pWindow == this )
        {
            pApp->onAppCmd     = nullptr;
            pApp->onInputEvent = nullptr;
            pApp->userData     = nullptr;
        }
        if ( AndroidWindowInternal::s_pWindow == this )
            AndroidWindowInternal::s_pWindow = nullptr;
    }

    bool AndroidWindow::processMessages()
    {
        // 명령 · 입력 콜백이 이 안에서 불린다(같은 스레드) — 모인 입력은 바탕이 처리기로 넘긴다.
        if ( AndroidWindowInternal::pollLooper( 0 ) == false )
            forceClose();
        deliverTrimMemory();
        if ( _gamepadScanCountdown == 0 )
        {
            syncGamepadDevices();
            // 화면 회전(가로 뒤집기)은 구성 변경 없이도 일어나 주기적으로 읽는다
            _displayQuarterTurns  = AndroidWindowInternal::readDisplayRotation().value_or( _displayQuarterTurns );
            _gamepadScanCountdown = AndroidWindowInternal::kGamepadScanInterval;
        }
        --_gamepadScanCountdown;
        queueDeviceGyro();
        queueGamepadGyro();
        return CallbackInputWindow::processMessages();
    }

    void AndroidWindow::waitForMessages( uint32 timeoutMilliseconds )
    {
        if ( AndroidWindowInternal::pollLooper( static_cast<int32>( timeoutMilliseconds ) ) == false )
            forceClose();
        deliverTrimMemory(); // 배경의 통지는 멈춘 동안 온다
    }

    bool AndroidWindow::attachMemoryWatcher()
    {
        const ScopedAndroidJNI jni;
        const jclass           watcherC = jni.isValid() ? jni.loadAppClass( AndroidWindowInternal::kMemoryWatcherClassName ) : nullptr;
        const JNINativeMethod  method{ "nativeTrimMemory", "(JI)V", reinterpret_cast<void*>( &AndroidWindow::onTrimMemory ) };
        const bool             bRegistered = watcherC != nullptr && jni.getEnv()->RegisterNatives( watcherC, &method, 1 ) == JNI_OK && jni.takeException() == false;
        const jmethodID        attach      = bRegistered ? jni.getStaticMethod( watcherC, "attach", "(Landroid/app/Activity;J)Lcom/swengine/engine/SWMemoryWatcher;" ) : nullptr;
        const jobject          watcher     = attach != nullptr ? jni.callStaticObject( watcherC, attach, jni.getActivity(), reinterpret_cast<jlong>( this ) ) : nullptr;
        if ( watcher != nullptr )
            _memoryWatcher = jni.getEnv()->NewGlobalRef( watcher );
        if ( _memoryWatcher == nullptr )
        {
            SW_LOG_ERROR_ID( "AndroidWindow.MemoryWatcherFailed", "Android: %# 를 붙이지 못했다 - APK 의 classes.dex 와 logcat 의 Java 예외를 본다", AndroidWindowInternal::kMemoryWatcherClassName );
            return false;
        }
        return true;
    }

    void AndroidWindow::detachMemoryWatcher()
    {
        if ( _memoryWatcher == nullptr )
            return;
        const ScopedAndroidJNI jni;
        if ( jni.isValid() )
        {
            // Java 가 잠금 안에서 끊는다 — 돌아오면 UI 스레드가 네이티브 메서드를 더 부르지 않는다.
            (void)jni.callVoid( _memoryWatcher, jni.getMethod( jni.getObjectClass( _memoryWatcher ), "detach", "()V" ) );
            jni.getEnv()->DeleteGlobalRef( _memoryWatcher );
        }
        _memoryWatcher = nullptr;
    }

    void JNICALL AndroidWindow::onTrimMemory( JNIEnv*, jclass, jlong windowHandle, jint level )
    {
        AndroidWindow* const pWindow = reinterpret_cast<AndroidWindow*>( windowHandle ); // `detachMemoryWatcher` 가 돌아오기 전까지 산다
        pWindow->_pendingTrimMemory.fetch_or( AndroidTrimMemory::isCritical( static_cast<int32>( level ) ) ? AndroidWindowInternal::kPendingMemoryCritical : AndroidWindowInternal::kPendingMemoryLow );
        ALooper_wake( AndroidWindowInternal::s_pApp->looper ); // 스레드 안전 — https://developer.android.com/ndk/reference/group/looper#alooper_wake
    }

    void AndroidWindow::deliverTrimMemory()
    {
        const uint32 pending = _pendingTrimMemory.exchange( 0 );
        if ( pending == 0 )
            return;
        const bool bCritical = ( pending & AndroidWindowInternal::kPendingMemoryCritical ) != 0;
        notifyLifecycleEvent( bCritical ? WindowLifecycleEvent::MemoryCritical : WindowLifecycleEvent::MemoryLow );
    }

    optional<uint32> AndroidWindow::findOrAssignGamepadSlot( int32 deviceId )
    {
        optional<uint32> emptySlot;
        for ( uint32 slot = 0; slot < kMaxGamepadSlot; ++slot )
        {
            if ( _arrGamepadDeviceID[slot] == deviceId )
                return slot;
            if ( emptySlot.has_value() == false && _arrGamepadDeviceID[slot] == AndroidWindowInternal::kEmptyGamepadSlot )
                emptySlot = slot;
        }
        if ( emptySlot.has_value() == false )
        {
            SW_LOG_WARNING_ID( "AndroidWindow.GamepadSlotsFull", "Android: gamepad device %# has no free slot (%# slots) - its input is ignored", deviceId, kMaxGamepadSlot );
            return nullopt;
        }
        _arrGamepadDeviceID[*emptySlot] = deviceId;
        PlatformInputEvent connected{};
        connected._type         = PlatformInputType::GamepadConnected;
        connected._pointerIndex = static_cast<uint16>( *emptySlot );
        queueInput( connected );
        syncPadGyro( *emptySlot );
        return emptySlot;
    }

    void AndroidWindow::syncGamepadDevices()
    {
        vector<int32> listPresentID;
        if ( AndroidWindowInternal::readGamepadDeviceIDs( listPresentID ) == false )
            return; // 못 읽은 차례는 칸을 건드리지 않는다 — 없다고 보고 끊으면 붙은 패드가 끊긴다
        for ( uint32 slot = 0; slot < kMaxGamepadSlot; ++slot )
        {
            const int32 deviceId = _arrGamepadDeviceID[slot];
            if ( deviceId == AndroidWindowInternal::kEmptyGamepadSlot || VectorUtil::contains( listPresentID, deviceId ) )
                continue;
            _arrGamepadDeviceID[slot] = AndroidWindowInternal::kEmptyGamepadSlot;
            syncPadGyro( slot ); // 끊김보다 먼저 0 을 싣는다
            PlatformInputEvent disconnected{};
            disconnected._type         = PlatformInputType::GamepadDisconnected;
            disconnected._pointerIndex = static_cast<uint16>( slot );
            queueInput( disconnected );
        }
        for ( const int32 deviceId : listPresentID )
        {
            (void)findOrAssignGamepadSlot( deviceId ); // 입력 전에 붙은 패드도 칸을 받는다(연결 알림)
        }
    }

    bool AndroidWindow::queueGamepadKey( AInputEvent* pEvent )
    {
        if ( AndroidWindowInternal::isGamepadSource( AInputEvent_getSource( pEvent ) ) == false )
            return false;
        const optional<uint32> slot = findOrAssignGamepadSlot( AInputEvent_getDeviceId( pEvent ) );
        if ( slot.has_value() == false || AKeyEvent_getRepeatCount( pEvent ) > 0 )
            return true; // 되풀이 키는 버튼 상태를 바꾸지 않는다
        PlatformInputEvent input{};
        input._type         = AKeyEvent_getAction( pEvent ) == AKEY_EVENT_ACTION_UP ? PlatformInputType::GamepadKeyUp : PlatformInputType::GamepadKeyDown;
        input._pointerIndex = static_cast<uint16>( *slot );
        input._keyCode      = AKeyEvent_getKeyCode( pEvent );
        queueInput( input );
        return true;
    }

    bool AndroidWindow::queueGamepadMotion( AInputEvent* pEvent )
    {
        if ( ( AInputEvent_getSource( pEvent ) & AINPUT_SOURCE_JOYSTICK ) != AINPUT_SOURCE_JOYSTICK )
            return false;
        const optional<uint32> foundSlot = findOrAssignGamepadSlot( AInputEvent_getDeviceId( pEvent ) );
        if ( foundSlot.has_value() == false )
            return true;
        const uint32 slot      = *foundSlot;
        const auto   queueAxis = [this, slot]( int32 axis, float32 value )
        {
            PlatformInputEvent input{};
            input._type         = PlatformInputType::GamepadAxis;
            input._pointerIndex = static_cast<uint16>( slot );
            input._keyCode      = axis;
            input._wheel        = value;
            queueInput( input );
        };
        const auto readAxis = [pEvent]( int32 axis )
        { return AMotionEvent_getAxisValue( pEvent, axis, 0 ); };
        queueAxis( AMOTION_EVENT_AXIS_X, readAxis( AMOTION_EVENT_AXIS_X ) );
        queueAxis( AMOTION_EVENT_AXIS_Y, readAxis( AMOTION_EVENT_AXIS_Y ) );
        queueAxis( AMOTION_EVENT_AXIS_Z, readAxis( AMOTION_EVENT_AXIS_Z ) );
        queueAxis( AMOTION_EVENT_AXIS_RZ, readAxis( AMOTION_EVENT_AXIS_RZ ) );
        // 방아쇠를 LTRIGGER/RTRIGGER 로 주는 패드와 BRAKE/GAS 로 주는 패드가 있다(위 문서) — 같은 뜻이라 큰 쪽 하나를 방아쇠 축으로 보낸다.
        queueAxis( AMOTION_EVENT_AXIS_LTRIGGER, MathUtil::max( readAxis( AMOTION_EVENT_AXIS_LTRIGGER ), readAxis( AMOTION_EVENT_AXIS_BRAKE ) ) );
        queueAxis( AMOTION_EVENT_AXIS_RTRIGGER, MathUtil::max( readAxis( AMOTION_EVENT_AXIS_RTRIGGER ), readAxis( AMOTION_EVENT_AXIS_GAS ) ) );
        queueAxis( AMOTION_EVENT_AXIS_HAT_X, readAxis( AMOTION_EVENT_AXIS_HAT_X ) );
        queueAxis( AMOTION_EVENT_AXIS_HAT_Y, readAxis( AMOTION_EVENT_AXIS_HAT_Y ) );
        return true;
    }

    void AndroidWindow::applyTextInputWanted( bool bWanted )
    {
        if ( _pInputView != nullptr )
            _pInputView->setSoftInputVisible( bWanted ); // 창이 서기 전의 요청은 initializeWindow 가 다시 낸다
    }

    void AndroidWindow::applyMotionSensorWanted( bool bWanted )
    {
        _gyroSensor.setEnabled( bWanted && hasFocus() ); // 안 보는 동안에는 센서를 끈다(전력)
        for ( uint32 slot = 0; slot < kMaxGamepadSlot; ++slot )
        {
            syncPadGyro( slot );
        }
    }

    void AndroidWindow::pollInputView()
    {
        if ( _pInputView == nullptr )
            return;
        vector<AndroidTextAction> listAction;
        _pInputView->takePendingActions( listAction );
        queueTextActions( listAction );
    }

    void AndroidWindow::onInputViewReady( android_app* pApp, android_poll_source* /*pSource*/ )
    {
        AndroidWindow* const pWindow = static_cast<AndroidWindow*>( pApp->userData );
        if ( pWindow != nullptr )
            pWindow->pollInputView();
    }

    void AndroidWindow::queueKeyText( AInputEvent* pEvent )
    {
        if ( isTextInputWanted() == false || AKeyEvent_getAction( pEvent ) != AKEY_EVENT_ACTION_DOWN )
            return; // 글을 받는 쪽이 없으면 키마다 JNI 를 돌지 않는다
        const uint32 codepoint = AndroidWindowInternal::readKeyUnicode( pEvent );
        if ( WindowTextInputEvent::isControlCodePoint( codepoint ) )
            return;
        string text;
        StringUtil::appendUTF8( text, codepoint );
        queueTextInput( WindowTextInputType::Commit, text );
    }

    void* AndroidWindow::getNativeHandle() const
    {
        android_app* const pApp = AndroidWindowInternal::s_pApp;
        return pApp != nullptr ? pApp->window : nullptr;
    }

    void AndroidWindow::syncSurfaceMetrics()
    {
        android_app* const pApp = AndroidWindowInternal::s_pApp;
        if ( pApp == nullptr || pApp->window == nullptr )
            return;
        const int32   width   = ANativeWindow_getWidth( pApp->window );
        const int32   height  = ANativeWindow_getHeight( pApp->window );
        const int32   density = pApp->config != nullptr ? AConfiguration_getDensity( pApp->config ) : ACONFIGURATION_DENSITY_MEDIUM;
        const float32 scale   = static_cast<float32>( density > 0 ? density : ACONFIGURATION_DENSITY_MEDIUM ) / static_cast<float32>( ACONFIGURATION_DENSITY_MEDIUM ); // dp 기준 160
        applyPlatformResize( static_cast<uint32>( MathUtil::max( width, 0 ) ), static_cast<uint32>( MathUtil::max( height, 0 ) ), scale, readSafeInsets() );
    }

    float4 AndroidWindow::readSafeInsets() const
    {
        // activity.getWindow().getDecorView().getRootWindowInsets() — 상태 바 · 내비게이션 바 · 노치가 든 시스템 창 여백(API 23+, getSystemWindowInset* 는 30 부터 낡았지만 남아 있다, 기억).
        // 메서드가 없는 옛 판이면 호출이 빈 값이고 여백 0 으로 그린다(그리기는 이어 간다).
        const ScopedAndroidJNI jni;
        const jobject          activity  = jni.getActivity();
        const jobject          window    = jni.callObject( activity, jni.getMethod( jni.getObjectClass( activity ), "getWindow", "()Landroid/view/Window;" ) );
        const jobject          decorView = jni.callObject( window, jni.getMethod( jni.getObjectClass( window ), "getDecorView", "()Landroid/view/View;" ) );
        const jobject          rootInset = jni.callObject( decorView, jni.getMethod( jni.getObjectClass( decorView ), "getRootWindowInsets", "()Landroid/view/WindowInsets;" ) );
        const jclass           insetC    = jni.getObjectClass( rootInset );
        const auto             read      = [&]( const utf8* pMethod )
        { return static_cast<float32>( jni.callInt( rootInset, jni.getMethod( insetC, pMethod, "()I" ) ).value_or( 0 ) ); };
        return float4{ read( "getSystemWindowInsetLeft" ), read( "getSystemWindowInsetTop" ), read( "getSystemWindowInsetRight" ), read( "getSystemWindowInsetBottom" ) };
    }

    void AndroidWindow::onAppCommand( android_app* pApp, int32 command )
    {
        AndroidWindow* const pWindow = static_cast<AndroidWindow*>( pApp->userData );
        if ( pWindow == nullptr )
            return;
        switch ( command )
        {
            case APP_CMD_TERM_WINDOW:
            {
                // 이 콜백이 돌아오면 ANativeWindow 가 사라진다 — 수명 구독자(렌더러)가 스왑체인 · 표면을 지금 놓는다.
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::SurfaceLost );
                break;
            }
            case APP_CMD_INIT_WINDOW:
            {
                pWindow->syncSurfaceMetrics();
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::SurfaceRestored );
                break;
            }
            case APP_CMD_WINDOW_RESIZED:
            case APP_CMD_CONFIG_CHANGED:
            case APP_CMD_CONTENT_RECT_CHANGED:
            {
                pWindow->syncSurfaceMetrics(); // 회전 · 분할 화면 · 접힘
                break;
            }
            case APP_CMD_PAUSE:
            {
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::AppSuspended );
                break;
            }
            case APP_CMD_RESUME:
            {
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::AppResumed );
                break;
            }
            case APP_CMD_LOW_MEMORY:
            {
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::MemoryCritical ); // `onLowMemory` — API 33 까지만 온다
                break;
            }
            case APP_CMD_GAINED_FOCUS:
            case APP_CMD_LOST_FOCUS:
            {
                pWindow->applyPlatformFocus( command == APP_CMD_GAINED_FOCUS );
                pWindow->applyMotionSensorWanted( pWindow->isMotionSensorWanted() ); // 포커스를 따라 켜고 끈다
                break;
            }
            case APP_CMD_DESTROY:
            {
                pWindow->forceClose();
                break;
            }
            default:
            {
                break; // 저장 상태 · 시작 · 멈춤은 엔진이 받지 않는다
            }
        }
    }

    int32 AndroidWindow::onInputEvent( android_app* pApp, AInputEvent* pEvent )
    {
        AndroidWindow* const pWindow = static_cast<AndroidWindow*>( pApp->userData );
        if ( pWindow == nullptr )
            return 0;
        if ( AInputEvent_getType( pEvent ) == AINPUT_EVENT_TYPE_KEY )
        {
            if ( pWindow->queueGamepadKey( pEvent ) )
                return 1; // 패드 장치의 키(얼굴 버튼 · D패드)는 패드 칸으로 간다 — 키보드 화살표로 섞이지 않는다
            const int32        action = AKeyEvent_getAction( pEvent );
            PlatformInputEvent input{};
            input._type    = action == AKEY_EVENT_ACTION_UP ? PlatformInputType::KeyUp : PlatformInputType::KeyDown;
            input._keyCode = AKeyEvent_getKeyCode( pEvent );
            // 엔진 키로 옮겨지는 키만 소비한다(뒤로 가기는 Escape — 시스템이 액티비티를 닫지 않게). 볼륨 · 음소거 · 카메라처럼 엔진 키가 없는 키는 0 을 돌려
            // 시스템이 처리한다(모든 키를 소비하면 볼륨 버튼이 먹통이 된다). 답은 입력의 키 표 하나다.
            const bool bEngineKey = InputKeyTable::mapAndroidKeyCode( input._keyCode ) != Key::Unknown;
            if ( bEngineKey )
                pWindow->queueInput( input );
            // 화면 키보드의 글자도 키 이벤트로 온다 — 키 뒤에 글을 모아 데스크톱(WM_KEYDOWN 뒤 WM_CHAR)과 같은 차례다. 엔진 키가 없는 글쇠(기호)도 글은 낸다.
            pWindow->queueKeyText( pEvent );
            return bEngineKey ? 1 : 0;
        }
        if ( AInputEvent_getType( pEvent ) != AINPUT_EVENT_TYPE_MOTION )
            return 0;
        if ( pWindow->queueGamepadMotion( pEvent ) )
            return 1;
        const int32  action      = AMotionEvent_getAction( pEvent );
        const int32  maskAction  = action & AMOTION_EVENT_ACTION_MASK;
        const size_t actionIndex = static_cast<size_t>( ( action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK ) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT );
        const size_t count       = AMotionEvent_getPointerCount( pEvent );
        for ( size_t pointer = 0; pointer < count; ++pointer )
        {
            const bool        bActionPointer = pointer == actionIndex;
            PlatformInputType type           = PlatformInputType::TouchMove;
            const bool        bPointerDown   = maskAction == AMOTION_EVENT_ACTION_POINTER_DOWN && bActionPointer;
            const bool        bPointerUp     = maskAction == AMOTION_EVENT_ACTION_POINTER_UP && bActionPointer;
            const bool        bAllUp         = maskAction == AMOTION_EVENT_ACTION_UP || maskAction == AMOTION_EVENT_ACTION_CANCEL;
            if ( maskAction == AMOTION_EVENT_ACTION_DOWN || bPointerDown )
                type = PlatformInputType::TouchDown;
            else if ( bAllUp || bPointerUp )
                type = PlatformInputType::TouchUp;
            else if ( maskAction != AMOTION_EVENT_ACTION_MOVE )
                continue;                                                                                                                    // 다른 손가락의 누름 · 뗌 이벤트에서 그 손가락은 움직이지 않았다
            const optional<uint16> slot = pWindow->mapTouchSlot( static_cast<int64>( AMotionEvent_getPointerId( pEvent, pointer ) ), type ); // id 는 0 ~ 31 이다 — 빈 칸에 묶는다
            if ( slot.has_value() == false )
                continue;
            PlatformInputEvent input{};
            input._type         = type;
            input._pointerIndex = *slot;
            input._x            = static_cast<int32>( AMotionEvent_getX( pEvent, pointer ) );
            input._y            = static_cast<int32>( AMotionEvent_getY( pEvent, pointer ) );
            pWindow->queueInput( input );
        }
        return 1;
    }

    AndroidWindow::GyroSensor::GyroSensor()
        : _pManager{ nullptr }
        , _pSensor{ nullptr }
        , _pQueue{ nullptr }
        , _sum{}
        , _sampleCount{ 0 }
        , _bEnabled{ SW_FALSE }
        , _bOpened{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    AndroidWindow::GyroSensor::~GyroSensor()
    {
        setEnabled( false );
        if ( _pQueue != nullptr )
            (void)ASensorManager_destroyEventQueue( _pManager, _pQueue );
    }

    void AndroidWindow::GyroSensor::open()
    {
        _bOpened                 = SW_TRUE;
        const string packageName = AndroidWindowInternal::readPackageName();
        if ( packageName.empty() )
        {
            SW_LOG_ERROR_ID( "AndroidGyroSensor.NoPackageName", "Android: the package name could not be read - the device gyro is not opened" );
            return;
        }
        _pManager = ASensorManager_getInstanceForPackage( packageName.c_str() );
        _pSensor  = _pManager != nullptr ? ASensorManager_getDefaultSensor( _pManager, ASENSOR_TYPE_GYROSCOPE ) : nullptr;
        if ( _pSensor == nullptr )
        {
            SW_LOG_WARNING_ID( "AndroidGyroSensor.NoGyroscope", "Android: this device has no gyroscope - gyro aim uses the gamepad only" );
            return;
        }
        // 콜백을 건 큐는 ident 를 내지 않고 ALooper 가 콜백을 부른다(창의 `pollLooper` 가 `ALOOPER_POLL_CALLBACK` 을 넘긴다).
        _pQueue = ASensorManager_createEventQueue( _pManager, ALooper_forThread(), ALOOPER_POLL_CALLBACK, &GyroSensor::onSensorEvent, this );
        if ( _pQueue == nullptr )
            SW_LOG_ERROR_ID( "AndroidGyroSensor.NoEventQueue", "Android: the sensor event queue could not be created - the device gyro stays off" );
    }

    void AndroidWindow::GyroSensor::setEnabled( bool bEnabled )
    {
        if ( bEnabled == ( _bEnabled != SW_FALSE ) )
            return;
        if ( bEnabled && _bOpened == SW_FALSE )
            open();
        if ( _pQueue == nullptr )
            return;
        if ( bEnabled )
        {
            if ( ASensorEventQueue_enableSensor( _pQueue, _pSensor ) < 0 )
            {
                SW_LOG_ERROR_ID( "AndroidGyroSensor.EnableFailed", "Android: the gyroscope could not be enabled" );
                return;
            }
            (void)ASensorEventQueue_setEventRate( _pQueue, _pSensor, AndroidWindowInternal::kGyroSamplingPeriodMicroseconds );
        }
        else
        {
            (void)ASensorEventQueue_disableSensor( _pQueue, _pSensor );
            _sum         = float3{};
            _sampleCount = 0;
        }
        _bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
    }

    bool AndroidWindow::GyroSensor::takeAverage( float3& outRate )
    {
        if ( _sampleCount == 0 )
            return false;
        const float32 scale = 1.0f / static_cast<float32>( _sampleCount );
        outRate             = float3{ _sum._x * scale, _sum._y * scale, _sum._z * scale };
        _sum                = float3{};
        _sampleCount        = 0;
        return true;
    }

    void AndroidWindow::GyroSensor::takeEvents()
    {
        ASensorEvent arrEvent[AndroidWindowInternal::kGyroEventBatch];
        for ( ;; )
        {
            const ssize_t count = ASensorEventQueue_getEvents( _pQueue, arrEvent, AndroidWindowInternal::kGyroEventBatch );
            if ( count <= 0 )
                break;
            if ( _bEnabled == SW_FALSE )
                continue; // 끈 뒤에 남은 표본은 버린다(포커스를 잃어 비운 각속도가 되살아나지 않게)
            for ( ssize_t index = 0; index < count; ++index )
            {
                _sum = float3{ _sum._x + arrEvent[index].data[0], _sum._y + arrEvent[index].data[1], _sum._z + arrEvent[index].data[2] };
                ++_sampleCount;
            }
        }
    }

    int AndroidWindow::GyroSensor::onSensorEvent( int /*fileDescriptor*/, int /*events*/, void* pData )
    {
        static_cast<GyroSensor*>( pData )->takeEvents();
        return 1; // 콜백을 계속 받는다
    }

    AndroidWindow::PadGyro::PadGyro()
        : _sensor{ nullptr }
        , _readMethod{ nullptr }
        , _vendorID{ 0 }
    {
    }

    AndroidWindow::PadGyro::~PadGyro()
    {
        (void)close();
    }

    void AndroidWindow::PadGyro::open( int32 deviceId )
    {
        if ( isOpen() )
            return;
        const ScopedAndroidJNI jni;
        const jclass           sensorC = jni.loadAppClass( AndroidWindowInternal::kPadSensorClassName );
        const jobject          sensor  = jni.callStaticObject( sensorC, jni.getStaticMethod( sensorC, "open", "(I)Lcom/swengine/engine/SWPadSensor;" ), static_cast<jint>( deviceId ) );
        if ( sensor == nullptr )
            return; // 자이로 없는 패드 · API 31 아래. Java 예외와 클래스 누락은 범위가 logcat 에 남긴다
        _vendorID   = static_cast<uint16>( jni.callInt( sensor, jni.getMethod( sensorC, "getVendorId", "()I" ) ).value_or( 0 ) );
        _readMethod = jni.getMethod( sensorC, "read", "()[F" );
        _sensor     = jni.getEnv()->NewGlobalRef( sensor );
    }

    bool AndroidWindow::PadGyro::close()
    {
        if ( _sensor == nullptr )
            return false;
        const ScopedAndroidJNI jni;
        if ( jni.isValid() )
        {
            (void)jni.callVoid( _sensor, jni.getMethod( jni.getObjectClass( _sensor ), "close", "()V" ) );
            jni.getEnv()->DeleteGlobalRef( _sensor );
        }
        _sensor = nullptr;
        return true;
    }

    bool AndroidWindow::PadGyro::read( float3& outRate ) const
    {
        if ( _sensor == nullptr )
            return false;
        const ScopedAndroidJNI jni;
        const jfloatArray      arrValue = static_cast<jfloatArray>( jni.callObject( _sensor, _readMethod ) );
        if ( arrValue == nullptr )
            return false;
        jfloat arrRate[AndroidWindowInternal::kPadGyroAxisCount]{};
        jni.getEnv()->GetFloatArrayRegion( arrValue, 0, AndroidWindowInternal::kPadGyroAxisCount, arrRate );
        if ( jni.takeException() )
            return false;
        outRate = float3{ arrRate[0], arrRate[1], arrRate[2] };
        return true;
    }
} // namespace sw
