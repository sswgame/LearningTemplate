/**
 * @file TypeRegistryTestAccess.h
 * @brief 테스트가 타입 레지스트리의 단건 · 별칭 등록을 서술자 없이 부르는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 제품은 `registerType` · `registerEnum` 이 서술자의 별칭마다 부르므로 별칭 등록은 공개 API 에 없다(`TypeRegistry.h`). 이름으로 부르는 개발 메서드(`FUNCTION( TestCallable )`)를
 *          쓴다. 별칭 충돌 · 재등록 경합 테스트는 이미 등록한 타입에 별칭만 건다. 여러 테스트 TU 가 함께 쓰므로 한 헤더에 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TypeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TypeRegistryTestAccess @brief 타입 레지스트리의 private 등록을 테스트에 엽니다. */
    struct TypeRegistryTestAccess
    {
        static constexpr const utf8* kRegisterEnumInfo = "registerEnumInfo";

        static constexpr const utf8* kRegisterClass           = "registerClass";
        static constexpr const utf8* kRegisterRetiredTypeName = "registerRetiredTypeName";

        static constexpr const utf8* kRegisterTypeAlias = "registerTypeAlias";
        static constexpr const utf8* kRegisterEnumAlias = "registerEnumAlias";

        static void registerTypeAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName )
        {
            test::ReflectedMethod<void( const utf8*, const utf8* )>::call( registry, kRegisterTypeAlias, pAliasName, pCanonicalName );
        }
        static void registerEnumAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName )
        {
            test::ReflectedMethod<void( const utf8*, const utf8* )>::call( registry, kRegisterEnumAlias, pAliasName, pCanonicalName );
        }
        static void         registerClass( TypeRegistry& self, TypeInfo info ) { test::ReflectedMethod<void( TypeInfo&& )>::call( self, kRegisterClass, std::move( info ) ); }
        static void         registerEnum( TypeRegistry& self, EnumInfo info ) { test::ReflectedMethod<void( EnumInfo&& )>::call( self, kRegisterEnumInfo, std::move( info ) ); }
        static void         registerRetiredTypeName( TypeRegistry& self, const utf8* pRetiredName ) { test::ReflectedMethod<void( const utf8* )>::call( self, kRegisterRetiredTypeName, pRetiredName ); }
        static TypeResolver makeResolver( const TypeRegistry& self )
        {
            return TypeResolver{ &self, []( const void* pContext, const hashed_string& name )
            { return static_cast<const TypeRegistry*>( pContext )->findType( name ); } };
        }

        template <typename T>
        static const TypeInfo* findType( const TypeRegistry& self )
        {
            return self.findType( ReflectTypeName::typeFullyQualifiedName<T>() );
        }
    };
} // namespace sw
