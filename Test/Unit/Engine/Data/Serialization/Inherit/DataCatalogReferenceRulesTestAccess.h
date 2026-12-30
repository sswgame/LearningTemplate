/**
 * @file DataCatalogReferenceRulesTestAccess.h
 * @brief 테스트가 `DataCatalogReferenceRules` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"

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
        static constexpr const utf8* kHasRulesFor          = "hasRulesFor";
        static constexpr const utf8* kListRuleField        = "_listRule";
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";

        static bool                                    hasRulesFor( const DataCatalogReferenceRules& self, string_view rootName ) { return test::ReflectedMethod<bool( string_view )>::call( self, kHasRulesFor, rootName ); }
        static const vector<DataCatalogReferenceRule>& getRules( const DataCatalogReferenceRules& self ) { return test::ReflectedFieldRead::readReference<vector<DataCatalogReferenceRule>>( self, kListRuleField ); }

        static bool loadFromDetachedText( DataCatalogReferenceRules& self, string_view tableText, string_view sourceName ) { return test::ReflectedMethod<bool( string_view, string_view )>::call( self, kLoadFromDetachedText, tableText, sourceName ); }
    };
} // namespace sw
