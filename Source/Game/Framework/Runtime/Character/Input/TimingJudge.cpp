#include "pch.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    void TimingJudge::setWindows( const vector<TimingWindow>& listWindow )
    {
        _listWindow = listWindow;
        VectorUtil::sort<SortStability::Stable>( _listWindow, []( const TimingWindow& lhs, const TimingWindow& rhs )
        {
            return lhs._earlyWidthSeconds + lhs._lateWidthSeconds < rhs._earlyWidthSeconds + rhs._lateWidthSeconds;
        } );
    }

    bool TimingJudge::load( const XMLNode& node, ValidationContext& context, bool ( *pfnHandRead )( const utf8* pName ) )
    {
        // 적지 않은 칸은 TimingWindow 의 초기값이다.
        // 깨진 값 · 음수 폭은 오류이고 창 표를 바꾸지 않는다(자르지 않는다).
        const auto readWindow = [&]( const XMLNode& child )
        { return XMLFields::readProperties<TimingWindow>( child, context, {}, pfnHandRead ); };
        vector<TimingWindow> listWindow;
        const bool           bRead  = GameDataXML::readChildrenInto( node, "Window", listWindow, readWindow );
        const bool           bValid = bRead;
        if ( bValid )
            setWindows( listWindow );
        return bValid;
    }

    bool TimingJudge::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        const bool        bLoaded = XMLReadUtil::parseRootOrWarn( doc, xmlText, context, "TimingWindows", root ) && load( root, context ) && _listWindow.empty() == false;
        (void)context.report();
        return bLoaded;
    }

    TimingResult TimingJudge::judge( float32 targetTime, float32 pressTime ) const
    {
        TimingResult result;
        result._offset = pressTime - _offset - targetTime;
        for ( const TimingWindow& window : _listWindow )
        {
            const bool bInside = result._offset < 0.0f ? -result._offset <= window._earlyWidthSeconds.toSecondsFloat32() * _scale : result._offset <= window._lateWidthSeconds.toSecondsFloat32() * _scale;
            if ( bInside )
            {
                result._pWindow = &window;
                break;
            }
        }
        return result;
    }

    bool TimingJudge::hasExpired( float32 targetTime, float32 now ) const
    {
        // 창은 두 폭의 합으로 줄 세웠다. 이른 쪽 · 늦은 쪽을 따로 둔 창이면 맨 뒤 창의 늦은 폭이 가장 넓지 않을 수 있어 한 쪽씩 가장 넓은 것을 본다.
        Duration widestLate = Duration::zero();
        for ( const TimingWindow& window : _listWindow )
        {
            widestLate = MathUtil::max( widestLate, window._lateWidthSeconds );
        }
        return now - _offset - targetTime > widestLate.toSecondsFloat32() * _scale;
    }

    float32 TimingJudge::getEarliestWidth() const
    {
        Duration widestEarly = Duration::zero();
        for ( const TimingWindow& window : _listWindow )
        {
            widestEarly = MathUtil::max( widestEarly, window._earlyWidthSeconds );
        }
        return widestEarly.toSecondsFloat32() * _scale;
    }
} // namespace sw
