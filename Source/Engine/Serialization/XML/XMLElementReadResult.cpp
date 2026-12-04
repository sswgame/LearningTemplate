#include "pch.h"

#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Core/String/StringBuilder.h"

namespace sw
{
    void XMLElementReadResult::reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node )
    {
        StringBuilder<constant::buffer::kMax256> message;
        message.appendFormat( "<%#> has unknown element <%#>", parent.getName(), node.getName() );
        source.addError( context, "Xml.UnknownElement", node, message.view() );
    }

    void XMLElementReadResult::reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node )
    {
        StringBuilder<constant::buffer::kMax256> message;
        message.appendFormat( "<%#> has <%#> more than once", parent.getName(), node.getName() );
        source.addError( context, "Xml.RepeatedElement", node, message.view() );
    }
} // namespace sw
