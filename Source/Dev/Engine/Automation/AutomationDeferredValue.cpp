#include "pch.h"

#include "Dev/Engine/Automation/AutomationDeferredValue.h"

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
        _slot.getValueToFill() = value;
        _slot.publish( AsyncLoadState::Ready );
    }
} // namespace sw
