#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void AutomationWatchValue::setEnumValue( const hashed_string& enumTypeFullyQualifiedName, int64 value )
    {
        const utf8* pName = EnumNameCache::findEnumName( enumTypeFullyQualifiedName, value );
        if ( pName != nullptr )
        {
            setText( pName );
            return;
        }
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "%# value %# has no ENUM() name", enumTypeFullyQualifiedName.view(), value );
        setText( text.view() );
    }
} // namespace sw
