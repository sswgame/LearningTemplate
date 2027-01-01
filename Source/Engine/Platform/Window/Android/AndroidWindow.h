/**
 * @file AndroidWindow.h
 * @brief Android NativeActivity 의 창입니다. 표면은 `ANativeWindow` 이고(`NativeSurfaceType::AndroidWindow`), 입력 · 표면 · 수명은 `android_app` 명령으로 옵니다.
 * @details 메시지는 `processMessages` 가 ALooper 를 비우며 받는다(`android_native_app_glue` — NDK 소스). 표면이 사라지는 `APP_CMD_TERM_WINDOW` 는 돌아오기 전에
 *          스왑체인을 놓아야 하므로 수명 통보(`SurfaceLost`)를 그 자리에서 낸다. 회전 · 크기 변경은 `APP_CMD_WINDOW_RESIZED` · `CONFIG_CHANGED` 가 다시 읽는다.
 *          안전 여백(노치 · 시스템 바)은 NDK 에 API 가 없어 JNI 로 `View.getRootWindowInsets()` 를 읽는다.
 *          패드: 패드 · 조이스틱 입력 장치의 키 · 축 이벤트를 패드 칸(장치 번호마다 하나)으로 실어 보낸다. 연결 · 끊김은 NDK 에 알림이 없어(자바의
 *          `InputSubsystem.InputDeviceListener` 뿐) 주기적으로 `InputDevice.getDeviceIds()` 를 JNI 로 읽어 칸과 대조한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Window/AndroidInputConnectionState.h"
#include "Engine/Platform/Window/CallbackInputWindow.h"

#if defined( SW_PLATFORM_ANDROID )

    #include <android_native_app_glue.h>
    #include <jni.h>

struct ASensor;
struct ASensorEventQueue;
struct ASensorManager;

namespace sw
{
    /** @class AndroidWindow @brief 액티비티 하나의 창입니다(주 창). */
    class SW_API AndroidWindow final : public CallbackInputWindow
    {
    public:
        /**
         * @class InputView @brief Java 입력 뷰 하나와 그 파이프입니다. 창(`AndroidWindow`)이 갖는다.
         * @details 감사 P-4. 호출은 Java UI 스레드에서 JNI 로 오고(뷰의 잠금 안 — 하나씩), 옮기는 규칙은 `AndroidInputConnectionState` 다.
         *          나온 동작은 잠금 안 목록에 모으고 파이프에 한 바이트를 써서 게임 스레드의 ALooper 를 깨운다 — 창은 그 ALooper 를 비울 때 목록을 받아
         *          `CallbackInputWindow::queueTextInput` · 키 입력으로 낸다(창 스레드 계약 그대로). 언리얼 GameActivity 의 가상 키보드 입력 뷰 · Godot `GodotEditText` 자리다.
         *          Java 클래스는 앱의 dex 에 있어 액티비티의 클래스 로더로 찾는다(붙인 네이티브 스레드의 `FindClass` 는 시스템 로더라 찾지 못한다).
         */
        class InputView final
        {
        public:
            /** @brief Java 클래스의 이름(점 구분 — `ClassLoader.loadClass`)입니다. 소스는 `Window/Android/Java/com/swengine/engine/SWInputView.java`. */
            static constexpr const utf8* kJavaClassName = "com.swengine.engine.SWInputView";

            InputView();
            /** @brief 붙어 있으면 뗀다(`detach`). */
            ~InputView();
            InputView( const InputView& )            = delete;
            InputView& operator=( const InputView& ) = delete;

            /**
             * @brief 파이프를 게임 스레드 ALooper(`pApp->looper`)에 걸고, Java 클래스를 찾아 네이티브 메서드를 잇고, 뷰를 내용 뷰 위에 붙입니다.
             * @param onReady 파이프가 깨면 ALooper 를 비우는 쪽이 부를 함수(`android_poll_source::process`)입니다 — 그 안에서 `takePendingActions` 를 부른다.
             * @return 하나라도 못 하면 오류 로그와 false 입니다(APK 에 dex 가 없으면 클래스를 못 찾는다 — Android 패키징의 dex 단계).
             */
            [[nodiscard]] bool attach( android_app* pApp, void ( *onReady )( android_app*, android_poll_source* ) );
            /** @brief Java 뷰를 떼고(돌아온 뒤 JNI 가 이 객체를 부르지 않는다) 파이프를 닫습니다. 여러 번 불러도 됩니다. */
            void detach();
            /** @brief 화면 키보드를 올리거나 내립니다(Java 뷰가 UI 스레드에서 포커스 + `InputMethodManager.showSoftInput`). 어느 스레드에서 불러도 된다. */
            void setSoftInputVisible( bool bVisible );
            /** @brief 게임 스레드: 파이프를 비우고 모인 동작을 @p outListAction 뒤에 옮깁니다. */
            void takePendingActions( vector<AndroidTextAction>& outListAction );

            /** @name JNI 가 부르는 자리(Java UI 스레드, 뷰의 잠금 안 — 한 번에 하나) */
            ///@{
            void onSetComposingText( string_view text );
            void onFinishComposingText();
            void onCommitText( string_view text );
            void onDeleteSurroundingText( uint32 beforeLength, uint32 afterLength );
            void onCancelComposition();
            ///@}

        private:
            /** @brief 옮긴 동작을 목록에 더하고 게임 스레드를 깨웁니다. */
            void publish( vector<AndroidTextAction>& listAction );

        private:
            android_app*                       _pApp;
            jobject                            _view; ///< Java `SWInputView` 의 전역 참조(없으면 nullptr)
            int32                              _readFd;
            int32                              _writeFd;
            android_poll_source                _pollSource;
            AndroidInputConnectionState        _state; ///< JNI 쪽(UI 스레드)만 만진다
            LockedSwapQueue<AndroidTextAction> _pendingAction;
        };

        AndroidWindow();
        ~AndroidWindow() override;

        /** @brief `android_main` 이 받은 앱을 적습니다. 창보다 먼저 부른다(Host/App/Android/AndroidMain.cpp). */
        static void setApplication( android_app* pApp );
        /** @brief 적힌 앱입니다. 없으면 nullptr 입니다. */
        static android_app* getApplication();
        /**
         * @brief 표면이 생길 때까지 메시지를 돕니다(액티비티가 막 떴을 때 — RHI 를 세우기 전에 창이 있어야 한다). 끝내라고 하면 false 입니다.
         * @details 앱 명령을 잠깐 받아 `APP_CMD_INIT_WINDOW` 를 기다린다 — 창 객체가 서기 전이라 이 정적 함수가 따로 돈다.
         */
        [[nodiscard]] static bool waitForInitialSurface();
        /**
         * @brief 액티비티를 연 인텐트의 명령줄(문자열 추가값 `kIntentArgumentsExtra`)입니다. 없으면 빈 글입니다(오류가 아니다 — 명령줄 없이 연 것이다).
         * @details `adb shell am start -n <패키지>/android.app.NativeActivity --es args "-scenario=dev/game/automation/rendering/no_idle_wait.scenario.xml"` — 데스크톱 명령줄과 같은 글이고
         *          `AndroidMain` 이 따옴표 규칙으로 나눈다(`StringUtil::splitQuotedTokens`). 언리얼 Android 도 인텐트 추가값으로 명령줄을 받는다(기억).
         */
        [[nodiscard]] static string readIntentArguments();
        /** @brief 인텐트 추가값의 이름입니다. */
        static constexpr const utf8* kIntentArgumentsExtra = "args";

        [[nodiscard]] bool initializeWindow( const utf8* pTitle, uint32 width, uint32 height ) override;
        void               destroy() override;
        bool               processMessages() override;
        /**
         * @brief 앱 명령 · 입력이 오거나 @p timeoutMilliseconds 가 지날 때까지 ALooper 에서 기다립니다(`ALooper_pollOnce`). 받은 입력은 모아 두고 다음 `processMessages` 가 넘긴다.
         * @details 콜백 창의 기본(바로 돌아옴)을 쓰면 멈춘 앱(표면 없음 · onPause)이 잠과 깨기를 되풀이하며 명령을 늦게 받는다. 여기서는 명령이 오면 곧 깬다.
         */
        void              waitForMessages( uint32 timeoutMilliseconds ) override;
        NativeSurfaceType getSurfaceType() const override { return NativeSurfaceType::AndroidWindow; }
        /** @brief 묶지 않는다 — 손가락 입력에는 묶을 포인터가 없다(마우스 캡처 `View.requestPointerCapture` 는 아직 잇지 않았다). 풀기는 늘 된다. */
        [[nodiscard]] bool supportsPointerLock() const override { return false; }
        [[nodiscard]] bool setPointerLock( WindowPointerLock lock ) override { return lock == WindowPointerLock::Released; }
        /** @brief 커서가 없다 — 손가락 입력이다(마우스 커서 아이콘 `PointerIcon` 은 아직 잇지 않았다). */
        [[nodiscard]] bool supportsCursorShape() const override { return false; }
        [[nodiscard]] bool setCursorShape( CursorShape /*shape*/ ) override
        {
            return false;
        }
        [[nodiscard]] bool setCursorVisible( bool /*bVisible*/ ) override
        {
            return false;
        }

        /** @brief 받지 않는다 — Android 의 끌어 놓기(`View.OnDragListener`)는 다중 창 모드의 다른 앱에서 오고, 콘텐츠 임포트를 쓰는 에디터가 이 플랫폼에 없다. */
        [[nodiscard]] WindowFileDropSupport getFileDropSupport() const override { return WindowFileDropSupport::None; }

    protected:
        void* getNativeHandle() const override;
        /**
         * @brief 화면 키보드를 올리거나 내립니다 — 입력 뷰(`InputView` · Java `SWInputView`)가 포커스를 받고 `InputMethodManager.showSoftInput` 한다.
         * @details 입력기의 조합 · 확정은 그 뷰의 `InputConnection` 으로 와서 `pollInputView` 가 글로 낸다(감사 P-4). 하드웨어 키보드의 글자는 여전히 키의 유니코드(`queueKeyText`)다.
         */
        void applyTextInputWanted( bool bWanted ) override;
        /** @brief 받지 않는다 — NativeActivity 에는 글 커서 자리를 입력기에 알리는 API 가 없다(GameTextInput 의 `setImeInsets` 자리). */
        void applyTextInputArea( const WindowTextInputArea& /*area*/ ) override {}
        /** @brief 원하고 포커스가 있을 때만 기기 · 패드 자이로 센서를 켭니다. */
        void applyMotionSensorWanted( bool bWanted ) override;

    private:
        /**
         * @class GyroSensor @brief 기본 자이로 하나와 그 이벤트 큐입니다.
         * @details 표본은 창 스레드의 ALooper 콜백이 모으고(`ALOOPER_POLL_CALLBACK`), 창이 메시지 처리마다 평균을 가져간다. 축은 기기의 기본 방향에 고정돼 있어
         *          화면 회전은 받는 입력 층이 맞춘다(`PlatformGamepadLayout::toScreenGyro`). 요청 간격은 60 Hz 라 API 31 의 200 Hz 권한 제한 아래다.
         *          출처: https://developer.android.com/ndk/reference/group/sensor ,
         *          https://developer.android.com/develop/sensors-and-location/sensors/sensors_overview#sensors-coords
         */
        class GyroSensor
        {
        public:
            GyroSensor();
            ~GyroSensor();
            GyroSensor( const GyroSensor& )            = delete;
            GyroSensor& operator=( const GyroSensor& ) = delete;

            /** @brief 켜거나 끕니다. 처음 켤 때 센서를 엽니다. 자이로가 없는 기기는 켜지지 않는다. */
            void setEnabled( bool bEnabled );
            /** @brief 지난번 이후 표본의 평균(rad/s, 센서 좌표)을 @p outRate 에 담습니다. 표본이 없으면 false 입니다. */
            [[nodiscard]] bool takeAverage( float3& outRate );

        private:
            void       open();
            void       takeEvents();
            static int onSensorEvent( int fileDescriptor, int events, void* pData );

        private:
            ASensorManager*    _pManager;
            const ASensor*     _pSensor;
            ASensorEventQueue* _pQueue;
            float3             _sum;
            uint32             _sampleCount;
            uint8              _bEnabled : 1;
            uint8              _bOpened  : 1; ///< 열기를 한 번 해 봤다(없는 센서를 다시 찾지 않는다)
            uint8              _reserved : 6;
        };

        /**
         * @class PadGyro @brief 입력 장치 하나의 자이로 구독입니다.
         * @details 기기 본체 센서(`GyroSensor`)와 달리 입력 장치의 센서는 `InputDevice.getSensorManager()`(API 31) 에만 있고 NDK 에는 없다.
         *          축은 커널 모션 노드 그대로다: AOSP 키 배치가 `sensor 0x03..0x05 GYROSCOPE X..Z`(ABS_RX..RZ)로 적고 `SensorInputMapper` 는 축을 바꾸지 않는다.
         *          https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/data/keyboards/Vendor_054c_Product_09cc.kl (Switch 는 Vendor_057e_Product_2009.kl)
         *          https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/services/inputflinger/reader/mapper/SensorInputMapper.cpp
         */
        class PadGyro
        {
        public:
            PadGyro();
            ~PadGyro();
            PadGyro( const PadGyro& )            = delete;
            PadGyro& operator=( const PadGyro& ) = delete;

            /** @brief 입력 장치 @p deviceId 의 자이로를 켭니다. 자이로가 없거나 API 31 아래면 닫힌 채입니다(오류가 아니다). */
            void open( int32 deviceId );
            /** @brief 구독을 풉니다. 열려 있었으면 true 입니다. */
            bool close();
            bool isOpen() const { return _sensor != nullptr; }
            /** @brief 패드의 USB vendor id 입니다(커널 축 순서를 정한다). */
            uint16 getVendorID() const { return _vendorID; }
            /** @brief 마지막 각속도(rad/s, 커널 드라이버의 축 순서)를 @p outRate 에 담습니다. 닫혔거나 못 읽으면 false 입니다. */
            [[nodiscard]] bool read( float3& outRate ) const;

        private:
            jobject   _sensor;     ///< `SWPadSensor` 전역 참조
            jmethodID _readMethod; ///< 프레임마다 부른다
            uint16    _vendorID;
        };

        /** @brief 지금 표면 크기 · density · 안전 여백을 읽어 크기 콜백까지 맞춥니다(회전 · 크기 변경 · 표면 복귀). */
        void syncSurfaceMetrics();
        /** @brief JNI 로 창 안전 여백(왼쪽, 위, 오른쪽, 아래, 물리 픽셀)을 읽습니다. 못 읽으면 0 입니다. */
        float4 readSafeInsets() const;
        /** @brief 입력 장치 @p deviceId 의 패드 칸입니다. 처음 보는 장치면 빈 칸을 주고 연결을 알린다. 칸이 모두 찼으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findOrAssignGamepadSlot( int32 deviceId );
        /** @brief 지금 붙은 패드 장치를 JNI 로 읽어 칸과 대조합니다 — 사라진 장치는 끊김, 새 장치는 연결을 알린다(`processMessages` 가 주기적으로). */
        void syncGamepadDevices();
        /** @brief 모인 자이로 표본의 평균을 화면 회전과 함께 `DeviceGyro` 입력 하나로 싣습니다(표본이 없으면 싣지 않는다). */
        void queueDeviceGyro();
        /** @brief 자이로가 있는 패드 칸마다 마지막 각속도를 `GamepadGyro` 입력 하나로 싣습니다. */
        void queueGamepadGyro();
        /** @brief 칸 @p slot 의 패드 각속도(rad/s, 커널 축 순서)를 `GamepadGyro` 입력으로 싣습니다. */
        void queueGamepadGyroRate( uint32 slot, const float3& rate );
        /** @brief 칸의 패드 자이로를 원하는 상태(센서를 원하고 포커스가 있다)에 맞춥니다. 끄면 0 을 실어 축이 마지막 값에 남지 않게 합니다. */
        void syncPadGyro( uint32 slot );
        /** @brief 패드 장치의 키 이벤트를 칸에 실어 보냅니다. 패드 장치가 아니면 false 입니다(키보드 길로 간다). */
        [[nodiscard]] bool queueGamepadKey( AInputEvent* pEvent );
        /** @brief 패드 · 조이스틱 장치의 축 이벤트를 칸에 실어 보냅니다. 그런 장치가 아니면 false 입니다(손가락 길로 간다). */
        [[nodiscard]] bool queueGamepadMotion( AInputEvent* pEvent );
        /** @brief 글을 원하는 동안 키 누름이 낸 글자(JNI `KeyEvent.getUnicodeChar`)를 확정 글로 모읍니다. NDK 에는 키의 유니코드를 읽는 함수가 없다. */
        void queueKeyText( AInputEvent* pEvent );
        /** @brief 입력 뷰가 옮겨 둔 조합 · 확정 글과 지우기 키를 입력으로 모읍니다(게임 스레드 — 입력 뷰의 파이프가 ALooper 를 깨웠을 때). */
        void pollInputView();
        /** @brief Java `SWMemoryWatcher`(`onTrimMemory`)를 붙입니다. 못 하면 오류 로그와 false 입니다. */
        [[nodiscard]] bool attachMemoryWatcher();
        /** @brief 떼고 전역 참조를 놓습니다. 여러 번 불러도 됩니다. */
        void detachMemoryWatcher();
        /** @brief UI 스레드가 남긴 메모리 부족 단계를 게임 스레드의 수명 이벤트로 냅니다. */
        void deliverTrimMemory();
        /** @brief Java `SWMemoryWatcher.nativeTrimMemory` 입니다(UI 스레드). @p windowHandle 의 창에 비트만 남기고 게임 스레드의 ALooper 를 깨웁니다. */
        static void JNICALL onTrimMemory( JNIEnv* pEnv, jclass watcherClass, jlong windowHandle, jint level );

        static void onInputViewReady( android_app* pApp, android_poll_source* pSource );

        static void  onAppCommand( android_app* pApp, int32 command );
        static int32 onInputEvent( android_app* pApp, AInputEvent* pEvent );

    private:
        int32                 _arrGamepadDeviceID[kMaxGamepadSlot]; ///< 칸마다 붙은 입력 장치 번호(-1 이면 빈 칸)
        uint32                _gamepadScanCountdown;                ///< 다음 장치 대조까지 남은 메시지 처리 수
        unique_ptr<InputView> _pInputView;                          ///< 입력기 조합을 받는 Java 뷰의 짝(창이 선 동안)
        jobject               _memoryWatcher;                       ///< Java `SWMemoryWatcher` 의 전역 참조(없으면 nullptr)
        atomic<uint32>        _pendingTrimMemory;                   ///< UI 스레드가 쌓고 게임 스레드가 꺼낸다(`kPendingMemory*` 비트)
        GyroSensor            _gyroSensor;
        PadGyro               _arrPadGyro[kMaxGamepadSlot]; ///< 칸마다의 패드 자체 자이로(없으면 닫힌 채)
        int32                 _displayQuarterTurns;         ///< `Display.getRotation`(0 ~ 3)
    };
} // namespace sw

#endif
