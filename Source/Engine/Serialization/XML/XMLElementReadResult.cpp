#include "pch.h"

#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    void XMLElementReadResult::reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node )
    {
        StringBuilder<constant::buffer::kMax256> message;
        message.appendFormat( "<%#> has unknown element <%#>", parent.getName(), node.getName() );
        source.addError( context, "Xml.UnknownElement", node, message.view() );
    }

    void XMLElementReadResult::reportUnknownRoot( ValidationContext& context, const XMLSourceText& source, const XMLNode& node )
    {
        StringBuilder<constant::buffer::kMax256> message;
        message.appendFormat( "unknown element <%#>", node.getName() );
        source.addError( context, "Xml.UnknownElement", node, message.view() );
    }

    void XMLElementReadResult::reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& first, const XMLNode& second )
    {
        StringBuilder<constant::buffer::kMax256> message;
        if ( XMLNode::isSameName( first.getName(), second.getName() ) )
            message.appendFormat( "<%#> has <%#> more than once", parent.getName(), second.getName() );
        else
            message.appendFormat( "<%#> has both <%#> and <%#> where only one is allowed", parent.getName(), first.getName(), second.getName() );
        source.addError( context, "Xml.RepeatedElement", second, message.view() );
    }

    void XMLElementReadResult::reportMissing( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const utf8* pName )
    {
        StringBuilder<constant::buffer::kMax256> message;
        message.appendFormat( "<%#> needs one <%#>", parent.getName(), pName != nullptr ? pName : "?" );
        source.addError( context, "Xml.RequiredElementMissing", parent, message.view() );
    }
} // namespace sw
