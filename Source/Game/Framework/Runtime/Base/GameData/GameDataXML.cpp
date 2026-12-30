#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void GameDataXML::reportAddFailed( ValidationContext& context, const Error& error, const string_view firstSource )
    {
        if ( error.type() != Error::Type::AlreadyExists )
            context.addError( "GameDataXML.EmptyID", "an entry has an empty id" );
        else if ( firstSource.empty() )
            context.addError( "GameDataXML.DuplicateID", "id '%#' is defined twice", error.detail() );
        else
            context.addError( "GameDataXML.DuplicateID", "id '%#' is defined twice (first in '%#')", error.detail(), firstSource );
    }

    bool GameDataXML::relayIssuesErased( const XMLSourceText& source, const XMLNode& node, ValidationContext& context, void* const pRead, bool ( *const pfnRead )( void*, ValidationContext& ) )
    {
        ValidationContext issues;
        const bool        bRead = pfnRead( pRead, issues );
        source.addIssues( context, node, issues );
        return bRead;
    }

    void GameDataXML::reportRootAttributes( const XMLNode& root, const XMLSourceText& source, ValidationContext& context )
    {
        (void)relayIssues( source, root, context, [&root]( ValidationContext& issues )
        { return root.reportUnknownAttributes( {}, issues ); } ); // 오류는 문맥에 남아 로드가 진다
    }

    void GameDataXML::reportEntryAddFailed( const XMLSourceText& source, const XMLNode& node, ValidationContext& context, const string_view key, const string_view ownerID )
    {
        StringBuilder<constant::buffer::kMax256> message;
        if ( key.empty() )
        {
            message.appendFormat( "<%#> in '%#' has an empty id", node.getName(), ownerID );
            source.addError( context, "GameDataXML.EmptyID", node, message.view() );
        }
        else
        {
            message.appendFormat( "<%#> '%#' is listed twice in '%#'", node.getName(), key, ownerID );
            source.addError( context, "GameDataXML.DuplicateID", node, message.view() );
        }
    }
} // namespace sw
