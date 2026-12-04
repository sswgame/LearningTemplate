#include "pch.h"

#include "Engine/Serialization/XML/XMLElementReadResult.h"

namespace sw
{
    void XMLElementReadResult::reportRepeated( ValidationContext& context, const utf8* pParentName, const utf8* pName )
    {
        context.addError( "Xml.RepeatedElement", "<%#> has <%#> more than once", pParentName, pName );
    }
} // namespace sw
