#include "pch.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"

#include <algorithm>

namespace sw
{
    SW_SERIALIZE_POST_READ( sw::TimingJudge, TimingJudge, &sw::TimingJudge::sortWindows );

    void TimingJudge::setWindows( const vector<TimingWindow>& listWindow )
    {
        _listWindow = listWindow;
        sortWindows();
    }

    void TimingJudge::sortWindows()
    {
        VectorUtil::sort<SortStability::Stable>( _listWindow, []( const TimingWindow& lhs, const TimingWindow& rhs )
        {
            return lhs._earlyWidth + lhs._lateWidth < rhs._earlyWidth + rhs._lateWidth;
        } );
        // 창은 두 폭의 합으로 줄 세웠다. 이른 쪽 · 늦은 쪽을 따로 둔 창이면 맨 뒤 창의 폭이 가장 넓지 않을 수 있어 한 쪽씩 가장 넓은 것을 본다.
        _widestEarly = Duration::zero();
        _widestLate  = Duration::zero();
        for ( const TimingWindow& window : _listWindow )
        {
            _widestEarly = MathUtil::max( _widestEarly, window._earlyWidth );
            _widestLate  = MathUtil::max( _widestLate, window._lateWidth );
        }
    }

    TimingJudge::Result TimingJudge::judge( float32 targetTime, float32 pressTime ) const
    {
        Result result;
        result._offset = pressTime - targetTime;
        for ( const TimingWindow& window : _listWindow )
        {
            const bool bInside = result._offset < 0.0f ? -result._offset <= window._earlyWidth.toSecondsFloat32() : result._offset <= window._lateWidth.toSecondsFloat32();
            if ( bInside )
            {
                result._pWindow = &window;
                break;
            }
        }
        return result;
    }

    float32 TimingJudge::computeExpiryTime( float32 targetTime ) const
    {
        return targetTime + _widestLate.toSecondsFloat32();
    }

    bool TimingJudge::hasExpired( float32 targetTime, float32 now ) const
    {
        return now > computeExpiryTime( targetTime );
    }

    float32 TimingJudge::getEarliestWidth() const
    {
        return _widestEarly.toSecondsFloat32();
    }
} // namespace sw
