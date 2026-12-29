#include "pch.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/PropertyRoleUtil.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    expected<const LayoutSchema*> ReplicatedLayout::findSchema( const TypeInfo& type )
    {
        const LayoutSchema* pCodec  = static_cast<const LayoutSchema*>( type._pLayoutSchema );
        const LayoutSchema* pSchema = pCodec != nullptr ? pCodec->_pReplicatedSchema : nullptr;
        if ( pSchema == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "type has no Replicated fields (or no generated layout schema)", type._fullyQualifiedName.c_str() } );

        // 스키마는 이 타입이 선언한 칸만이다. 상속분까지 센 `Replicated` 칸이 더 많으면 기반의 칸이 빠진다 — 조용히 복제하지 않는 대신 거절한다.
        uint32 ownCount = 0;
        for ( const PropertyInfo& prop : type._listProperty )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::Replicated ) )
                ++ownCount;
        }
        vector<const PropertyInfo*> listWithBase;
        PropertyRoleUtil::collectReplicatedProperties( type, listWithBase );
        if ( listWithBase.size() != ownCount )
            return unexpected( Error{ Error::Type::Unsupported, "a base type has Replicated fields - a replicated schema covers the fields its type declares", type._fullyQualifiedName.c_str() } );

        expected<void> valid = LayoutSerializer::validateSchema( *pSchema );
        if ( valid.has_value() == false )
            return unexpected( valid.error() );
        return pSchema;
    }

    bool ReplicatedLayout::hasRepNotify( const TypeInfo& type )
    {
        return ContainerUtil::containsIf( type._listProperty, []( const PropertyInfo& prop )
        { return prop._metadata->hasFlag( PropertyMetadataFlag::Replicated ) && prop._pRepNotify != nullptr; } );
    }

    void ReplicatedLayout::notifyChanged( const TypeInfo& type, const DynamicBitset& changed, const void* pBefore, void* pAfter )
    {
        // 복제 스키마의 최상위 칸 하나가 `Replicated` 프로퍼티 하나이고 순서가 선언 순서다(`findSchema` 가 기반의 복제 칸을 거절한다).
        vector<const PropertyInfo*> listReplicated;
        PropertyRoleUtil::collectReplicatedProperties( type, listReplicated );
        if ( listReplicated.size() != changed.size() )
            FatalFormat::reportFatalError( "ReplicatedLayout::notifyChanged: the replicated schema fields of '%#' do not match its Replicated properties", type._fullyQualifiedName.c_str() );
        for ( uint32 fieldIndex = 0; fieldIndex < changed.size(); ++fieldIndex )
        {
            const PropertyInfo& prop = *listReplicated[fieldIndex];
            if ( changed.test( fieldIndex ) == false || prop._pRepNotify == nullptr )
                continue;
            uint8       bitValue  = 0; // 비트필드는 주소가 없어 `uint8` 0 / 1 한 칸으로 준다(`callRepNotify`)
            const void* pOldValue = nullptr;
            if ( prop._bIsBitField == SW_TRUE )
            {
                bitValue  = prop.getValue<uint8>( pBefore );
                pOldValue = &bitValue;
            }
            else
            {
                pOldValue = prop.getRawPointer( pBefore );
            }
            (void)PropertyRoleUtil::callRepNotify( prop, MutableObjectAddress{ pAfter }, ValueAddress{ pOldValue } );
        }
    }

    void ReplicatedLayout::collectChangedProperties( const LayoutSchema& schema, const void* pBefore, const void* pAfter, DynamicBitset& outChanged )
    {
        outChanged.resize( 0 );
        outChanged.resize( schema._fieldCount );
        for ( uint32 fieldIndex = 0; fieldIndex < schema._fieldCount; ++fieldIndex )
        {
            if ( LayoutSerializer::equalsFieldWithSchema( schema, fieldIndex, pBefore, pAfter ) == false )
                outChanged.set( fieldIndex );
        }
    }
} // namespace sw
