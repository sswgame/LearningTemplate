#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Curve/FloatCurve.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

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
} // namespace sw

namespace sw
{
    void GameDataXML::reportAddFailed( ValidationContext& context, const Error& error )
    {
        if ( error.kind() == ErrorKind::AlreadyExists )
            context.addError( "GameDataXML.DuplicateID", "id '%#' is defined twice", error.detail() );
        else
            context.addError( "GameDataXML.EmptyID", "an entry has an empty id" );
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
