#include "pch.h"

#include "Engine/Graphics/RHI/RHIFormatInfo.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    const utf8* RHIFormatInfo::getName( RHIFormat format )
    {
        return getEnumName( format );
    }
} // namespace sw
