/**
 * @file DataCatalogReferenceRulesTestAccess.h
 * @brief 테스트가 `DataCatalogReferenceRules` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#if defined( SW_SHIPPING )
    #error "DataCatalogReferenceRulesTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DataCatalogReferenceRulesTestAccess @brief `DataCatalogReferenceRules` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DataCatalogReferenceRulesTestAccess
    {
        static bool                                    hasRulesFor( const DataCatalogReferenceRules& self, string_view rootName ) { return self.hasRulesFor( rootName ); }
        static const vector<DataCatalogReferenceRule>& getRules( const DataCatalogReferenceRules& self ) { return self._listRule; }

        static const DataCatalogKeyField* findKeyField( const DataCatalogReferenceRules& self, string_view owner, string_view field )
        {
            return VectorUtil::findIf( self._listKeyRow, [owner, field]( const DataCatalogKeyField& row )
            { return row._owner == owner && row._field == field; } );
        }

        static const DataCatalogKeyStruct* findKeyStruct( const DataCatalogReferenceRules& self, string_view owner, string_view field )
        {
            return VectorUtil::findIf( self._listKeyStruct, [owner, field]( const DataCatalogKeyStruct& row )
            { return row._owner == owner && row._field == field; } );
        }

        static const DataCatalogKeyElement* findKeyElement( const DataCatalogReferenceRules& self, string_view type )
        {
            return VectorUtil::findIf( self._listKeyElement, [type]( const DataCatalogKeyElement& row )
            { return row._type == type; } );
        }
        static bool                         loadFromDetachedText( DataCatalogReferenceRules& self, string_view tableText, string_view sourceName ) { return self.loadFromDetachedText( tableText, sourceName ); }
        static const DataCatalogKeyDerived* findKeyDerived( const DataCatalogReferenceRules& self, string_view type ) { return self.findKeyDerived( type ); }
        static string                       findElementAttribute( const DataCatalogKeyField& field ) { return DataCatalogReferenceRules::findElementAttribute( field ); }
    };
} // namespace sw
