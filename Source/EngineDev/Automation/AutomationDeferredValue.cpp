#include "pch.h"

#include "EngineDev/Automation/AutomationDeferredValue.h"

namespace sw
{
    shared_ptr<AutomationDeferredValue> AutomationDeferredValue::create()
    {
        return make_shared<AutomationDeferredValue>();
    }
} // namespace sw
