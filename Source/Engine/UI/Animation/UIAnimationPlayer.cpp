#include "pch.h"

#include "Engine/UI/Animation/UIAnimationPlayer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct UIAnimationPlayerInternal
        {
            /** @brief 이보다 짧은 길이는 0 으로 본다(한 번에 끝). */
            static constexpr Duration kMinDuration = Duration::fromMicroseconds( 10 );
            /** @brief 한 틱에 넘길 수 있는 반복 횟수입니다. 아주 긴 프레임이 짧은 반복 애니메이션을 끝없이 돌리지 않게 합니다. */
            static constexpr uint32 kMaxPassesPerTick = 64;
        };
    } // namespace
} // namespace sw

namespace sw
{
    UIAnimationPlayer::UIAnimationPlayer( WidgetTree& tree )
        : _listAnimation{}
        , _listActive{}
        , _listTween{}
        , _listPendingEvent{}
        , _pTree{ &tree }
    {
    }

    UIAnimationPlayer::~UIAnimationPlayer() = default;

    void UIAnimationPlayer::setAnimations( vector<UIAnimation> listAnimation )
    {
        _listActive.clear();
        _listAnimation = std::move( listAnimation );
    }

    const UIAnimation* UIAnimationPlayer::findAnimation( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&UIAnimation::_name>( _listAnimation, name );
    }

    void UIAnimationPlayer::reverse( const hashed_string& name )
    {
        ActiveAnimation* const pActive = VectorUtil::findBy<&ActiveAnimation::_name>( _listActive, name );
        if ( pActive == nullptr )
        {
            (void)play( name, 1.0f, 1, PlayDirection::Reverse );
            return;
        }
        pActive->_direction = pActive->_direction == PlayDirection::Forward ? PlayDirection::Reverse : PlayDirection::Forward;
    }

    void UIAnimationPlayer::stop( const hashed_string& name )
    {
        VectorUtil::removeSingleBy<&ActiveAnimation::_name>( _listActive, name );
    }

    void UIAnimationPlayer::stopAll()
    {
        _listActive.clear();
        _listTween.clear();
    }

    bool UIAnimationPlayer::isPlaying( const hashed_string& name ) const
    {
        return VectorUtil::containsBy<&ActiveAnimation::_name>( _listActive, name );
    }

    const UIAnimation* UIAnimationPlayer::findAnimationOrWarn( const hashed_string& name ) const
    {
        const UIAnimation* pAnimation = findAnimation( name );
        if ( pAnimation == nullptr )
            SW_LOG_WARNING_ID( "UIAnimationPlayer.AnimationNotScreen", "[UI] Animation '%#' is not in this screen", name.c_str() );
        return pAnimation;
    }

    bool UIAnimationPlayer::play( const hashed_string& name, float32 speed, uint32 loopCount, PlayDirection direction )
    {
        const UIAnimation* pAnimation = findAnimationOrWarn( name );
        if ( pAnimation == nullptr )
            return false;
        stop( name );
        ActiveAnimation active = makeActive( *pAnimation, speed, loopCount, direction );

        // 움직임 줄이기이거나 길이가 0 이면 끝 값을 바로 쓰고 이벤트를 모두 보낸다(닫기 애니메이션의 명령도 그대로 간다).
        if ( gv_uiReduceMotion || active._endTime < UIAnimationPlayerInternal::kMinDuration.toSecondsFloat32() ) // 클립 끝 시각이 float 초라 견주는 자리에서 한 번 되돌린다
        {
            const float32 end = direction == PlayDirection::Reverse ? 0.0f : active._endTime;
            fireEvents( active, active._time, end, true );
            active._time = end;
            applyAnimation( active );
            dispatchPendingEvents();
            return true;
        }
        applyAnimation( active );
        _listActive.push_back( std::move( active ) );
        return true;
    }

    UIAnimationPlayer::ActiveAnimation UIAnimationPlayer::makeActive( const UIAnimation& animation, float32 speed, uint32 loopCount, PlayDirection direction ) const
    {
        ActiveAnimation active{};
        active._name           = animation._name;
        active._animationIndex = static_cast<uint32>( &animation - _listAnimation.data() );
        active._endTime        = animation.computeDuration().toSecondsFloat32();
        active._speed          = speed > 0.0f ? speed : 1.0f;
        active._remainingLoops = loopCount;
        active._direction      = direction;
        active._time           = direction == PlayDirection::Reverse ? active._endTime : 0.0f;
        for ( const UIAnimationTrack& track : animation._listTrack )
        {
            ResolvedTrack resolved{};
            if ( resolveTrack( animation, track, resolved ) )
                active._listTrack.push_back( std::move( resolved ) );
        }
        return active;
    }

    bool UIAnimationPlayer::seek( const hashed_string& name, float32 time )
    {
        ActiveAnimation* pActive = VectorUtil::findBy<&ActiveAnimation::_name>( _listActive, name );
        if ( pActive == nullptr )
        {
            const UIAnimation* pAnimation = findAnimationOrWarn( name );
            if ( pAnimation == nullptr )
                return false;
            _listActive.push_back( makeActive( *pAnimation, 1.0f, 1, PlayDirection::Forward ) );
            pActive = &_listActive.back();
        }
        pActive->_time    = MathUtil::clamp( time, 0.0f, pActive->_endTime );
        pActive->_bPaused = SW_TRUE;
        applyAnimation( *pActive );
        return true;
    }

    void UIAnimationPlayer::setPaused( const hashed_string& name, bool bPaused )
    {
        ActiveAnimation* const pActive = VectorUtil::findBy<&ActiveAnimation::_name>( _listActive, name );
        if ( pActive != nullptr )
            pActive->_bPaused = bPaused;
    }

    bool UIAnimationPlayer::getPlaybackTime( const hashed_string& name, float32& outTime, float32& outDuration ) const
    {
        const ActiveAnimation* const pActive = VectorUtil::findBy<&ActiveAnimation::_name>( _listActive, name );
        if ( pActive == nullptr )
            return false;
        outTime     = pActive->_time;
        outDuration = pActive->_endTime;
        return true;
    }

    bool UIAnimationPlayer::resolveTrack( const UIAnimation& animation, const UIAnimationTrack& track, ResolvedTrack& outTrack ) const
    {
        Widget* pWidget = _pTree->findWidgetByName( track._widget );
        if ( pWidget == nullptr )
        {
            SW_LOG_ERROR_ID( "UIAnimationPlayer.AnimationNoWidgetNamed", "[UI] Animation '%#': no widget named '%#' — the track is skipped", animation._name.c_str(), track._widget.c_str() );
            return false;
        }
        const expected<void> resolved = UIAnimatedProperty::resolve( *pWidget->getTypeInfo(), track._property, outTrack._property );
        if ( resolved.has_value() == false )
        {
            SW_LOG_WARNING_ID( "UIAnimationPlayer.AnimationTrackSkipped", "[UI] Animation '%#': %# — the track is skipped", animation._name.c_str(), resolved.error() );
            return false;
        }
        // 곡선 위 사건은 실수 성분을 본다. 볼 성분이 없는 트랙의 사건은 조용히 안 보내지 않고 트랙째 뺀다(문서가 틀렸다는 뜻이다).
        for ( const UIAnimationCurveEvent& curveEvent : track._listCurveEvent )
        {
            const bool bComponentExists = outTrack._property._kind == UIAnimatedValueKind::Float && 0 <= curveEvent._component &&
                                          curveEvent._component < static_cast<int32>( outTrack._property._componentCount );
            if ( bComponentExists == false )
            {
                SW_LOG_WARNING_ID( "UIAnimationPlayer.AnimationCurveEventNeeds", "[UI] Animation '%#': curve event '%#' on '%#.%#' needs float component %# — the track is skipped", animation._name.c_str(),
                                   curveEvent._command.c_str(), track._widget.c_str(), track._property.c_str(), curveEvent._component );
                return false;
            }
        }
        outTrack._listValue.resize( track._listKey.size() );
        for ( size_t index = 0; index < track._listKey.size(); ++index )
        {
            const UIAnimationKey& key = track._listKey[index];
            if ( index > 0 && key._time < track._listKey[index - 1]._time )
            {
                SW_LOG_WARNING_ID( "UIAnimationPlayer.AnimationKeysNotTime", "[UI] Animation '%#': keys of '%#.%#' are not in time order — the track is skipped", animation._name.c_str(), track._widget.c_str(),
                                   track._property.c_str() );
                return false;
            }
            if ( outTrack._property.parseValue( key._value, outTrack._listValue[index] ) == false )
            {
                SW_LOG_WARNING_ID( "UIAnimationPlayer.AnimationKeyValueCannot", "[UI] Animation '%#': key value '%#' cannot be read as '%#.%#' — the track is skipped", animation._name.c_str(), key._value.c_str(),
                                   track._widget.c_str(), track._property.c_str() );
                return false;
            }
        }
        outTrack._pTrack = &track;
        outTrack._widget = pWidget->getID();
        return track._listKey.empty() == false;
    }

    bool UIAnimationPlayer::tween( const WidgetID& widget, string_view propertyPath, string_view endValue, Duration duration, BlendCurve curve )
    {
        Widget* pWidget = _pTree->findWidgetByID( widget );
        if ( pWidget == nullptr )
        {
            SW_LOG_WARNING_ID( "UIAnimationPlayer.TweenWidgetNotTree", "[UI] Tween of '%#': widget %# is not in this tree", string( propertyPath ).c_str(), widget.getKey() );
            return false;
        }
        ActiveTween          tween{};
        const expected<void> resolved = UIAnimatedProperty::resolve( *pWidget->getTypeInfo(), propertyPath, tween._property );
        if ( resolved.has_value() == false )
        {
            SW_LOG_WARNING_ID( "UIAnimationPlayer.Tween", "[UI] Tween: %#", resolved.error() );
            return false;
        }
        if ( tween._property.parseValue( endValue, tween._to ) == false )
        {
            SW_LOG_WARNING_ID( "UIAnimationPlayer.TweenCannotRead", "[UI] Tween: '%#' cannot be read as '%#'", string( endValue ).c_str(), string( propertyPath ).c_str() );
            return false;
        }
        // 같은 위젯과 경로의 기존 트윈은 지금 값에서 새 끝값으로 대체한다.
        VectorUtil::removeIf( _listTween, [&widget, propertyPath]( const ActiveTween& active )
        { return active._widget == widget && active._path == propertyPath; } );
        if ( gv_uiReduceMotion || duration < UIAnimationPlayerInternal::kMinDuration )
        {
            (void)tween._property.writeValue( *pWidget, tween._to ); // false 는 값이 같거나 경로가 사라진 경우이므로 쓸 것이 없다
            return true;
        }
        tween._from     = tween._property.readValue( *pWidget );
        tween._path     = string( propertyPath );
        tween._duration = duration;
        tween._widget   = widget;
        tween._curve    = curve;
        _listTween.push_back( std::move( tween ) );
        return true;
    }

    void UIAnimationPlayer::update( float32 deltaSeconds )
    {
        // 재생 중에 움직임 줄이기를 켜면 남은 것은 모두 끝으로 간다(반복도 이번 바퀴에서 끝).
        const bool    bReduceMotion = gv_uiReduceMotion;
        const float32 step          = bReduceMotion ? 0.0f : MathUtil::max( 0.0f, deltaSeconds );
        // 끝난 것은 표시만 해 두고 목록에서는 한 번에 지운다(한 프레임에 여럿이 끝나도 뒤 원소를 한 번만 옮긴다). 남은 원소의 순서는 지킨다 —
        // 같은 속성을 쓰는 애니메이션은 목록 순서대로 써서 뒤의 것이 이기기 때문이다.
        for ( ActiveAnimation& active : _listActive )
        {
            bool bFinished{ true };
            if ( active._bPaused && bReduceMotion == false )
            {
                bFinished = false; // 멈춘 애니메이션(시간 막대)은 시간이 가지 않고 값만 유지한다
            }
            else if ( bReduceMotion )
            {
                const float32 end = active._direction == PlayDirection::Reverse ? 0.0f : active._endTime;
                fireEvents( active, active._time, end, true );
                active._time = end;
            }
            else
            {
                bFinished = advance( active, step );
            }
            applyAnimation( active );
            active._bFinished = bFinished;
        }
        VectorUtil::removeIf( _listActive, []( const ActiveAnimation& active )
        { return active._bFinished; } );
        for ( ActiveTween& tween : _listTween )
        {
            Widget* pWidget = _pTree->findWidgetByID( tween._widget );
            tween._elapsed += step;
            const float32 durationSeconds = tween._duration.toSecondsFloat32(); // 누적기 _elapsed 가 float 라 견주는 자리에서 한 번 되돌린다
            const bool    bFinished       = pWidget == nullptr || bReduceMotion || tween._elapsed >= durationSeconds;
            if ( pWidget != nullptr )
            {
                const float32 progress = bFinished ? 1.0f : tween._elapsed / durationSeconds;
                const bool    bEased   = bFinished == false && tween._property._kind == UIAnimatedValueKind::Float;
                const float32 weight   = bEased ? evaluateUICurve( tween._curve, progress ) : progress;
                // false 는 값이 같거나 경로가 사라진 경우이므로 쓸 것이 없다
                (void)tween._property.writeValue( *pWidget, UIAnimatedValue::blend( tween._from, tween._to, weight, tween._property._componentCount ) );
            }
            tween._bFinished = bFinished;
        }
        VectorUtil::removeIf( _listTween, []( const ActiveTween& tween )
        { return tween._bFinished; } );
        // 이벤트는 진행이 끝난 뒤 보낸다. 명령 처리가 애니메이션을 재생하거나 화면을 닫아도 위 목록을 건드리지 않게 하기 위해서다.
        dispatchPendingEvents();
    }

    bool UIAnimationPlayer::advance( ActiveAnimation& active, float32 deltaSeconds )
    {
        float32 remaining = deltaSeconds * active._speed;
        for ( uint32 pass = 0; pass < UIAnimationPlayerInternal::kMaxPassesPerTick; ++pass )
        {
            if ( active._direction == PlayDirection::Forward )
            {
                const float32 target = active._time + remaining;
                if ( target < active._endTime )
                {
                    fireEvents( active, active._time, target, false );
                    active._time = target;
                    return false;
                }
                fireEvents( active, active._time, active._endTime, true );
                remaining    = target - active._endTime;
                active._time = active._endTime;
            }
            else
            {
                const float32 target = active._time - remaining;
                if ( target > 0.0f )
                {
                    fireEvents( active, active._time, target, false );
                    active._time = target;
                    return false;
                }
                fireEvents( active, active._time, 0.0f, true );
                remaining    = -target;
                active._time = 0.0f;
            }
            // 한 바퀴 끝.
            if ( active._remainingLoops == 1 )
                return true;
            if ( active._remainingLoops > 1 )
                --active._remainingLoops;
            active._time = active._direction == PlayDirection::Reverse ? active._endTime : 0.0f;
        }
        return false;
    }

    void UIAnimationPlayer::applyAnimation( const ActiveAnimation& active ) const
    {
        for ( const ResolvedTrack& track : active._listTrack )
        {
            Widget* pWidget = _pTree->findWidgetByID( track._widget );
            if ( pWidget != nullptr )
                (void)track._property.writeValue( *pWidget, evaluateTrack( track, active._time ) ); // false 는 값이 같거나 경로가 사라진 경우이므로 쓸 것이 없다
        }
    }

    void UIAnimationPlayer::fireEvents( const ActiveAnimation& active, float32 from, float32 to, bool bIncludeEnd )
    {
        const UIAnimation& animation = _listAnimation[active._animationIndex];
        const size_t       first     = _listPendingEvent.size();
        for ( const UIAnimationEvent& event : animation._listEvent )
        {
            const bool bInside = from <= to ? ( event._time >= from && ( event._time < to || ( bIncludeEnd && event._time <= to ) ) )
                                            : ( event._time <= from && ( event._time > to || ( bIncludeEnd && event._time >= to ) ) );
            if ( bInside )
                _listPendingEvent.push_back( PendingEvent{ event._command, event._time } );
        }
        for ( const ResolvedTrack& track : active._listTrack )
        {
            if ( track._pTrack->_listCurveEvent.empty() == false )
                fireCurveEvents( track, from, to );
        }
        // 지나간 순서대로(거꾸로 재생이면 늦은 것부터).
        const bool bForward = from <= to;
        VectorUtil::sortRange<SortStability::Stable>( _listPendingEvent.begin() + static_cast<ptrdiff_t>( first ), _listPendingEvent.end(),
                                                      [bForward]( const PendingEvent& lhs, const PendingEvent& rhs )
        { return bForward ? lhs._time < rhs._time : lhs._time > rhs._time; } );
    }

    void UIAnimationPlayer::fireCurveEvents( const ResolvedTrack& track, float32 from, float32 to )
    {
        const vector<UIAnimationKey>& listKey  = track._pTrack->_listKey;
        const bool                    bForward = from <= to;
        float32                       previousTime{ from };
        UIAnimatedValue               previousValue = evaluateTrack( track, from );
        // 한 구간(@p time 까지)에서 임계값을 지난 사건을 둡니다. 키 사이 곡선은 한 방향이라 두 끝 값만 보면 되고, 지난 시각은 두 끝 사이를 선형으로 나눠 정렬에 쓴다.
        const auto appendSegmentEvents = [&]( float32 time )
        {
            const UIAnimatedValue value = evaluateTrack( track, time );
            for ( const UIAnimationCurveEvent& curveEvent : track._pTrack->_listCurveEvent )
            {
                const float32 before   = previousValue._arrComponent[curveEvent._component];
                const float32 after    = value._arrComponent[curveEvent._component];
                const float32 limit    = curveEvent._threshold;
                const bool    bRising  = before < limit && after >= limit;
                const bool    bFalling = before > limit && after <= limit;
                const bool    bCrossed = ( curveEvent._crossing == UICurveCrossing::Rising && bRising ) || ( curveEvent._crossing == UICurveCrossing::Falling && bFalling ) ||
                                      ( curveEvent._crossing == UICurveCrossing::Either && ( bRising || bFalling ) );
                if ( bCrossed == false )
                    continue;
                const float32 crossedTime = previousTime + ( time - previousTime ) * ( ( limit - before ) / ( after - before ) ); // 지났으면 after != before 다
                _listPendingEvent.push_back( PendingEvent{ curveEvent._command, crossedTime } );
            }
            previousTime  = time;
            previousValue = value;
        };
        if ( bForward )
        {
            for ( const UIAnimationKey& key : listKey )
            {
                if ( from < key._time && key._time < to )
                    appendSegmentEvents( key._time );
            }
        }
        else
        {
            for ( size_t index = listKey.size(); index > 0; --index )
            {
                const float32 keyTime = listKey[index - 1]._time;
                if ( keyTime < from && keyTime > to )
                    appendSegmentEvents( keyTime );
            }
        }
        appendSegmentEvents( to );
    }

    void UIAnimationPlayer::dispatchPendingEvents()
    {
        if ( _listPendingEvent.empty() )
            return;
        vector<PendingEvent> listEvent;
        listEvent.swap( _listPendingEvent );
        UIScreen* pScreen = _pTree->getScreen();
        Widget*   pRoot   = _pTree->getRoot();
        if ( pScreen == nullptr || pRoot == nullptr )
            return;
        for ( const PendingEvent& event : listEvent )
        {
            pScreen->dispatchCommand( event._command, *pRoot );
        }
        // 명령이 재생해 새로 쌓은 이벤트가 없을 때만 용량을 멤버로 돌려준다(있으면 그 목록이 다음 호출 몫이다).
        listEvent.clear();
        if ( _listPendingEvent.empty() )
            _listPendingEvent.swap( listEvent );
    }

    UIAnimatedValue UIAnimationPlayer::evaluateTrack( const ResolvedTrack& track, float32 time )
    {
        const vector<UIAnimationKey>& listKey = track._pTrack->_listKey;
        if ( time <= listKey.front()._time )
            return track._listValue.front();
        for ( size_t index = 1; index < listKey.size(); ++index )
        {
            const UIAnimationKey& next = listKey[index];
            if ( time >= next._time )
                continue;
            const UIAnimationKey& previous = listKey[index - 1];
            const float32         span     = next._time - previous._time;
            const float32         progress = span > 0.0f ? ( time - previous._time ) / span : 1.0f;
            const float32         weight   = track._property._kind == UIAnimatedValueKind::Float ? evaluateUICurve( next._curve, progress ) : progress;
            return UIAnimatedValue::blend( track._listValue[index - 1], track._listValue[index], weight, track._property._componentCount );
        }
        return track._listValue.back();
    }
} // namespace sw
