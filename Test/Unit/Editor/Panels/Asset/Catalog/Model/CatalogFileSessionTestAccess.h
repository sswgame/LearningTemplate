/**
 * @file CatalogFileSessionTestAccess.h
 * @brief 테스트가 `CatalogFileSession` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CatalogFileSessionTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct CatalogFileSessionTestAccess @brief `CatalogFileSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CatalogFileSessionTestAccess
    {
        static constexpr const utf8* kOnSaved = "onSaved";

        static void clearStatus( CatalogFileSession& self ) { self._status.clear(); }
        static void onSaved( CatalogFileSession& self, string replacedText ) { test::ReflectedMethod<void( string )>::call( self, kOnSaved, std::move( replacedText ) ); }
    };
} // namespace sw::editor
