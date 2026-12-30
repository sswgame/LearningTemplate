#include "pch.h"

#include "Engine/UI/Style/WidgetStyle.h"

#include "Core/Log/FatalFormat.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/World/Object/Component/AnimatedValue.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct WidgetStyleInternal
        {
            static_assert( WidgetStyle::kComponentCount == AnimatedValue::kMaxChannelCount, "style components are read through AnimatedPropertyUtil" );

            /** @brief 필드 목록(반사 칸)입니다. "정한 필드" 비트가 모자라면 멈춥니다. */
            static PropertyListView getPropertyList()
            {
                const PropertyListView listField = WidgetStyle::StaticType()->getProperties();
                if ( listField.size() > static_cast<size_t>( std::numeric_limits<uint32>::digits ) )
                    FatalFormat::reportFatalError( "WidgetStyle has %# fields - the style masks hold one bit per field in a uint32, widen them", listField.size() );
                return listField;
            }

            static ReflectBuiltinIndex findBuiltinIndex( const PropertyInfo& property )
            {
                return property.resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._builtinIndex;
            }
        };
    } // namespace

    bool UIStyleFieldTable::tryGetField( string_view name, UIStyleField& outField )
    {
        const PropertyListView listField = WidgetStyleInternal::getPropertyList();
        for ( size_t index = 0; index < listField.size(); ++index )
        {
            if ( listField[index].matchesNameText( name ) == false )
                continue;
            outField = static_cast<UIStyleField>( index );
            return true;
        }
        return false;
    }

    UIStyleField UIStyleFieldTable::getFieldAt( const WidgetStyle& style, const void* pMember )
    {
        const PropertyListView listField = WidgetStyleInternal::getPropertyList();
        for ( size_t index = 0; index < listField.size(); ++index )
        {
            if ( listField[index].getRawPointer( &style ) == pMember )
                return static_cast<UIStyleField>( index );
        }
        FatalFormat::reportFatalError( "a WidgetStyle member used as a style field is not a PROPERTY" );
    }

    const PropertyInfo& UIStyleFieldTable::getProperty( UIStyleField field )
    {
        return WidgetStyleInternal::getPropertyList()[static_cast<size_t>( field )];
    }

    bool UIStyleFieldTable::hasFlag( UIStyleField field, PropertyMetadataFlag flag )
    {
        return getProperty( field )._metadata->hasFlag( flag );
    }

    uint32 UIStyleFieldTable::getComponentCount( UIStyleField field )
    {
        return AnimatedPropertyUtil::findInterpolatedCount( WidgetStyleInternal::findBuiltinIndex( getProperty( field ) ) );
    }

    uint32 UIStyleFieldTable::makeAllBits()
    {
        return static_cast<uint32>( ( uint64{ 1 } << WidgetStyleInternal::getPropertyList().size() ) - 1u );
    }

    void WidgetStyle::readComponents( UIStyleField field, float32 ( &outArr )[kComponentCount] ) const
    {
        const PropertyInfo&       property       = UIStyleFieldTable::getProperty( field );
        const ReflectBuiltinIndex builtinIndex   = WidgetStyleInternal::findBuiltinIndex( property );
        const uint32              componentCount = AnimatedPropertyUtil::findInterpolatedCount( builtinIndex );
        if ( componentCount > 0 )
            AnimatedPropertyUtil::readComponents( builtinIndex, componentCount, property.getRawPointer( this ), outArr );
    }

    void WidgetStyle::writeComponents( UIStyleField field, const float32 ( &arr )[kComponentCount] )
    {
        const PropertyInfo&       property       = UIStyleFieldTable::getProperty( field );
        const ReflectBuiltinIndex builtinIndex   = WidgetStyleInternal::findBuiltinIndex( property );
        const uint32              componentCount = AnimatedPropertyUtil::findInterpolatedCount( builtinIndex );
        if ( componentCount > 0 )
            (void)AnimatedPropertyUtil::writeComponents( builtinIndex, componentCount, property.getRawPointer( this ), arr ); // 바뀌었는지는 부르는 쪽이 비트로 안다
    }

    void WidgetStyle::copyFieldFrom( const WidgetStyle& source, UIStyleField field )
    {
        // 칠할 때마다 불리는 수치 필드는 바이트로 옮기는 길(`copyPropertyValue` 의 힙 할당)을 타지 않는다.
        if ( UIStyleFieldTable::getComponentCount( field ) > 0 )
        {
            float32 arrValue[kComponentCount]{};
            source.readComponents( field, arrValue );
            writeComponents( field, arrValue );
            return;
        }
        const PropertyInfo& property = UIStyleFieldTable::getProperty( field );
        const bool          bCopied  = PropertySerializer::copyPropertyValue( property, ObjectAddress{ &source }, MutableObjectAddress{ this }, SerializeContext::getDefault( SerializePurpose::Snapshot ) );
        SW_LOG_ASSERT( bCopied, "WidgetStyle::%# has a type the serializer cannot copy", property._name.c_str() );
    }

    uint32 UIComputedStyle::computeChangedProperties( const UIComputedStyle* pOld, const UIComputedStyle* pNew )
    {
        if ( pOld == pNew )
            return 0;
        // 한쪽이 없으면 다른 쪽이 정한 필드가 모두 바뀐 필드다. 빈 스타일 정적 객체는 두지 않는다. 텍스트 필드(폰트, 전환)가 힙을 잡아
        // 처음 부른 프레임의 태그(UI)로 프로세스 끝까지 남기 때문이다.
        if ( pOld == nullptr || pNew == nullptr )
            return ( pOld != nullptr ? pOld->_setMask : 0u ) | ( pNew != nullptr ? pNew->_setMask : 0u );
        uint32                  changed = pOld->_setMask ^ pNew->_setMask;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Snapshot );
        UIStyleFieldTable::forEachField( pOld->_setMask & pNew->_setMask, [&]( UIStyleField field )
        {
            if ( PropertySerializer::isPropertyValueEqual( UIStyleFieldTable::getProperty( field ), ObjectAddress{ &pOld->_value }, ObjectAddress{ &pNew->_value }, context ) == false )
                changed |= UIStyleFieldTable::makeBit( field );
        } );
        return changed;
    }
} // namespace sw
