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
        _value = value;
        _state.store( static_cast<uint8>( State::Ready ), std::memory_order_release );
    }
} // namespace sw
