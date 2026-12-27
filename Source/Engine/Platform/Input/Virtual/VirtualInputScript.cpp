#include "pch.h"

#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Platform/Input/Core/Key.h"

namespace sw
{
    VirtualInputScript::VirtualInputScript()
        : _listEntry{}
        , _listDelayedPress{}
        , _delayedPressFrameIndex{ 0 }
        , _cursor{ 0 }
    {
    }

    void VirtualInputScript::addEvent( uint32 frameIndex, const RawInputEvent& rawEvent )
    {
        (void)insertEvent( frameIndex, rawEvent );
    }

    size_t VirtualInputScript::insertEvent( uint32 frameIndex, const RawInputEvent& rawEvent )
    {
        // 같은 프레임 안의 순서를 지키려면 그 프레임의 마지막 항목 뒤에 넣는다.
        size_t insertIndex = _listEntry.size();
        while ( insertIndex > 0 && _listEntry[insertIndex - 1]._frameIndex > frameIndex )
        {
            --insertIndex;
        }
        VirtualInputScriptEntry entry{};
        entry._frameIndex = frameIndex;
        entry._event      = rawEvent;
        _listEntry.insert( _listEntry.begin() + static_cast<ptrdiff_t>( insertIndex ), entry );
        _cursor = 0;
        return insertIndex;
    }

    bool VirtualInputScript::addSlot( uint32 frameIndex, const InputKey& slot, bool bDown )
    {
        RawInputEvent rawEvent{};
        if ( makeSlotEvent( frameIndex, slot, bDown, rawEvent ) == false )
            return false;
        addEvent( frameIndex, rawEvent );
        return true;
    }

    bool VirtualInputScript::makeSlotEvent( uint32 frameIndex, const InputKey& slot, bool bDown, RawInputEvent& outEvent ) const
    {
        switch ( slot._deviceType )
        {
            case InputDeviceType::Keyboard:
            {
                if ( slot._controlIndex >= static_cast<uint16>( Key::Count ) )
                    return false;
                const Key key = static_cast<Key>( slot._controlIndex );
                outEvent      = bDown ? RawInputEvent::makeKeyDown( key ) : RawInputEvent::makeKeyUp( key );
                return true;
            }
            case InputDeviceType::Mouse:
            {
                if ( slot._controlIndex >= static_cast<uint16>( MouseButton::Count ) )
                    return false;
                const MouseButton button  = static_cast<MouseButton>( slot._controlIndex );
                const int2        pointer = getPointerPosition( frameIndex );
                outEvent                  = bDown ? RawInputEvent::makeMouseButtonDown( button, pointer._x, pointer._y )
                                                  : RawInputEvent::makeMouseButtonUp( button, pointer._x, pointer._y );
                return true;
            }
            case InputDeviceType::Gamepad:
            {
                // 트리거(100, 101)와 스틱은 축이다. `addGamepadAxis` 로 낸다.
                if ( slot._controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
                    return false;
                const GamepadButton button = static_cast<GamepadButton>( slot._controlIndex );
                outEvent                   = bDown ? RawInputEvent::makeGamepadButtonDown( button, slot._deviceIndex ) : RawInputEvent::makeGamepadButtonUp( button, slot._deviceIndex );
                return true;
            }
            case InputDeviceType::Touch:
            {
                if ( slot._controlIndex >= kMaxTouchPointerCount )
                    return false;
                const int2 pointer = getPointerPosition( frameIndex );
                outEvent           = RawInputEvent::makeTouch( bDown ? RawInputEventType::TouchDown : RawInputEventType::TouchUp, slot._controlIndex, pointer._x, pointer._y );
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    bool VirtualInputScript::addTap( uint32 frameIndex, const InputKey& slot, uint32 holdFrameCount )
    {
        RawInputEvent pressEvent{};
        RawInputEvent releaseEvent{};
        if ( makeSlotEvent( frameIndex, slot, true, pressEvent ) == false || makeSlotEvent( frameIndex + holdFrameCount, slot, false, releaseEvent ) == false )
            return false;
        addEvent( frameIndex, pressEvent );
        addSpanEnd( frameIndex + holdFrameCount, releaseEvent, frameIndex );
        return true;
    }

    bool VirtualInputScript::addRepeatedTap( uint32 frameIndex, const InputKey& slot, uint32 holdFrameCount, uint32 count, uint32 intervalFrameCount )
    {
        for ( uint32 pressIndex = 0; pressIndex < count; ++pressIndex )
        {
            const uint32  pressFrame = frameIndex + pressIndex * intervalFrameCount;
            RawInputEvent pressEvent{};
            RawInputEvent releaseEvent{};
            if ( makeSlotEvent( pressFrame, slot, true, pressEvent ) == false || makeSlotEvent( pressFrame + holdFrameCount, slot, false, releaseEvent ) == false )
                return false;
            const size_t pressAt                 = insertEvent( pressFrame, pressEvent );
            _listEntry[pressAt]._firstFrameIndex = frameIndex;
            const size_t endAt                   = insertEvent( pressFrame + holdFrameCount, releaseEvent );
            _listEntry[endAt]._pressFrameIndex   = pressFrame;
            _listEntry[endAt]._firstFrameIndex   = frameIndex;
        }
        return true;
    }

    void VirtualInputScript::addMouseDelta( uint32 frameIndex, float32 deltaX, float32 deltaY )
    {
        addEvent( frameIndex, RawInputEvent::makeMouseRawDelta( deltaX, deltaY ) );
    }

    void VirtualInputScript::addMousePosition( uint32 frameIndex, int32 x, int32 y )
    {
        addEvent( frameIndex, RawInputEvent::makeMouseMove( x, y ) );
    }

    int2 VirtualInputScript::getPointerPosition( uint32 frameIndex ) const
    {
        for ( size_t index = _listEntry.size(); index > 0; --index )
        {
            const VirtualInputScriptEntry& entry = _listEntry[index - 1];
            if ( entry._frameIndex <= frameIndex && entry._event._type == RawInputEventType::MouseMove )
                return int2{ entry._event._payload._mouseData._x, entry._event._payload._mouseData._y };
        }
        return int2{};
    }

    void VirtualInputScript::addGamepadConnection( uint32 frameIndex, uint8 padIndex )
    {
        addEvent( frameIndex, RawInputEvent::makeGamepadConnection( padIndex, true ) );
    }

    void VirtualInputScript::addGamepadAxis( uint32 frameIndex, uint16 axisIndex, float32 value, uint8 padIndex )
    {
        addEvent( frameIndex, RawInputEvent::makeGamepadAxis( axisIndex, value, padIndex ) );
    }

    void VirtualInputScript::addGamepadAxisHold( uint32 startFrameIndex, uint32 holdFrameCount, uint16 axisIndex, float32 value, uint8 padIndex )
    {
        addEvent( startFrameIndex, RawInputEvent::makeGamepadAxis( axisIndex, value, padIndex ) );
        addSpanEnd( startFrameIndex + holdFrameCount, RawInputEvent::makeGamepadAxis( axisIndex, 0.0f, padIndex ), startFrameIndex );
    }

    void VirtualInputScript::addSpanEnd( uint32 frameIndex, const RawInputEvent& rawEvent, uint32 startFrameIndex )
    {
        const size_t endIndex                 = insertEvent( frameIndex, rawEvent );
        _listEntry[endIndex]._pressFrameIndex = startFrameIndex;
        _listEntry[endIndex]._firstFrameIndex = startFrameIndex;
    }

    void VirtualInputScript::delayEventsFrom( uint32 firstFrameIndex, uint32 frameCount )
    {
        // 커서 앞(이미 낸 이벤트)은 프레임이 @p firstFrameIndex 보다 앞이라 닿지 않는다. 이미 시작한 입력의 나머지(떼기 · 되풀이 누름)만 제자리에 두므로,
        // 그 앞에 있던 같은 프레임의 이벤트가 밀려 넘어갈 수 있다 — 민 뒤에 프레임 순서를 다시 맞춘다(같은 프레임은 더한 순서를 지킨다).
        bool bKeptAny = false;
        for ( VirtualInputScriptEntry& entry : _listEntry )
        {
            if ( entry._frameIndex < firstFrameIndex )
                continue;
            if ( entry._firstFrameIndex < firstFrameIndex ) // 시작이 없는 항목은 kNoPress(가장 큰 값)다
            {
                bKeptAny = true;
                continue;
            }
            entry._frameIndex += frameCount;
            if ( entry._pressFrameIndex != VirtualInputScriptEntry::kNoPress )
                entry._pressFrameIndex += frameCount;
            if ( entry._firstFrameIndex != VirtualInputScriptEntry::kNoPress )
                entry._firstFrameIndex += frameCount;
        }
        if ( bKeptAny )
        {
            // 밀린 누르기가 제자리에 남은 떼기와 같은 프레임에 닿으면 떼기가 먼저다(뒤바뀌면 새로 누른 키를 곧바로 뗀다).
            VectorUtil::sort<SortStability::Stable>( _listEntry, [firstFrameIndex]( const VirtualInputScriptEntry& lhs, const VirtualInputScriptEntry& rhs )
            {
                if ( lhs._frameIndex != rhs._frameIndex )
                    return lhs._frameIndex < rhs._frameIndex;
                const bool bLeftKept  = firstFrameIndex <= lhs._frameIndex && lhs._firstFrameIndex < firstFrameIndex;
                const bool bRightKept = firstFrameIndex <= rhs._frameIndex && rhs._firstFrameIndex < firstFrameIndex;
                return bLeftKept && bRightKept == false;
            } );
        }
    }

    bool VirtualInputScript::isHeldByLaterSpan( size_t endIndex ) const
    {
        const VirtualInputScriptEntry& end = _listEntry[endIndex];
        if ( end._pressFrameIndex == VirtualInputScriptEntry::kNoPress )
            return false;
        for ( size_t index = endIndex + 1; index < _listEntry.size(); ++index )
        {
            const VirtualInputScriptEntry& later = _listEntry[index];
            if ( later._pressFrameIndex < end._frameIndex && later._event.isSameControl( end._event ) )
                return true;
        }
        return false;
    }

    const VirtualInputScriptEntry* VirtualInputScript::findSpanEnd( size_t startIndex ) const
    {
        const VirtualInputScriptEntry& start = _listEntry[startIndex];
        if ( start._pressFrameIndex != VirtualInputScriptEntry::kNoPress || start._event._type == RawInputEventType::TouchMove )
            return nullptr;
        for ( size_t index = startIndex + 1; index < _listEntry.size(); ++index )
        {
            const VirtualInputScriptEntry& later = _listEntry[index];
            if ( later._pressFrameIndex == start._frameIndex && later._event.isSameControl( start._event ) )
                return &later;
        }
        return nullptr;
    }

    const VirtualInputScriptEntry* VirtualInputScript::findEarlierHold( size_t startIndex ) const
    {
        const VirtualInputScriptEntry& start = _listEntry[startIndex];
        for ( size_t index = startIndex + 1; index < _listEntry.size(); ++index )
        {
            const VirtualInputScriptEntry& later = _listEntry[index];
            if ( later._pressFrameIndex < start._frameIndex && later._event.isSameControl( start._event ) )
                return &later;
        }
        return nullptr;
    }

    void VirtualInputScript::clear()
    {
        _listEntry.clear();
        _listDelayedPress.clear();
        _cursor = 0;
    }

    void VirtualInputScript::emitFrame( uint32 frameIndex, vector<RawInputEvent>& outListEvent )
    {
        // 프레임 번호가 되돌아갔으면(뗐다가 다시 붙인 경우) 처음부터 찾는다.
        const bool bFrameRewound = 0 < _cursor && _cursor <= _listEntry.size() && _listEntry[_cursor - 1]._frameIndex >= frameIndex;
        if ( bFrameRewound )
            _cursor = 0;
        while ( _cursor < _listEntry.size() && _listEntry[_cursor]._frameIndex < frameIndex )
        {
            ++_cursor;
        }
        if ( _delayedPressFrameIndex == frameIndex ) // 다른 원천에 덮여 그 프레임을 건너뛰었으면 그때의 누름도 버린다
            outListEvent.insert( outListEvent.end(), _listDelayedPress.begin(), _listDelayedPress.end() );
        _listDelayedPress.clear();
        while ( _cursor < _listEntry.size() && _listEntry[_cursor]._frameIndex == frameIndex )
        {
            const VirtualInputScriptEntry& entry = _listEntry[_cursor];
            const VirtualInputScriptEntry* pEnd  = findSpanEnd( _cursor );
            const VirtualInputScriptEntry* pHeld = pEnd != nullptr ? findEarlierHold( _cursor ) : nullptr;
            if ( pHeld != nullptr )
                outListEvent.push_back( pHeld->_event );
            if ( pHeld != nullptr && frameIndex + 1 < pEnd->_frameIndex )
            {
                _listDelayedPress.push_back( entry._event );
                _delayedPressFrameIndex = frameIndex + 1;
            }
            else if ( isHeldByLaterSpan( _cursor ) == false ) // 한 프레임 안에 끝나는 탭은 떼자마자 누른다
            {
                outListEvent.push_back( entry._event );
            }
            ++_cursor;
        }
    }

    bool VirtualInputScript::isFinished( uint32 frameIndex ) const
    {
        return _listEntry.empty() || _listEntry.back()._frameIndex < frameIndex;
    }

    bool VirtualInputScript::hasHeldControlAtEnd() const
    {
        // 컨트롤마다 마지막 이벤트가 끝 상태다 — 뒤에 같은 컨트롤의 이벤트가 없는 "쥠" 이 하나라도 있으면 쥔 채 끝난다.
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            const RawInputEvent& event = _listEntry[index]._event;
            if ( event.isControlHeldAfter() == false )
                continue;
            bool bFollowed = false;
            for ( size_t laterIndex = index + 1; laterIndex < _listEntry.size() && bFollowed == false; ++laterIndex )
            {
                bFollowed = _listEntry[laterIndex]._event.isSameControl( event );
            }
            if ( bFollowed == false )
                return true;
        }
        return false;
    }
} // namespace sw
