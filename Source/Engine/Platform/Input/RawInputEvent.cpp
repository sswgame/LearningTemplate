#include "pch.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    const RawInputEventTypeInfo* RawInputEventTypeInfo::find( RawInputEventType type )
    {
        return type < RawInputEventType::Count ? &EnumNameCache::getEnumData<RawInputEventTypeInfo>( type ) : nullptr;
    }

    const SelectionModeInfo& SelectionModeInfo::get( SelectionMode mode )
    {
        return EnumNameCache::getEnumData<SelectionModeInfo>( mode );
    }
} // namespace sw
