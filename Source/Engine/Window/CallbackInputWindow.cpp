#include "pch.h"

#include "Engine/Window/CallbackInputWindow.h"

#include "Engine/InputCore/AndroidKeyCode.h"
#include "Engine/Window/NativeWindowEvent.h"

namespace sw
{
    CallbackInputWindow::CallbackInputWindow()
        : GenericWindow{}
        , _inputQueue{}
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
        for ( uint16 slot = 0; slot < kMaxTouchPointerCount; ++slot )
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
        _inputQueue.flush(
            [this]( const PlatformInputEvent& input )
        { dispatchPlatformInput( input ); },
            [this]( WindowTextInputKind kind, const string& text )
        { dispatchTextInput( kind, text ); } );
        return _bShouldClose == SW_FALSE;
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
                    input._keyCode = action._kind == AndroidTextActionKind::BackspaceKey ? AndroidKeyCode::kDel : AndroidKeyCode::kForwardDel;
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
