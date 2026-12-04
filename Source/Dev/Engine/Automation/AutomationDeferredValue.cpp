#include "pch.h"

#include "Dev/Engine/Automation/AutomationDeferredValue.h"

namespace sw
{
    shared_ptr<AutomationDeferredValue> AutomationDeferredValue::create()
    {
        return make_shared<AutomationDeferredValue>();
    }
} // namespace sw
