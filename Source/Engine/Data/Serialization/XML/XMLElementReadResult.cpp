#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    XMLElementReadResult XMLElementReadResult::makeStarted( const ValidationContext& context )
    {
        return XMLElementReadResult{ 0, 0, context.getErrorCount() };
    }

    void XMLElementReadResult::relayTo( ValidationContext& context ) const
    {
        if ( isClean() == false && context.getErrorCount() <= _errorCountBefore )
            context.addError( "Xml.ElementReadFailed", "원소 %# 개를 읽지 못했는데 까닭이 적히지 않았다", _failedCount );
    }

    void XMLElementReadResult::reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node, string_view hint )
    {
        (void)source.addErrorFormat( context, "Xml.UnknownElement", node, "<%#> has unknown element <%#>%#", parent.getName(), node.getName(), hint );
    }

    void XMLElementReadResult::reportUnknownRoot( ValidationContext& context, const XMLSourceText& source, const XMLNode& node, string_view hint )
    {
        (void)source.addErrorFormat( context, "Xml.UnknownElement", node, "unknown element <%#>%#", node.getName(), hint );
    }

    void XMLElementReadResult::reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& first, const XMLNode& second )
    {
        if ( XMLNode::isSameName( first.getName(), second.getName() ) )
            (void)source.addErrorFormat( context, "Xml.RepeatedElement", second, "<%#> has <%#> more than once", parent.getName(), second.getName() );
        else
            (void)source.addErrorFormat( context, "Xml.RepeatedElement", second, "<%#> has both <%#> and <%#> where only one is allowed", parent.getName(), first.getName(), second.getName() );
    }

    void XMLElementReadResult::reportMissing( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const utf8* pName )
    {
        (void)source.addErrorFormat( context, "Xml.RequiredElementMissing", parent, "<%#> needs one <%#>", parent.getName(), pName != nullptr ? pName : "?" );
    }
} // namespace sw
