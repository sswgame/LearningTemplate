/**
 * @file WindowAutomationSteps.cpp
 * @brief 자동화 시나리오의 창 단계를 구현합니다. 자기 창에 OS 창 메시지를 보내고(`PostWindowMessage`), OS 입력 큐에 마우스 이동을 넣고(`SendInput`), OS 커서 클립(`ExpectCursorClip`)을 확인하고,
 *        화면에 합성된 창 내용을 PNG 로 찍습니다(`CaptureWindow`). 전경은 단계가 아니라 시나리오 루트 속성(`requireForeground`)이고 실행기가
 *        `AutomationRunner::bringToForeground` 로 가져온다.
 * @details 사람의 마우스나 포그라운드와 무관하게 같은 창 처리기를 탄다(바깥 스크립트의 `SendInput` 은 포그라운드 창에만 간다). 포커스 메시지(`KillFocus` · `SetFocus`)는
 *          창의 `GenericWindow::sendFocusEvent` 로 보내 Windows 와 X11 에서 돈다. 나머지는 Windows 에만 구현이 있고, 구현이 없는 플랫폼(포커스도 Wayland 는 없다)에서는 같은 이름의 단계가
 *          시나리오를 건너뜀(13)으로 끝낸다. 이 기계에서 볼 수 없는 것을 초록으로 두지 않기 위해서다.
 *          등록은 이 .cpp 의 정적 등록자가 한다(Shipping 은 Engine 을 통째로 링크한다 — `sw_link_whole_archive_internal`).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/IAutomationStepContext.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Engine/Base/EnginePlatformHeaders.h"
#elif defined( SW_PLATFORM_WEB )
    #include "Foundation/Reflection/EnumNameCache.h"
// 본문은 Dev/Tools/Client/Automation/Web/AutomationDOMEvent.js(Emscripten JS 라이브러리)다. 종류는 열거자 이름 글로 넘긴다(숫자면 열거 순서를 바꿀 때 조용히 다른 이벤트가 난다).
extern "C" int swAutomationDispatchDOMEvent( const char* pType, const char* pValue, double x, double y );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
// 창 시스템 헤더를 읽지 않는다 — 구현이 없는 단계는 건너뜀이다.
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    /** @brief `PostWindowMessage` 가 보내는 창 메시지입니다. */
    ENUM()
    enum class AutomationWindowMessage : uint8
    {
        ActivateInactive,
        ActivateActive,
        KillFocus,
        SetFocus,
        Close,
        LeftButtonDownClient,
        LeftButtonUpClient,
        ReleaseCursorClip, ///< 창 메시지가 아니라 다른 프로세스가 커서 클립을 푼 것을 흉내 낸다(창에는 알림이 오지 않는다)
    };

    /** @brief `PostWindowMessage` 의 인자입니다. */
    REFLECT()
    struct AutomationWindowMessageParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AutomationWindowMessage _message{ AutomationWindowMessage::ActivateInactive };
    };

    /** @brief `SimulateAppSuspend` 의 인자입니다. */
    REFLECT()
    struct AutomationAppSuspendParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Main loop ticks the app stays suspended; the scenario does not run during them" )
        uint32 _ticks{ 0 };
    };

    /** @brief `SimulateMemoryPressure` 의 인자입니다. */
    REFLECT()
    struct AutomationMemoryPressureParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "critical", Tooltip = "true raises MemoryCritical (also lowers the texture streaming pool until the game instance ends), false raises MemoryLow" )
        bool _bCritical{ false };
    };

    /**
     * @brief `SendInput` 의 인자입니다 —OS 입력 큐에 상대 마우스 이동을 넣는다(Win32 `SendInput` + `MOUSEEVENTF_MOVE`).
     * @details 창 메시지(`PostWindowMessage`)와 달리 OS 입력 스택을 지나므로 원시 입력(WM_INPUT)도 난다 — 커서 잠금 중 시선이 원시 델타로 도는지 볼 때 쓴다.
     */
    REFLECT()
    struct AutomationSendInputParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Relative mouse motion per event along X (mickeys)" )
        int32 _dx{ 0 };
        PROPERTY( Tooltip = "Relative mouse motion per event along Y (mickeys)" )
        int32 _dy{ 0 };
        PROPERTY( Min = 1, Max = 256, Tooltip = "Events sent in one step" )
        uint32 _count{ 1 };
    };

    /** @brief `DispatchDOMEvent` 가 내는 DOM 이벤트입니다. `AutomationDOMEvent.js` 는 열거자 이름 글로 받는다. */
    ENUM()
    enum class AutomationDOMEventType : uint8
    {
        KeyDown = 0,    ///< `_value` 는 `KeyboardEvent.code`("Tab" · "Backspace")
        KeyUp,          ///< 같은 키를 뗀다
        Text,           ///< 조합 없는 확정 글(`input` · insertText)
        Composition,    ///< 조합 중 글 전체(`compositionupdate`)
        CompositionEnd, ///< 확정(`compositionend`)
        PointerMove,    ///< 캔버스 안 (`_x`, `_y`) 비율 자리
        PointerDown,
        PointerUp,
    };

    /** @brief `DispatchDOMEvent` 의 인자입니다 — 브라우저 페이지에 DOM 이벤트를 낸다(웹 창의 입력 길 전체를 지난다). 웹 밖에서는 건너뜀이다. */
    REFLECT()
    struct AutomationDOMEventParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AutomationDOMEventType _type{ AutomationDOMEventType::KeyDown };
        PROPERTY( Tooltip = "KeyboardEvent.code for keys, the text for text and composition events" )
        string _value{};
        PROPERTY( Min = 0, Max = 1, Tooltip = "Pointer position inside the canvas, 0 left to 1 right" )
        float32 _x{ 0.5f };
        PROPERTY( Min = 0, Max = 1, Tooltip = "Pointer position inside the canvas, 0 top to 1 bottom" )
        float32 _y{ 0.5f };
    };

    /** @brief `ExpectCursorClip` 의 인자입니다. */
    REFLECT()
    struct AutomationCursorClipParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "locked", Tooltip = "true expects the cursor clipped inside the client area, false expects it free on the whole screen" )
        bool _bLocked{ false };
    };

    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWindowStepField{};
        template <>
        constexpr PrivateField<&GenericWindow::_simulatedInterruptionTicks> kWindowStepField<struct SimulatedInterruptionTicks>{};

        struct WindowAutomationStepsInternal
        {
            static expected<void> validateCapture( const AutomationStep& step )
            {
                const expected<AutomationFileStepParams> read = step.readProperties<AutomationFileStepParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AutomationFileStepParams& params = *read;
                if ( StringUtil::endsWith( params._file, ".png", TextCase::IgnoreCase ) )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "file must end with .png", params._file } );
            }

            static expected<void> validateSendInput( const AutomationStep& step )
            {
                const expected<AutomationSendInputParams> read = step.readProperties<AutomationSendInputParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AutomationSendInputParams& params = *read;
                if ( params._dx != 0 || params._dy != 0 )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "dx or dy must be non-zero (a zero move sends no raw report)" } );
            }

            static expected<void> validateAppSuspend( const AutomationStep& step )
            {
                const expected<AutomationAppSuspendParams> read = step.readProperties<AutomationAppSuspendParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AutomationAppSuspendParams& params = *read;
                if ( params._ticks > 0 )
                    return {};
                return unexpected( Error{ Error::Type::InvalidArgument, "ticks must be above 0" } );
            }

            /**
             * @brief 앱 멈춤을 흉내 냅니다. 메인 루프가 `ticks` 틱 동안 프레임을 돌지 않고 돌아온다(플랫폼 수명 이벤트와 같은 길).
             * @details 멈춘 동안에는 시나리오 단계도 돌지 않으므로 끝나는 틱을 창에 미리 적는다 — `GenericWindow::advanceLifecycleTick` 이 세고 돌려놓는다.
             */
            static bool runAppSuspend( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const MainWindowSubsystem* const pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
                GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                if ( pWindow == nullptr )
                {
                    runner.recordFailure( step, "there is no window to suspend" );
                    return true;
                }
                kWindowStepField<SimulatedInterruptionTicks>.edit( *pWindow ) = step.readValidatedProperties<AutomationAppSuspendParams>()._ticks;
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::AppSuspended );
                pWindow->notifyLifecycleEvent( WindowLifecycleEvent::SurfaceLost );
                return true;
            }

            /** @brief 메모리 부족 통지를 흉내 냅니다(Android `onTrimMemory` 와 같은 창구 — `GenericWindow::notifyLifecycleEvent`). */
            static bool runMemoryPressure( IAutomationStepContext& runner, const AutomationStep& step )
            {
                GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
                if ( pWindow == nullptr )
                {
                    runner.recordFailure( step, "there is no window to raise a memory event on" );
                    return true;
                }
                const bool bCritical = step.readValidatedProperties<AutomationMemoryPressureParams>()._bCritical;
                pWindow->notifyLifecycleEvent( bCritical ? WindowLifecycleEvent::MemoryCritical : WindowLifecycleEvent::MemoryLow );
                return true;
            }

            /** @brief 브라우저 페이지에 DOM 이벤트를 냅니다 —창의 DOM 콜백과 숨은 글 칸이 사람의 입력처럼 받는다. 웹 밖에서는 시나리오를 건너뜀으로 끝냅니다. */
            static bool runDOMEvent( IAutomationStepContext& runner, const AutomationStep& step )
            {
#if defined( SW_PLATFORM_WEB )
                const AutomationDOMEventParams params = step.readValidatedProperties<AutomationDOMEventParams>();
                if ( swAutomationDispatchDOMEvent( EnumNameCache::getEnumName( params._type ), params._value.c_str(), static_cast<double>( params._x ), static_cast<double>( params._y ) ) == 0 )
                    runner.recordFailure( step, "the page has no focused text field (or canvas) to receive the event" );
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
                runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: DOM events exist in a browser page only", step.describe() );
#else
    #error "Unsupported platform"
#endif
                return true;
            }

            /** @brief 자기 창에 포커스 이벤트를 보냅니다. 창 시스템이 보낼 길이 없으면(Wayland) 시나리오를 건너뜀으로 끝냅니다. */
            static bool runFocusMessage( IAutomationStepContext& runner, const AutomationStep& step, bool bFocused )
            {
                const MainWindowSubsystem* const pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
                GenericWindow*                   pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                if ( pWindow == nullptr )
                    runner.recordFailure( step, "there is no window to send a message to" );
                else if ( pWindow->sendFocusEvent( bFocused ) == false )
                    runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: this window cannot send itself a focus event", step.describe() );
                return true;
            }

#if defined( SW_PLATFORM_WINDOWS )
            static constexpr int32 kBitmapBitsPerPixel = 32;
            static constexpr uint8 kOpaqueAlpha        = 255;

            static HWND findWindowHandle()
            {
                GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
                return pWindow != nullptr ? static_cast<HWND>( pWindow->tryGetWin32Handle() ) : nullptr;
            }

            static bool runMessage( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const HWND hwnd = findWindowHandle();
                if ( hwnd == nullptr )
                {
                    runner.recordFailure( step, "there is no window to send a message to" );
                    return true;
                }
                const AutomationWindowMessage message = step.readValidatedProperties<AutomationWindowMessageParams>()._message;
                RECT                          client{};
                GetClientRect( hwnd, &client );
                const LPARAM center = MAKELPARAM( ( client.right - client.left ) / 2, ( client.bottom - client.top ) / 2 );
                // 처리기가 돈 뒤 돌아오도록 보낸다(SendMessage). 창 닫기만 다른 창 메시지처럼 큐로(PostMessage) 보내고, 처리기 안에서 루프를 끝낸다.
                switch ( message )
                {
                    case AutomationWindowMessage::ActivateInactive:
                        SendMessageW( hwnd, WM_ACTIVATE, WA_INACTIVE, 0 );
                        break;
                    case AutomationWindowMessage::ActivateActive:
                        SendMessageW( hwnd, WM_ACTIVATE, WA_ACTIVE, 0 );
                        break;
                    case AutomationWindowMessage::KillFocus:
                        return runFocusMessage( runner, step, false );
                    case AutomationWindowMessage::SetFocus:
                        return runFocusMessage( runner, step, true );
                    case AutomationWindowMessage::LeftButtonDownClient:
                        SendMessageW( hwnd, WM_LBUTTONDOWN, MK_LBUTTON, center );
                        break;
                    case AutomationWindowMessage::LeftButtonUpClient:
                        SendMessageW( hwnd, WM_LBUTTONUP, 0, center );
                        break;
                    case AutomationWindowMessage::ReleaseCursorClip:
                        ClipCursor( nullptr );
                        break;
                    case AutomationWindowMessage::Close:
                        PostMessageW( hwnd, WM_CLOSE, 0, 0 );
                        break;
                }
                return true;
            }

            /**
             * @brief OS 입력 큐에 상대 마우스 이동을 넣습니다(`SendInput` + `MOUSEEVENTF_MOVE`). 실제 마우스처럼 원시 입력(WM_INPUT)과 커서 이동이 함께 난다.
             * @details `SendInput` 은 전경 창의 입력 큐로만 간다 — 이 창이 전경이 아니면 볼 수 없는 것이라 건너뜀(13)이다. 넣은 수가 모자라면(다른 스레드가 입력을 막음) 역시 건너뜀이다.
             *          근거(Windows SDK 10.0.26100 `um/WinUser.h`): `UINT SendInput( UINT cInputs, LPINPUT pInputs, int cbSize )` 는 넣은 수를 돌려주고, `MOUSEEVENTF_MOVE`(0x0001)는
             *          상대 이동(`dx` · `dy` 미키)이다. `MOUSEEVENTF_MOVE_NOCOALESCE`(0x2000)로 이동을 한 메시지로 합치지 않는다 — 보고 수가 넣은 수를 따른다.
             *          UIPI(더 높은 무결성 창이 전경)에 막히면 SendInput 문서대로 돌려주는 값 · GetLastError 어느 쪽도 그것을 알리지 않는다 — 그때는 원시 보고가 오지 않아
             *          시나리오의 `<WaitUntil watch="Input.RawMouseEvents">` 가 시한으로 진다(건너뜀으로 바꿀 근거가 없다).
             */
            static bool runSendInput( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationSendInputParams params = step.readValidatedProperties<AutomationSendInputParams>();
                const HWND                      hwnd   = findWindowHandle();
                if ( hwnd == nullptr || GetForegroundWindow() != hwnd )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: SendInput reaches only the foreground window and this window is not it", step.describe() );
                    return true;
                }
                vector<INPUT> listInput( params._count );
                for ( INPUT& input : listInput )
                {
                    input.type       = INPUT_MOUSE;
                    input.mi.dx      = static_cast<LONG>( params._dx );
                    input.mi.dy      = static_cast<LONG>( params._dy );
                    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_MOVE_NOCOALESCE;
                }
                const UINT sentCount = SendInput( static_cast<UINT>( listInput.size() ), listInput.data(), sizeof( INPUT ) );
                if ( sentCount != listInput.size() )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: SendInput inserted %# of %# events (error %#) - another thread blocked the input", step.describe().c_str(),
                                              static_cast<uint32>( sentCount ), static_cast<uint32>( listInput.size() ), static_cast<uint32>( GetLastError() ) );
                }
                return true;
            }

            static bool runClip( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const HWND hwnd = findWindowHandle();
                RECT       clip{};
                RECT       client{};
                const bool bCursorClipUnreadable = hwnd == nullptr || GetClipCursor( &clip ) == FALSE || GetClientRect( hwnd, &client ) == FALSE;
                if ( bCursorClipUnreadable )
                {
                    runner.recordFailure( step, "could not read the cursor clip or the window rectangle" );
                    return true;
                }
                POINT topLeft{ client.left, client.top };
                POINT bottomRight{ client.right, client.bottom };
                ClientToScreen( hwnd, &topLeft );
                ClientToScreen( hwnd, &bottomRight );
                const bool bInsideClient = clip.left >= topLeft.x && clip.top >= topLeft.y && clip.right <= bottomRight.x && clip.bottom <= bottomRight.y;
                const RECT screen{ GetSystemMetrics( SM_XVIRTUALSCREEN ), GetSystemMetrics( SM_YVIRTUALSCREEN ),
                                   GetSystemMetrics( SM_XVIRTUALSCREEN ) + GetSystemMetrics( SM_CXVIRTUALSCREEN ),
                                   GetSystemMetrics( SM_YVIRTUALSCREEN ) + GetSystemMetrics( SM_CYVIRTUALSCREEN ) };
                const bool bWholeScreen = clip.left <= screen.left && clip.top <= screen.top && clip.right >= screen.right && clip.bottom >= screen.bottom;
                const bool bWantLocked  = step.readValidatedProperties<AutomationCursorClipParams>()._bLocked;
                if ( bWantLocked ? bInsideClient : bWholeScreen )
                    return true;
                // 커서는 전경 창만 가둔다(`InputSubsystem::holdMouseLockPlatform`). 도는 사이 다른 창이 전경을 가져갔으면 잠금은 볼 수 없는 것이지 틀린 것이 아니다 —
                // 시작할 때 전경을 못 얻을 때(`requireForeground`)와 같이 건너뜀(13)으로 끝낸다.
                const bool bLostForeground = bWantLocked && GetForegroundWindow() != hwnd;
                if ( bLostForeground )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: the window lost the foreground while the scenario ran, so the cursor lock cannot be observed", step.describe() );
                    return true;
                }
                runner.recordFailureFormat( step, "cursor clip is not %# (clip %#,%#,%#,%#)", bWantLocked ? "inside the client area" : "the whole screen", static_cast<int32>( clip.left ),
                                            static_cast<int32>( clip.top ), static_cast<int32>( clip.right ), static_cast<int32>( clip.bottom ) );
                return true;
            }

            /** @brief `EnumWindows` 로 같은 프로세스의 보이는 최상위 창(뷰포트 옵션 팝업 같은 플랫폼 창)의 화면 사각형을 모으는 문맥입니다. */
            struct PopupCollectContext
            {
                HWND         _mainWindow{ nullptr };
                DWORD        _processID{ 0 };
                vector<RECT> _listRect;
            };

            static BOOL CALLBACK collectPopupWindow( HWND hwnd, LPARAM param )
            {
                PopupCollectContext& context = *reinterpret_cast<PopupCollectContext*>( param );
                if ( hwnd == context._mainWindow || IsWindowVisible( hwnd ) == FALSE )
                    return TRUE;
                if ( IsIconic( hwnd ) != FALSE )
                    return TRUE;
                DWORD processID = 0;
                GetWindowThreadProcessId( hwnd, &processID );
                RECT       rect{};
                const bool bOwnRect = processID == context._processID && GetWindowRect( hwnd, &rect ) != FALSE;
                const bool bHasArea = bOwnRect && rect.right > rect.left && rect.bottom > rect.top;
                if ( bHasArea == false )
                    return TRUE;
                context._listRect.push_back( rect );
                return TRUE;
            }

            /**
             * @brief 클라이언트 영역을 데스크톱 화면에서 복사해 PNG 로 씁니다. 에디터 UI 까지 포함한 실제 화면입니다(Present 캡처는 UI 를 그리기 전의 주 출력입니다).
             * @details 뷰포트 옵션 팝업은 `ViewportsEnable` 때문에 별도 OS 창이라 클라이언트 사각형만 찍으면 잘린다 — 같은 프로세스의 보이는 최상위 창(팝업)의 사각형을 클라이언트와 합친
             *          경계 상자를 찍고, 어느 창에도 속하지 않는 픽셀(창 사이로 보이는 다른 프로그램 화면)은 투명(알파 0)으로 지운다. 상용 엔진의 에디터 스크린샷도 팝업 창을 따로 찍는다.
             *          DWM 이 합성한 화면을 읽으므로 네 백엔드 모두 같은 경로다. 주의: 창이 가려져 있으면 가린 다른 창이 찍힌다(사용자의 다른 프로그램 화면이
             *          파일로 남는다). 그래서 창이 전경이 아니면 찍지 않고 시나리오를 끝낸다. 화면을 보려는 시나리오는 루트에 `requireForeground="true"` 를 둔다.
             */
            static bool runCapture( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const HWND hwnd = findWindowHandle();
                RECT       clientRect{};
                POINT      origin{ 0, 0 };
                const bool bCaptureAreaUnavailable = hwnd == nullptr || GetClientRect( hwnd, &clientRect ) == FALSE || ClientToScreen( hwnd, &origin ) == FALSE;
                if ( bCaptureAreaUnavailable )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Fail, "%#: no window to capture", step.describe() );
                    return true;
                }
                // 팝업을 눌러 팝업이 전경일 수 있다 — 전경 창이 같은 프로세스의 것이면 우리 화면이다.
                DWORD      foregroundProcess = 0;
                const HWND foreground        = GetForegroundWindow();
                if ( foreground != nullptr )
                    GetWindowThreadProcessId( foreground, &foregroundProcess );
                if ( foregroundProcess != GetCurrentProcessId() || IsIconic( hwnd ) != FALSE )
                {
                    // 파일 없이 통과하면 그 파일을 읽는 뒤 단계가 엉뚱한 곳에서 진다. 무인 실행은 창을 숨기고(`showWindow( false )`) 돌아 볼 수 없는 것이므로
                    // `SendInput` 처럼 건너뜀이고, 보이는 창이 가려졌으면 실패다.
                    const bool bHidden = IsWindowVisible( hwnd ) == FALSE;
                    runner.endScenarioFormat( bHidden ? AutomationStepEnd::Skip : AutomationStepEnd::Fail,
                                              "%#: the window is %#, so the screen there shows other windows - declare requireForeground=\"true\" on the scenario", step.describe(),
                                              bHidden ? "hidden" : "not in front" );
                    return true;
                }
                const int32 clientWidth  = clientRect.right - clientRect.left;
                const int32 clientHeight = clientRect.bottom - clientRect.top;
                if ( clientWidth <= 0 || clientHeight <= 0 )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Fail, "%#: the window has an empty client area", step.describe() );
                    return true;
                }
                // 캡처 영역 = 클라이언트 ∪ 팝업 창들. 화면 좌표의 사각형 목록과 그 경계 상자를 만든다.
                PopupCollectContext context;
                context._mainWindow = hwnd;
                context._processID  = GetCurrentProcessId();
                context._listRect.push_back( RECT{ origin.x, origin.y, origin.x + clientWidth, origin.y + clientHeight } );
                EnumWindows( &WindowAutomationStepsInternal::collectPopupWindow, reinterpret_cast<LPARAM>( &context ) );
                RECT bounds = context._listRect.front();
                for ( const RECT& rect : context._listRect )
                {
                    bounds.left   = MathUtil::min( bounds.left, rect.left );
                    bounds.top    = MathUtil::min( bounds.top, rect.top );
                    bounds.right  = MathUtil::max( bounds.right, rect.right );
                    bounds.bottom = MathUtil::max( bounds.bottom, rect.bottom );
                }
                origin             = POINT{ bounds.left, bounds.top };
                const int32 width  = bounds.right - bounds.left;
                const int32 height = bounds.bottom - bounds.top;

                const HDC     screenDC = GetDC( nullptr );
                const HDC     memoryDC = CreateCompatibleDC( screenDC );
                const HBITMAP bitmap   = CreateCompatibleBitmap( screenDC, width, height );
                const HGDIOBJ previous = SelectObject( memoryDC, bitmap );
                const BOOL    bCopied  = BitBlt( memoryDC, 0, 0, width, height, screenDC, origin.x, origin.y, SRCCOPY | CAPTUREBLT );

                BITMAPINFO info{};
                info.bmiHeader.biSize        = sizeof( BITMAPINFOHEADER );
                info.bmiHeader.biWidth       = width;
                info.bmiHeader.biHeight      = -height; // 위에서 아래 방향이다
                info.bmiHeader.biPlanes      = 1;
                info.bmiHeader.biBitCount    = kBitmapBitsPerPixel;
                info.bmiHeader.biCompression = BI_RGB;
                vector<uint8> bytes( static_cast<size_t>( width ) * static_cast<size_t>( height ) * 4u );
                const int32   lineCount = GetDIBits( memoryDC, bitmap, 0, static_cast<UINT>( height ), bytes.data(), &info, DIB_RGB_COLORS );

                SelectObject( memoryDC, previous );
                DeleteObject( bitmap );
                DeleteDC( memoryDC );
                ReleaseDC( nullptr, screenDC );

                if ( bCopied == FALSE || lineCount != height )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Fail, "%#: BitBlt/GetDIBits failed", step.describe() );
                    return true;
                }
                for ( size_t offset = 0; offset < bytes.size(); offset += 4 )
                {
                    const uint8 blue  = bytes[offset];
                    bytes[offset]     = bytes[offset + 2];
                    bytes[offset + 2] = blue;
                    bytes[offset + 3] = kOpaqueAlpha;
                }
                // 어느 창에도 속하지 않는 픽셀은 다른 프로그램 화면이 찍혔을 수 있어 지운다(알파 0, 색 0). 사각형이 클라이언트 하나면 경계 상자와 같아 지울 픽셀이 없다(픽셀마다 목록을 도는 비용을 건너뛴다).
                for ( int32 y = 0; context._listRect.size() > 1 && y < height; ++y )
                {
                    for ( int32 x = 0; x < width; ++x )
                    {
                        const int32 screenX = bounds.left + x;
                        const int32 screenY = bounds.top + y;
                        bool        bInside = false;
                        for ( const RECT& rect : context._listRect )
                        {
                            const bool bInColumns = rect.left <= screenX && screenX < rect.right;
                            const bool bInRows    = rect.top <= screenY && screenY < rect.bottom;
                            if ( bInColumns && bInRows )
                            {
                                bInside = true;
                                break;
                            }
                        }
                        if ( bInside == false )
                            Memory::set( &bytes[( static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x ) ) * 4u], 0, 4u );
                    }
                }
                const AbsolutePath path = runner.resolveOutputPath( step.readValidatedProperties<AutomationFileStepParams>()._file );
                if ( ImageFileWriter::writePNGRGBA8( path, bytes, static_cast<uint32>( width ), static_cast<uint32>( height ) ) == false )
                {
                    runner.endScenarioFormat( AutomationStepEnd::Fail, "%#: could not write %#", step.describe(), path.str() );
                    return true;
                }
                SW_LOG_INFO_ID( "AutomationWindowSteps.WindowCaptureXWindows", "[Scenario] window capture %#x%# (%# windows) -> %#", width, height, static_cast<int32>( context._listRect.size() ), path.c_str() );
                return true;
            }
#elif defined( SW_PLATFORM_POSIX )
            /** @brief 포커스 밖의 창 메시지 · 커서 클립 · 화면 찍기를 볼 구현이 없는 플랫폼입니다. 시나리오를 건너뜀으로 끝냅니다. */
            static bool runUnsupported( IAutomationStepContext& runner, const AutomationStep& step )
            {
                runner.endScenarioFormat( AutomationStepEnd::Skip, "%#: this window step is implemented for Windows only", step.describe() );
                return true;
            }
            static bool runMessage( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationWindowMessage message = step.readValidatedProperties<AutomationWindowMessageParams>()._message;
                if ( message == AutomationWindowMessage::KillFocus || message == AutomationWindowMessage::SetFocus )
                    return runFocusMessage( runner, step, message == AutomationWindowMessage::SetFocus );
                return runUnsupported( runner, step );
            }
            static bool runSendInput( IAutomationStepContext& runner, const AutomationStep& step ) { return runUnsupported( runner, step ); }
            static bool runClip( IAutomationStepContext& runner, const AutomationStep& step ) { return runUnsupported( runner, step ); }
            static bool runCapture( IAutomationStepContext& runner, const AutomationStep& step ) { return runUnsupported( runner, step ); }
#else
    #error "Unsupported platform"
#endif
        };
    } // namespace

    // 렌더러가 표면을 놓고 다시 짓는다(`EngineRenderer::onMainWindowLifecycle`) — 백엔드마다 다른 길이라 이 단계가 있는 시나리오는 모든 백엔드에서 돈다.
    SW_AUTOMATION_STEP( windowAppSuspend, "SimulateAppSuspend", &WindowAutomationStepsInternal::runAppSuspend, AutomationStepSchema::of<AutomationAppSuspendParams>( &WindowAutomationStepsInternal::validateAppSuspend ), AutomationStepDesc{}.withBackendEvaluation( AutomationBackendEvaluation::EveryBackend ), Simulation );
    SW_AUTOMATION_STEP( windowMemoryPressure, "SimulateMemoryPressure", &WindowAutomationStepsInternal::runMemoryPressure, AutomationStepSchema::of<AutomationMemoryPressureParams>(), AutomationStepDesc{}.withBackendEvaluation( AutomationBackendEvaluation::EveryBackend ), Simulation );
    SW_AUTOMATION_STEP( windowMessage, "PostWindowMessage", &WindowAutomationStepsInternal::runMessage, AutomationStepSchema::of<AutomationWindowMessageParams>(), AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( windowSendInput, "SendInput", &WindowAutomationStepsInternal::runSendInput, AutomationStepSchema::of<AutomationSendInputParams>( &WindowAutomationStepsInternal::validateSendInput ), AutomationStepDesc{}.withDesktop(), Simulation );
    SW_AUTOMATION_STEP( windowDOMEvent, "DispatchDOMEvent", &WindowAutomationStepsInternal::runDOMEvent, AutomationStepSchema::of<AutomationDOMEventParams>(), AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( windowCursorClip, "ExpectCursorClip", &WindowAutomationStepsInternal::runClip, AutomationStepSchema::of<AutomationCursorClipParams>(), AutomationStepDesc{}.withReadOnly().withDesktop(), Simulation );
    SW_AUTOMATION_STEP( windowCapture, "CaptureWindow", &WindowAutomationStepsInternal::runCapture, AutomationStepSchema::of<AutomationFileStepParams>( &WindowAutomationStepsInternal::validateCapture ), AutomationStepDesc{}.withReadOnly().withDesktop(), Render );
} // namespace sw

#include "WindowAutomationSteps.cpp.gen.inl"
