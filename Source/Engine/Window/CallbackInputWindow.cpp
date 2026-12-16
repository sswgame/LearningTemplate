#include "pch.h"

#include "Engine/Window/CallbackInputWindow.h"

#include "Engine/Window/NativeWindowEvent.h"

namespace sw
{
    CallbackInputWindow::CallbackInputWindow()
        : GenericWindow{}
        , _listPendingInput{}
        , _listPendingText{}
        , _arrTouchID{}
        , _safeInsets{}
        , _contentScale{ 1.0f }
    {
        for ( int64& touchID : _arrTouchID )
        {
            touchID = kFreeTouchSlot;
        }
    }

    optional<uint16> CallbackInputWindow::mapTouchSlot( const int64 platformID, const PlatformInputKind kind )
    {
        optional<uint16> freeSlot;
        for ( uint16 slot = 0; slot < kPlatformTouchSlotCount; ++slot )
        {
            if ( _arrTouchID[slot] == platformID )
            {
                if ( kind == PlatformInputKind::TouchUp )
                    _arrTouchID[slot] = kFreeTouchSlot;
                return slot;
            }
            if ( freeSlot.has_value() == false && _arrTouchID[slot] == kFreeTouchSlot )
                freeSlot = slot;
        }
        // 받은 칸이 없는 손가락은 누름만 칸을 받는다(움직임 · 뗌은 누름을 놓친 손가락이다). 칸이 다 차면 그 손가락은 버린다.
        if ( kind != PlatformInputKind::TouchDown || freeSlot.has_value() == false )
            return nullopt;
        _arrTouchID[*freeSlot] = platformID;
        return freeSlot;
    }

    CallbackInputWindow::~CallbackInputWindow() = default;

    bool CallbackInputWindow::processMessages()
    {
        // 모은 것을 넘기는 동안 콜백이 더 넣지 못한다(같은 스레드) — 그래도 처리기가 창을 다시 부를 수 있어 사본을 돈다.
        vector<PlatformInputEvent> listInput = std::move( _listPendingInput );
        vector<PendingText>        listText  = std::move( _listPendingText );
        _listPendingInput.clear();
        _listPendingText.clear();
        size_t textIndex = 0;
        for ( size_t inputIndex = 0; inputIndex <= listInput.size(); ++inputIndex )
        {
            // 이 입력 앞에 온 글을 먼저 넘긴다(받은 차례 — 백스페이스와 글자가 한 프레임에 섞여도 순서가 맞다).
            for ( ; textIndex < listText.size() && listText[textIndex]._inputPosition <= inputIndex; ++textIndex )
            {
                dispatchTextInput( listText[textIndex]._kind, listText[textIndex]._text );
            }
            if ( inputIndex == listInput.size() || _customHandler.isBound() == false )
                continue;
            NativeWindowEvent windowEvent{};
            windowEvent.setNativeWindow( getSurfaceKind(), getNativeHandle() );
            windowEvent._message = NativeWindowEvent::kMessagePlatformInput;
            windowEvent._lParam  = reinterpret_cast<intptr_t>( &listInput[inputIndex] );
            (void)_customHandler.get()( windowEvent );
        }
        // 다 넘긴 목록의 버퍼를 큐에 돌려준다 — 프레임마다 큐가 새로 할당하지 않는다. 넘기는 동안 콜백이 새로 모았으면 그 큐를 둔다.
        listInput.clear();
        listText.clear();
        if ( _listPendingInput.empty() )
            _listPendingInput = std::move( listInput );
        if ( _listPendingText.empty() )
            _listPendingText = std::move( listText );
        return _bShouldClose == SW_FALSE;
    }

    void CallbackInputWindow::queueTextInput( WindowTextInputKind kind, string_view text )
    {
        PendingText pending;
        pending._inputPosition = _listPendingInput.size();
        pending._kind          = kind;
        pending._text.assign( text.data(), text.size() );
        _listPendingText.push_back( std::move( pending ) );
    }

    void CallbackInputWindow::queueTextActions( const vector<AndroidTextAction>& listAction )
    {
        for ( const AndroidTextAction& action : listAction )
        {
            switch ( action._kind )
            {
                case AndroidTextActionKind::Composition:
                {
                    queueTextInput( WindowTextInputKind::Composition, action._text );
                    break;
                }
                case AndroidTextActionKind::Commit:
                {
                    queueTextInput( WindowTextInputKind::Commit, action._text );
                    break;
                }
                case AndroidTextActionKind::BackspaceKey:
                case AndroidTextActionKind::DeleteKey:
                {
                    // 입력기의 지우기는 키 누름 · 뗌 한 쌍이다 — 하드웨어 키(AKEYCODE_DEL · FORWARD_DEL)와 같은 길로 간다.
                    PlatformInputEvent input{};
                    input._keyCode = action._kind == AndroidTextActionKind::BackspaceKey ? AndroidInputConnectionState::kBackspaceKeyCode : AndroidInputConnectionState::kForwardDeleteKeyCode;
                    input._kind    = PlatformInputKind::KeyDown;
                    queueInput( input );
                    input._kind = PlatformInputKind::KeyUp;
                    queueInput( input );
                    break;
                }
            }
        }
    }

    void CallbackInputWindow::applyPlatformFocus( bool bFocused )
    {
        if ( hasFocus() == bFocused )
            return;
        GenericWindow::setFocusState( bFocused );
        if ( bFocused == false )
        {
            // 입력 관리자가 포커스를 잃을 때 손가락을 모두 놓는다(장치 리셋). 칸도 비워 맞춘다 — 뗌을 놓친 손가락이 칸을 영영 쥐지 않는다(웹 식별자는 다시 쓰이지 않는다).
            for ( int64& touchID : _arrTouchID )
            {
                touchID = kFreeTouchSlot;
            }
        }
        PlatformInputEvent event{};
        event._kind = bFocused ? PlatformInputKind::FocusGained : PlatformInputKind::FocusLost;
        queueInput( event );
    }

    bool CallbackInputWindow::tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const
    {
        outListMonitor.clear();
        return false;
    }

    bool CallbackInputWindow::setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height )
    {
        (void)mode;
        (void)width;
        (void)height;
        return false;
    }

    bool CallbackInputWindow::tryGetFrameExtents( WindowFrameExtents& outExtents ) const
    {
        outExtents = WindowFrameExtents{};
        return true;
    }

    bool CallbackInputWindow::setFramePosition( int32 x, int32 y )
    {
        (void)x;
        (void)y;
        return false;
    }

    void CallbackInputWindow::applyPlatformResize( uint32 width, uint32 height, float32 contentScale, const float4& safeInsets )
    {
        _contentScale = contentScale > 0.0f ? contentScale : 1.0f;
        _safeInsets   = safeInsets;
        notifyResized( width, height );
    }
} // namespace sw
