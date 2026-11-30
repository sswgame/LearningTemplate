#include "pch.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Curve/FloatCurve.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct GameDataXMLInternal
        {
            static constexpr const utf8* kArrCurveChild[]        = { "Key" };
            static constexpr const utf8* kArrCurveKeyAttribute[] = { "time", "value", "interpolation" };
        };
    } // namespace
} // namespace sw

namespace sw
{
    void GameDataXML::reportDuplicateID( ValidationContext& context, const utf8* pID )
    {
        context.addError( "GameDataXML.DuplicateID", "id '%#' is defined twice", pID );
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
        bool bValid = curveNode.reportUnknownChildren( GameDataXMLInternal::kArrCurveChild, context );
        for ( XMLNode keyNode = curveNode.findChild( "Key" ); keyNode; keyNode = keyNode.findNextSibling( "Key" ) )
        {
            bValid = keyNode.reportUnknownAttributes( GameDataXMLInternal::kArrCurveKeyAttribute, context ) && bValid;
            // 키의 시간과 값은 필수다. 값은 @p minValue 아래면 자르지 않고 오류다.
            FloatCurveKey key{};
            const bool    bTime  = XMLReadUtil::readAttribute( keyNode, "time", XMLRequirement::Required, context, key._time );
            const bool    bValue = keyNode.readAttributeInRange( "value", XMLRequirement::Required, minValue, MathUtil::kMaxFloat, key._value, context );
            if ( bTime == false || bValue == false )
            {
                bValid = false;
                continue;
            }
            key._interpolation                  = CurveInterpolation::Linear;
            const string_view interpolationText = keyNode.getAttributeText( "interpolation" );
            if ( interpolationText.empty() == false )
            {
                if ( StringUtil::equals( interpolationText, "linear" ) )
                    key._interpolation = CurveInterpolation::Linear;
                else if ( StringUtil::equals( interpolationText, "constant" ) )
                    key._interpolation = CurveInterpolation::Constant;
                else if ( StringUtil::equals( interpolationText, "cubic" ) )
                    key._interpolation = CurveInterpolation::Cubic;
                else
                {
                    context.addError( "GameData.CurveInterpolationUnknown", "<Key> has unknown interpolation '%#'", interpolationText );
                    bValid = false;
                    continue;
                }
            }
            outCurve._listKey.push_back( key );
        }
        outCurve.sortAndComputeAutoTangents();
        return bValid;
    }
} // namespace sw
