#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationDeferredValue.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    shared_ptr<AutomationDeferredValue> AutomationDeferredValue::create()
    {
        return make_shared<AutomationDeferredValue>();
    }

    void AutomationDeferredValue::publish( float64 value )
    {
        if ( MathUtil::isFinite( value ) == false )
        {
            abandon();
            return;
        }
        _result.getValueToFill() = value;
        _result.publish( AsyncLoadState::Ready );
    }

    AsyncLoadState AutomationDeferredValue::findValue( float64& outValue ) const
    {
        const AsyncLoadState state = _result.getState();
        if ( state == AsyncLoadState::Ready )
            outValue = _result.getValue();
        return state;
    }
} // namespace sw
