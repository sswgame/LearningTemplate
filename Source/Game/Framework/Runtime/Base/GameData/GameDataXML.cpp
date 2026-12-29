#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct GameDataXMLInternal
        {
            static constexpr const utf8* kArrCurveChild[] = { "Key" };
        };
    } // namespace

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
        { return root.reportUnknownAttributes( nullptr, 0, issues ); } ); // 오류는 문맥에 남아 로드가 진다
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

    bool GameDataXML::readFloatCurve( const XMLNode& parent, const utf8* pElement, float32 minValue, FloatCurve& outCurve, ValidationContext& context )
    {
        outCurve._listKey.clear();
        const XMLNode curveNode = parent.findChild( pElement );
        return curveNode.isValid() == false || readFloatCurveElement( curveNode, minValue, outCurve, context );
    }

    bool GameDataXML::readFloatCurveElement( const XMLNode& curveNode, float32 minValue, FloatCurve& outCurve, ValidationContext& context )
    {
        outCurve._listKey.clear();
        // 키는 자식 `<Key>` 뿐이다 — 옛 꼴 `<Curve time scale/>` 를 말없이 버리면 곡선 없는 표가 된다
        bool bValid = curveNode.reportUnknownAttributes( nullptr, 0, context );
        bValid      = curveNode.reportUnknownChildren( GameDataXMLInternal::kArrCurveChild, context ) && bValid;
        for ( const XMLNode keyNode : curveNode.children( "Key" ) )
        {
            // 키의 칸은 `FloatCurveKey` 의 PROPERTY 다(시간 · 값은 Required). 이 형식은 보간을 적지 않으면 직선이다(코드 초기값은 Cubic).
            FloatCurveKey key{};
            key._interpolation = CurveInterpolation::Linear;
            if ( XMLFields::overlayProperties( keyNode, key, context ) == false ) // readProperties 는 적지 않은 보간을 Cubic 으로 되돌린다
            {
                bValid = false;
                continue;
            }
            // 값은 @p minValue 아래면 자르지 않고 오류다.
            if ( key._value < minValue )
            {
                context.addError( "GameData.CurveKeyBelowMinimum", "<Key %#=\"%#\"> is below the minimum %#", XMLFields::getFieldAttributeName( key, key._value ).c_str(), key._value, minValue );
                bValid = false;
                continue;
            }
            outCurve._listKey.push_back( key );
        }
        outCurve.sortAndComputeAutoTangents();
        return bValid;
    }
} // namespace sw
