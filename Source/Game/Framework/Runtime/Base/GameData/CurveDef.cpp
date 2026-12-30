#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/CurveDef.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    CurveKeyDef::CurveKeyDef()
    {
        _interpolation = CurveInterpolation::Linear;
    }

    bool CurveDef::rebuildCurve( float32 minValue, FloatCurve& outCurve, ValidationContext& context ) const
    {
        outCurve._listKey.clear();
        bool bValid = true;
        for ( const CurveKeyDef& key : _listKey )
        {
            outCurve._listKey.push_back( key );
            if ( key._value >= minValue )
                continue;
            context.addError( "GameData.CurveKeyBelowMinimum", "<Key %#=\"%#\"> is below the minimum %#", XMLFields::getFieldAttributeName( key, key._value ).c_str(), key._value, minValue );
            bValid = false;
        }
        if ( bValid == false )
            outCurve._listKey.clear();
        outCurve.sortAndComputeAutoTangents();
        return bValid;
    }
} // namespace sw
