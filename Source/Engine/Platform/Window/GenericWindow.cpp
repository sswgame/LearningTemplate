#include "pch.h"

#include "Engine/Platform/Window/GenericWindow.h"

#include "Core/Base/EnumUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowMonitor.h"
#include "Engine/Platform/Window/WindowPlatform.h"
#include "Engine/System/Subsystem/EngineDevArguments.h"

#include <cstdlib>
#include <cstring>

namespace sw
{
    namespace
    {
        /** @brief 현재 플랫폼에 맞는 GenericWindow 인스턴스를 만들어 반환합니다. */
        unique_ptr<GenericWindow> createPlatformWindow()
        {
            const WindowPlatform::Factory* const pFactory = WindowPlatform::find();
            return pFactory != nullptr ? pFactory->_pfnCreateWindow() : nullptr;
        }
    } // namespace

    GenericWindow::GenericWindow()
        : _arrTitle{}
        , _customHandler{}
        , _accessibilityQuery{}
        , _onLifecycle{}
        , _lifecycleListeners{}
        , _closeQuery{}
        , _onFileDrop{}
        , _width{ constant::window::kDefaultClientWidth }
        , _height{ constant::window::kDefaultClientHeight }
        , _bShouldClose{ SW_FALSE }
        , _bRecreating{ SW_FALSE }
        , _bVisibleRequested{ SW_FALSE }
        , _bMinimized{ SW_FALSE }
        , _bFocused{ SW_FALSE }
        , _bSurfaceLost{ SW_FALSE }
        , _bAppSuspended{ SW_FALSE }
        , _bMotionSensorWanted{ SW_FALSE }
        , _displayMode{ WindowDisplayMode::Windowed }
        , _textInputClientMask{ 0 }
        , _arrReserved{}
        , _textInputArea{}
        , _restorePosition{ nullopt }
        , _minClientWidth{ 0 }
        , _minClientHeight{ 0 }
        , _monitorGeneration{ 0 }
        , _renderPausedTickCount{}
        , _simulatedInterruptionTicks{ 0 }
        , _onResize{}
        , _onModalLoopUpdate{}
        , _bResizePending{ SW_FALSE }
        , _bInModalLoopUpdate{ SW_FALSE }
        , _bPlatformFocused{ SW_FALSE }
        , _reservedResize{ 0 }
    {
    }

    void GenericWindow::syncPlatformFocus( const bool bPlatformFocused )
    {
        if ( ( _bPlatformFocused == SW_TRUE ) == bPlatformFocused )
            return;
        _bPlatformFocused = bPlatformFocused ? SW_TRUE : SW_FALSE;
        setFocusState( bPlatformFocused );
    }

    void GenericWindow::notifyResized( const uint32 width, const uint32 height )
    {
        if ( width == _width && height == _height )
            return;
        _width  = width;
        _height = height;
        // 다시 만드는 동안의 크기는 새 창이 이미 가졌다 — 스왑체인은 표면을 다시 만들며 그 크기로 선다.
        if ( _bRecreating == SW_FALSE )
            _bResizePending = SW_TRUE;
    }

    void GenericWindow::applyPendingResize()
    {
        if ( _bResizePending == SW_FALSE )
            return;
        _bResizePending = SW_FALSE;
        if ( _onResize.isBound() )
            _onResize.get()( _width, _height );
    }

    void GenericWindow::updateModalLoop()
    {
        const bool bUpdateBlocked = _bInModalLoopUpdate == SW_TRUE || _bRecreating == SW_TRUE;
        if ( bUpdateBlocked || _onModalLoopUpdate.isBound() == false )
            return;
        _bInModalLoopUpdate = SW_TRUE;
        _onModalLoopUpdate.get()();
        _bInModalLoopUpdate = SW_FALSE;
    }

    void GenericWindow::notifyLifecycleEvent( const WindowLifecycleEvent event )
    {
        const bool bWasLost      = _bSurfaceLost == SW_TRUE;
        const bool bWasSuspended = _bAppSuspended == SW_TRUE;
        switch ( event )
        {
            case WindowLifecycleEvent::SurfaceLost:
                _bSurfaceLost = SW_TRUE;
                break;
            case WindowLifecycleEvent::SurfaceRestored:
                _bSurfaceLost = SW_FALSE;
                break;
            case WindowLifecycleEvent::AppSuspended:
                _bAppSuspended = SW_TRUE;
                break;
            case WindowLifecycleEvent::AppResumed:
                _bAppSuspended = SW_FALSE;
                break;
        }
        const bool bChanged = bWasLost != ( _bSurfaceLost == SW_TRUE ) || bWasSuspended != ( _bAppSuspended == SW_TRUE );
        if ( bChanged == false )
            return;
        _lifecycleListeners.broadcast( event ); // 입력 · 오디오가 먼저 멈춘다 — 표면은 렌더러가 마지막에 놓는다
        if ( _onLifecycle.isBound() )
            _onLifecycle.get()( event );
    }

    void GenericWindow::advanceLifecycleTick()
    {
        if ( isRenderPaused() )
            _renderPausedTickCount.add();
        if ( _simulatedInterruptionTicks == 0 )
            return;
        --_simulatedInterruptionTicks;
        if ( _simulatedInterruptionTicks == 0 )
        {
            notifyLifecycleEvent( WindowLifecycleEvent::SurfaceRestored );
            notifyLifecycleEvent( WindowLifecycleEvent::AppResumed );
        }
    }

    void GenericWindow::simulateAppInterruption( const uint32 tickCount )
    {
        _simulatedInterruptionTicks = tickCount;
        notifyLifecycleEvent( WindowLifecycleEvent::AppSuspended );
        notifyLifecycleEvent( WindowLifecycleEvent::SurfaceLost );
    }

    void GenericWindow::waitForNextFrame( MonotonicNanoseconds /*frameStart*/, MonotonicNanoseconds deadline )
    {
        MonotonicClock::sleepUntil( deadline ); // 지난 마감이면 바로 돌아온다
    }

    void GenericWindow::requestTextInput( WindowTextInputClient client, bool bWanted )
    {
        const bool  bWasWanted = isTextInputWanted();
        const uint8 clientBit  = EnumUtil::bit<uint8>( client );
        _textInputClientMask   = bWanted ? static_cast<uint8>( _textInputClientMask | clientBit ) : static_cast<uint8>( _textInputClientMask & ~clientBit );
        if ( isTextInputWanted() != bWasWanted )
            applyTextInputWanted( isTextInputWanted() );
    }

    void GenericWindow::requestMotionSensor( bool bWanted )
    {
        if ( isMotionSensorWanted() == bWanted )
            return;
        _bMotionSensorWanted = bWanted ? SW_TRUE : SW_FALSE;
        applyMotionSensorWanted( bWanted );
    }

    void GenericWindow::setTextInputArea( const WindowTextInputArea& area )
    {
        if ( area == _textInputArea )
            return;
        _textInputArea = area;
        applyTextInputArea( area );
    }

    void GenericWindow::dispatchTextInput( WindowTextInputType type, string_view text )
    {
        if ( _customHandler.isBound() == false )
            return;
        WindowTextInputEvent input;
        input._type = type;
        input._text = text;
        NativeWindowEvent event{};
        event.setNativeWindow( getSurfaceType(), getNativeHandle() );
        event._message = NativeWindowEvent::kMessageTextInput;
        event._lParam  = reinterpret_cast<intptr_t>( &input );
        (void)_customHandler.get()( event ); // 글은 소비되어도 창이 달리 할 일이 없다
    }

    void GenericWindow::dispatchPlatformInput( const PlatformInputEvent& input )
    {
        if ( _customHandler.isBound() == false )
            return;
        NativeWindowEvent event{};
        event.setNativeWindow( getSurfaceType(), getNativeHandle() );
        event._message = NativeWindowEvent::kMessagePlatformInput;
        event._lParam  = reinterpret_cast<intptr_t>( &input );
        (void)_customHandler.get()( event ); // 받은 쪽이 먹었는지는 창이 할 일을 바꾸지 않는다
    }

    void GenericWindow::dispatchFileDrop( const WindowFileDropEvent& event )
    {
        if ( _onFileDrop.isBound() )
            _onFileDrop.get()( event );
    }

    void GenericWindow::setMinimumClientSize( uint32 width, uint32 height )
    {
        _minClientWidth  = width;
        _minClientHeight = height;
        applyMinimumClientSize();

        // 바닥은 사용자가 줄일 때만 막는다. 이미 바닥보다 작은 창은 여기서 키운다.
        const bool bSmaller = _width < width || _height < height;
        if ( _displayMode == WindowDisplayMode::Windowed && bSmaller )
            (void)setDisplayMode( WindowDisplayMode::Windowed, _width < width ? width : _width, _height < height ? height : _height );
    }

    void GenericWindow::computeTilePosition( const WindowTileSlot& slot, uint32 clientWidth, uint32 clientHeight, const WindowFrameExtents& extents, const WindowMonitorRect& workArea, int32& outX,
                                             int32& outY )
    {
        SW_ASSERT( slot.isValid() ); // `createMainWindow` 가 막는다
        const int32 column      = slot._index % slot._columnCount;
        const int32 row         = slot._index / slot._columnCount;
        const int32 frameWidth  = static_cast<int32>( clientWidth ) + extents._left + extents._right;
        const int32 frameHeight = static_cast<int32>( clientHeight ) + extents._top + extents._bottom;
        // 가로: 열이 작업 영역 너비에 다 들어가게 간격을 좁힌다(겹침을 고르게 나눈다). 한 열이거나 넉넉하면 틀 간격 그대로다.
        // 열 수 × 틀 너비는 int64 로 잰다. 넉넉하지 않으면 간격이 작업 영역 너비 아래로 줄어 `column * strideX` 는 int32 안이다.
        int32 strideX = frameWidth;
        if ( slot._columnCount > 1 && int64{ slot._columnCount } * frameWidth > workArea._size._x )
            strideX = MathUtil::max( 0, ( workArea._size._x - frameWidth ) / ( slot._columnCount - 1 ) );
        outX = workArea._position._x + column * strideX;
        // 세로: 행 수는 이 창이 모른다 — 틀 간격으로 쌓고 아래로 넘치면 작업 영역 아래끝에 붙인다(작업 표시줄에 가리지 않는다).
        const int32 bottomY  = workArea._position._y + MathUtil::max( 0, workArea._size._y - frameHeight );
        const int64 stackedY = int64{ workArea._position._y } + int64{ row } * frameHeight;
        outY                 = stackedY < bottomY ? static_cast<int32>( stackedY ) : bottomY;
    }

    bool GenericWindow::appendClipboardChunk( string& inoutText, string_view chunk )
    {
        if ( inoutText.size() > kClipboardMaxBytes || chunk.size() > kClipboardMaxBytes - inoutText.size() )
            return false;
        inoutText.append( chunk.data(), chunk.size() );
        return true;
    }

    bool WindowTileSlot::isValid() const
    {
        constexpr CommandLineOption kIndexOption  = EngineDevArguments::kWindowTile;
        constexpr CommandLineOption kColumnOption = EngineDevArguments::kWindowTileColumns;
        const bool                  bIndexValid   = kIndexOption._minValue <= _index && _index <= kIndexOption._maxValue;
        return bIndexValid && kColumnOption._minValue <= _columnCount && _columnCount <= kColumnOption._maxValue;
    }

    unique_ptr<GenericWindow> GenericWindow::createMainWindow( const utf8* pTitle, uint32 width, uint32 height, const CommandLine& commandLine )
    {
        // 위치 인자는 둘 중 하나다 — 좌표(`-WinX` · `-WinY`, 둘 다)나 바둑판 칸(`-WinTile` · `-WinTileColumns`, 둘 다). 반쪽이나 둘을 함께 주면 플랫폼 값으로 채우지 않고 멈춘다.
        const bool bHasX           = commandLine.isArgumentProvided( CommandLineArgument::WINDOW_X );
        const bool bHasY           = commandLine.isArgumentProvided( CommandLineArgument::WINDOW_Y );
        const bool bHasTile        = commandLine.isArgumentProvided( EngineDevArguments::kWindowTile );
        const bool bHasTileColumns = commandLine.isArgumentProvided( EngineDevArguments::kWindowTileColumns );
        int32      x{ 0 };
        int32      y{ 0 };
        const bool bPosition     = bHasX || bHasY;
        const bool bPositionRead = bHasX && bHasY && commandLine.tryGetArgument( CommandLineArgument::WINDOW_X, x ) && commandLine.tryGetArgument( CommandLineArgument::WINDOW_Y, y );
        if ( bPosition && bPositionRead == false )
        {
            SW_LOG_ERROR_ID( "Window.WindowPositionNeedsBoth", "Window position needs both -WinX=<x> and -WinY=<y> as numbers - the window is not created" );
            return nullptr;
        }
        WindowTileSlot slot;
        const bool     bTile     = bHasTile || bHasTileColumns;
        const bool     bTileRead = bHasTile && bHasTileColumns && commandLine.tryGetArgument( EngineDevArguments::kWindowTile, slot._index ) &&
                                   commandLine.tryGetArgument( EngineDevArguments::kWindowTileColumns, slot._columnCount ) && slot.isValid();
        if ( bTile && bTileRead == false )
        {
            SW_LOG_ERROR_ID( "Window.WindowTileNeedsBoth", "Window tile needs both -WinTile=<index 0..%#> and -WinTileColumns=<count 1..%#> - the window is not created",
                             EngineDevArguments::kWindowTile._maxValue, EngineDevArguments::kWindowTileColumns._maxValue );
            return nullptr;
        }
        if ( bPosition && bTile )
        {
            SW_LOG_ERROR_ID( "Window.WindowPositionAndTile", "Window position (-WinX/-WinY) and tile (-WinTile) are both given - pick one; the window is not created" );
            return nullptr;
        }

        unique_ptr<GenericWindow> pWindow = createPlatformWindow();
        if ( pWindow == nullptr )
            return nullptr;
        const bool bPlace          = pWindow->canPlaceWindow();
        const bool bPlacementAsked = bPosition || bTile;
        if ( bPlacementAsked && bPlace == false )
            SW_LOG_INFO_ID( "Window.WindowPlacedByCompositor", "This window system places windows itself - -WinX/-WinTile are not applied" );
        if ( bPosition && bPlace )
            pWindow->setInitialPosition( x, y );
        if ( pWindow->initializeWindow( pTitle, width, height ) == false )
            return nullptr;
        if ( bTile == false || bPlace == false )
            return pWindow;

        // 칸 간격은 만든 창 자신의 틀 두께다 — 틀은 창 스타일 · DPI · 창 관리자 테마가 정해서 창을 띄우는 쪽(부모 프로세스)은 모른다.
        WindowFrameExtents extents;
        if ( pWindow->tryGetFrameExtents( extents ) == false )
            return nullptr; // 오류는 플랫폼이 남겼다
        // 원점은 주 모니터의 작업 영역이다 — 화면 (0, 0) 에서 쌓으면 작은 모니터에서 작업 표시줄 아래 · 화면 밖으로 나갔다.
        vector<WindowMonitor> listMonitor;
        const WindowMonitor*  pPrimary = pWindow->tryGetMonitors( listMonitor ) ? WindowMonitor::findPrimary( listMonitor ) : nullptr;
        if ( pPrimary == nullptr )
        {
            SW_LOG_ERROR_ID( "Window.WindowTileNoMonitor", "Window tile %# needs the primary monitor's work area but the window system reported no monitor - the window is not created", slot._index );
            return nullptr;
        }
        computeTilePosition( slot, pWindow->getWidth(), pWindow->getHeight(), extents, pPrimary->_workArea, x, y );
        if ( pWindow->setFramePosition( x, y ) == false )
        {
            SW_LOG_ERROR_ID( "Window.WindowTileMoveFailed", "Window tile %# could not move the window to (%#, %#)", slot._index, x, y );
            return nullptr;
        }
        SW_LOG_INFO_ID( "Window.WindowTilePlaced", "Window tile %# of %# column(s) at (%#, %#) - frame left %# top %# right %# bottom %#", slot._index, slot._columnCount, x, y, extents._left,
                        extents._top, extents._right, extents._bottom );
        return pWindow;
    }

    void GenericWindow::setTitle( const utf8* pTitle )
    {
        if ( StringUtil::isNullOrEmpty( pTitle ) )
            return;
        if ( StringUtil::equals( pTitle, _arrTitle ) )
            return;
        if ( storeTitle( pTitle ) == false )
            return; // 오류는 storeTitle 이 남겼다 — 지금 제목이 그대로다
        applyTitle();
    }

    bool GenericWindow::storeTitle( const utf8* pTitle )
    {
        const utf8* const pSource = pTitle != nullptr ? pTitle : "";
        const size_t      length  = StringUtil::strlen( pSource );
        if ( length >= kTitleCapacity )
        {
            SW_LOG_ERROR_ID( "Window.WindowTitleBytesMust", "Window title is %# bytes - it must be shorter than %# bytes (GenericWindow::kTitleCapacity)", length, kTitleCapacity );
            return false;
        }
        Memory::copy( _arrTitle, pSource, length + 1 );
        return true;
    }

    void* GenericWindow::tryGetWin32Handle() const
    {
        return getSurfaceType() == NativeSurfaceType::Win32 ? getNativeHandle() : nullptr;
    }

    bool GenericWindow::tryGetX11Surface( X11SurfaceHandles& outHandles ) const
    {
        outHandles = X11SurfaceHandles{};
        if ( getSurfaceType() != NativeSurfaceType::X11 )
            return false;
        X11SurfaceHandles handles;
        handles._pDisplay = findNativeDisplay();
        handles._window   = static_cast<uint64>( reinterpret_cast<uintptr_t>( getNativeHandle() ) );
        if ( handles._pDisplay == nullptr || handles._window == 0 )
            return false;
        outHandles = handles;
        return true;
    }

    void GenericWindow::forceClose()
    {
        _bShouldClose = SW_TRUE;
    }

    bool GenericWindow::tryBeginClose()
    {
        if ( _bShouldClose == SW_TRUE )
            return true;
        if ( _closeQuery.isBound() && _closeQuery.get()() == false )
            return false;
        _bShouldClose = SW_TRUE;
        return true;
    }

    GenericWindow::~GenericWindow() = default;

    bool GenericWindow::recreate()
    {
        if ( _arrTitle[0] == '\0' )
            return false;
        // 모달 루프 틱 안에서 창을 부수면 그 창에서 도는 OS 모달 루프가 사라진 창을 붙든다 — 부르는 쪽(`App::Frame::applyDeviceChange`)이 건너뛴다.
        SW_ASSERT( isInModalLoopUpdate() == false );

        // 다시 만들어도 보이던 창은 보여야 한다. 빠뜨리면 백엔드 교체 뒤 창이 사라진다.
        //
        // 묻는 것은 화면 상태가 아니라 의도다. `isVisible()` 은 X11 에서 "창 관리자가 이미 매핑했는가" 를 묻는다.
        // 방금 `showWindow(true)` 한 창도 아직 아니고, 최소화됐거나 다른 워크스페이스에 있어도 아니다. 그 값으로 다시 만들면
        // 창이 사라진다(윈도우에서는 `IsWindowVisible` 이 WS_VISIBLE 스타일이라 둘이 같아 리눅스에서만 드러난다.
        // `WindowTest.RecreateKeepsVisibilityAndSize` 참고).
        const bool bWasVisible = isVisibleRequested();
        _restorePosition       = tryReadFramePosition();

        const uint32 width  = _width;
        const uint32 height = _height;

        // 이 구간의 `destroy()` 는 앱 종료가 아니다. 플랫폼 메시지 처리기가 이 깃발을 보고 삼킨다.
        _bRecreating = SW_TRUE;
        destroy();
        _bShouldClose = SW_FALSE;

        // 플랫폼의 `initializeWindow` 가 제목을 `_arrTitle` 에 다시 담으므로 사본으로 넘긴다(같은 버퍼를 읽으며 쓰지 않게).
        utf8 arrTitle[kTitleCapacity];
        Memory::copy( arrTitle, _arrTitle, kTitleCapacity );
        const bool bOk = initializeWindow( arrTitle, width, height );
        // 새 창은 늘 창 모드로 선다. 전체 화면이던 창은 보이기 전에 같은 방식으로 되돌린다(크기 통보는 `_bRecreating` 이 삼킨다).
        if ( bOk && _displayMode != WindowDisplayMode::Windowed )
            (void)setDisplayMode( _displayMode, width, height );
        if ( bOk && bWasVisible )
            showWindow( true );

        _bRecreating     = SW_FALSE;
        _restorePosition = nullopt;
        return bOk;
    }
} // namespace sw
