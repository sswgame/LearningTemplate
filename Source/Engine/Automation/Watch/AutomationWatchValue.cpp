#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatchValue.h"

#include "Core/Foundation/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Reflection/EnumNameCache.h"

namespace sw
{
    void AutomationWatchValue::setEnumValue( const hashed_string& enumTypeFqn, int64 value )
    {
        const utf8* pName = findEnumName( enumTypeFqn, value );
        if ( pName != nullptr )
        {
            setText( pName );
            return;
        }
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "%# value %# has no ENUM() name", enumTypeFqn.view(), value );
        setText( text.view() );
    }
} // namespace sw
