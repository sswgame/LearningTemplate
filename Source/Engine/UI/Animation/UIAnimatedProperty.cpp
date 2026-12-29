#include "pch.h"

#include "Engine/UI/Animation/UIAnimatedProperty.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/World/Object/Component/AnimatedValue.h"

#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    UIAnimatedValue UIAnimatedValue::blend( const UIAnimatedValue& from, const UIAnimatedValue& to, float32 weight, uint32 componentCount )
    {
        UIAnimatedValue result{};
        for ( uint32 index = 0; index < componentCount && index < kMaxComponentCount; ++index )
        {
            result._arrComponent[index] = MathUtil::lerp( from._arrComponent[index], to._arrComponent[index], weight );
        }
        result._text = weight >= 1.0f ? to._text : from._text;
        return result;
    }

    expected<void> UIAnimatedProperty::resolve( const TypeInfo& type, string_view path, UIAnimatedProperty& outProperty )
    {
        outProperty             = UIAnimatedProperty{};
        expected<void> resolved = UIBindingValue::resolveWidgetTarget( type, path, outProperty._path );
        if ( resolved.has_value() == false )
            return resolved;
        if ( outProperty._path.getLeafProperty()._bIsContainer == SW_TRUE )
        {
            outProperty = UIAnimatedProperty{};
            return unexpected( Error{ Error::Type::Unsupported, "an animated property cannot be a container", path } );
        }
        const PropertyInfo&       leaf         = outProperty._path.getLeafProperty();
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._builtinIndex;
        const uint8               count        = leaf._bIsBitField == SW_TRUE ? 0 : static_cast<uint8>( AnimatedPropertyUtil::findInterpolatedCount( builtinIndex ) );
        outProperty._type                      = count > 0 ? UIAnimatedValueType::Float : UIAnimatedValueType::Discrete;
        outProperty._componentCount            = count;
        outProperty._builtinIndex              = count > 0 ? builtinIndex : ReflectBuiltinIndex::kNone;
        return {};
    }

    bool UIAnimatedProperty::parseValue( string_view text, UIAnimatedValue& outValue ) const
    {
        outValue = UIAnimatedValue{};
        if ( _type == UIAnimatedValueType::Discrete )
        {
            outValue._text = string( text );
            return true;
        }
        if ( _type != UIAnimatedValueType::Float )
            return false;
        // 잎 타입의 값으로 읽고 성분으로 옮긴다(XML 속성과 같은 텍스트이며 "0.5", "0,12", "1,0,0,1" 같은 형식이다).
        float4              scratch{};
        const PropertyInfo& leaf = _path.getLeafProperty();
        if ( ValueSerializer::parseTextValue( MutableValueAddress{ &scratch }, leaf._typeName, text, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == false )
            return false;
        AnimatedPropertyUtil::readComponents( _builtinIndex, _componentCount, &scratch, outValue._arrComponent );
        return true;
    }

    UIAnimatedValue UIAnimatedProperty::readValue( const Widget& widget ) const
    {
        UIAnimatedValue value{};
        if ( isValid() == false )
            return value;
        const void*         pOwner = _path.findLeafOwner( &widget );
        const PropertyInfo& leaf   = _path.getLeafProperty();
        if ( pOwner == nullptr )
            return value;
        if ( _type == UIAnimatedValueType::Float )
            AnimatedPropertyUtil::readComponents( _builtinIndex, _componentCount, leaf.getRawPointer( pOwner ), value._arrComponent );
        else
            value._text = PropertySerializer::formatPropertyText( leaf, ObjectAddress{ pOwner }, SerializeContext::getDefault( SerializePurpose::Authoring ) );
        return value;
    }

    bool UIAnimatedProperty::writeValue( Widget& widget, const UIAnimatedValue& value ) const
    {
        if ( isValid() == false )
            return false;
        void*               pOwner = _path.findLeafOwner( &widget );
        const PropertyInfo& leaf   = _path.getLeafProperty();
        if ( pOwner == nullptr )
            return false;
        bool bChanged = false;
        if ( _type == UIAnimatedValueType::Float )
        {
            bChanged = AnimatedPropertyUtil::writeComponents( _builtinIndex, _componentCount, leaf.getRawPointer( pOwner ), value._arrComponent );
        }
        else
        {
            const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
            const string            before  = PropertySerializer::formatPropertyText( leaf, ObjectAddress{ pOwner }, context );
            if ( before == value._text )
                return false; // 끝에서 바꾸는 칸은 대부분 프레임이 같은 글이다 — 다시 적고 글로 만들지 않는다
            if ( PropertySerializer::applyPropertyText( leaf, MutableObjectAddress{ pOwner }, value._text, context ) == false )
                return false;
            bChanged = PropertySerializer::formatPropertyText( leaf, ObjectAddress{ pOwner }, context ) != before;
        }
        if ( bChanged )
            widget.notifyPropertyWritten( _path.getRootProperty() );
        return bChanged;
    }

    float32 UIAnimatedProperty::evaluateCurve( BlendCurve curve, float32 normalizedTime )
    {
        BlendCurveDef curveDef{};
        curveDef._curve    = curve;
        curveDef._duration = Duration::fromSeconds( 1 );
        return curveDef.evaluateEasing( normalizedTime );
    }
} // namespace sw
