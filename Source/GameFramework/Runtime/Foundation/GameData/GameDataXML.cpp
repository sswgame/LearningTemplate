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
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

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
            // 키의 칸은 `FloatCurveKey` 의 PROPERTY 다. 이 형식은 보간을 적지 않으면 직선이다(코드 초기값은 Cubic).
            FloatCurveKey key{};
            key._interpolation = CurveInterpolation::Linear;
            if ( XMLFields::readProperties( keyNode, key, context ) == false )
            {
                bValid = false;
                continue;
            }
            // 시간과 값은 필수다. 곡선 키 구조체는 다른 형식(시퀀서 · 인스펙터)에서 기본값을 쓰므로 PROPERTY 를 Required 로 두지 않는다.
            if ( XMLFields::findFieldAttribute( keyNode, key, key._time ) == nullptr || XMLFields::findFieldAttribute( keyNode, key, key._value ) == nullptr )
            {
                context.addError( "GameData.CurveKeyIncomplete", "<Key> needs both %# and %#", XMLFields::getFieldAttributeName( key, key._time ).c_str(),
                                  XMLFields::getFieldAttributeName( key, key._value ).c_str() );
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
