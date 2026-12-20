/**
 * @file TypeRegistryTestAccess.h
 * @brief 테스트가 타입 레지스트리의 별칭 등록을 서술자 없이 부르고 파생 캐시를 전부 다시 짓는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 제품은 `registerType` · `registerEnum` 이 서술자의 별칭마다 부르므로 별칭 등록은 공개 API 에 없다(`TypeRegistry.h`).
 *          별칭 충돌 · 재등록 경합 테스트는 이미 등록한 타입에 별칭만 건다. 여러 테스트 TU 가 함께 쓰므로 한 헤더에 둔다.
 */
#pragma once
#include "Foundation/Reflection/TypeRegistry.h"

#if defined( SW_SHIPPING )
    #error "TypeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TypeRegistryTestAccess @brief 타입 레지스트리의 private 별칭 등록을 테스트에 엽니다. */
    struct TypeRegistryTestAccess
    {
        static void registerTypeAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName ) { registry.registerTypeAlias( pAliasName, pCanonicalName ); }
        static void registerEnumAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName ) { registry.registerEnumAlias( pAliasName, pCanonicalName ); }
        /** @brief 파생 캐시를 전부 다시 짓습니다(제품은 등록이 바뀐 타입만 다시 짓는다). */
        static void populateLookupCaches( const TypeRegistry& registry ) { registry.populateLookupCaches(); }
    };
} // namespace sw
