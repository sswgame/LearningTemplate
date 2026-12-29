/**
 * @file DataCatalogReferenceRulesTestAccess.h
 * @brief 테스트가 `DataCatalogReferenceRules` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "DataCatalogReferenceRulesTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DataCatalogReferenceRulesTestAccess @brief `DataCatalogReferenceRules` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DataCatalogReferenceRulesTestAccess
    {
        static constexpr const utf8* kHasRulesFor = "hasRulesFor";
        static constexpr const utf8* kListRuleField = "_listRule";
        static constexpr const utf8* kKeyRowsField = "_keyRows";
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";
        static constexpr const utf8* kFindKeyDerived = "findKeyDerived";
        static constexpr const utf8* kFindElementAttribute = "findElementAttribute";

        static bool                                    hasRulesFor( const DataCatalogReferenceRules& self, string_view rootName ) { return test::ReflectedMethod<bool( string_view )>::call( self, kHasRulesFor, rootName ); }
        static const vector<DataCatalogReferenceRule>& getRules( const DataCatalogReferenceRules& self ) { return test::ReflectedFieldRead::readReference<vector<DataCatalogReferenceRule>>( self, kListRuleField ); }

        static const DataCatalogKeyField* findKeyField( const DataCatalogReferenceRules& self, string_view owner, string_view field )
        {
            return VectorUtil::findIf( test::ReflectedFieldRead::readReference<DataCatalogKeyRows>( self, kKeyRowsField )._listField, [owner, field]( const DataCatalogKeyField& row )
            { return row._owner == owner && row._field == field; } );
        }

        static const DataCatalogKeyStruct* findKeyStruct( const DataCatalogReferenceRules& self, string_view owner, string_view field )
        {
            return VectorUtil::findIf( test::ReflectedFieldRead::readReference<DataCatalogKeyRows>( self, kKeyRowsField )._listStruct, [owner, field]( const DataCatalogKeyStruct& row )
            { return row._owner == owner && row._field == field; } );
        }

        static const DataCatalogKeyElement* findKeyElement( const DataCatalogReferenceRules& self, string_view type )
        {
            return VectorUtil::findIf( test::ReflectedFieldRead::readReference<DataCatalogKeyRows>( self, kKeyRowsField )._listElement, [type]( const DataCatalogKeyElement& row )
            { return row._type == type; } );
        }

        /** @brief 구운 표 대신 테스트의 카탈로그 키 줄을 답니다. @p rows 는 상수 배열을 가리킨다. */
        static void                         setKeyRows( DataCatalogReferenceRules& self, const DataCatalogKeyRows& rows ) { test::ReflectedFieldRead::edit<DataCatalogKeyRows>( self, kKeyRowsField ) = rows; }
        static bool                         loadFromDetachedText( DataCatalogReferenceRules& self, string_view tableText, string_view sourceName ) { return test::ReflectedMethod<bool( string_view, string_view )>::call( self, kLoadFromDetachedText, tableText, sourceName ); }
        static const DataCatalogKeyDerived* findKeyDerived( const DataCatalogReferenceRules& self, string_view type ) { return test::ReflectedMethod<const DataCatalogKeyDerived*( string_view )>::call( self, kFindKeyDerived, type ); }
        static string                       findElementAttribute( const DataCatalogKeyField& field ) { return test::ReflectedMethod<string( const DataCatalogKeyField& )>::callStatic<DataCatalogReferenceRules>( kFindElementAttribute, field ); }
    };
} // namespace sw
