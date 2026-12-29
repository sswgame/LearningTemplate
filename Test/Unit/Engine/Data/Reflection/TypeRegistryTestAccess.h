/**
 * @file TypeRegistryTestAccess.h
 * @brief 테스트가 타입 레지스트리의 별칭 등록을 서술자 없이 부르고 파생 캐시를 전부 다시 짓는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 제품은 `registerType` · `registerEnum` 이 서술자의 별칭마다 부르므로 별칭 등록은 공개 API 에 없다(`TypeRegistry.h`). 이름으로 부르는 개발 메서드(`FUNCTION( TestCallable )`)와
 *          `PROPERTY( NoSave )` 칸을 쓴다. 별칭 충돌 · 재등록 경합 테스트는 이미 등록한 타입에 별칭만 건다. 여러 테스트 TU 가 함께 쓰므로 한 헤더에 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TypeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TypeRegistryTestAccess @brief 타입 레지스트리의 private 별칭 등록 · 캐시 짓기를 테스트에 엽니다. */
    struct TypeRegistryTestAccess
    {
        static constexpr const utf8* kRegisterEnumInfo = "registerEnumInfo";

        static constexpr const utf8* kRegisterClass           = "registerClass";
        static constexpr const utf8* kRegisterRetiredTypeName = "registerRetiredTypeName";

        static constexpr const utf8* kRegisterTypeAlias    = "registerTypeAlias";
        static constexpr const utf8* kRegisterEnumAlias    = "registerEnumAlias";
        static constexpr const utf8* kRelinkAffectedLocked = "relinkAffectedLocked";
        static constexpr const utf8* kRebuildAffected      = "rebuildAffected";
        static constexpr const utf8* kMutexField           = "_mutex";
        static constexpr const utf8* kMapClassTypeField    = "_mapFullyQualifiedNameToClassType";

        static void registerTypeAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName )
        {
            test::ReflectedMethod<void( const utf8*, const utf8* )>::call( registry, kRegisterTypeAlias, pAliasName, pCanonicalName );
        }
        static void registerEnumAlias( TypeRegistry& registry, const utf8* pAliasName, const utf8* pCanonicalName )
        {
            test::ReflectedMethod<void( const utf8*, const utf8* )>::call( registry, kRegisterEnumAlias, pAliasName, pCanonicalName );
        }
        /**
         * @brief 살아 있는 모든 타입의 파생 캐시(이름 맵 · 상속 병합 목록 · 부모 포인터 · 조상 표 · 판정)를 다시 짓습니다(제품은 등록이 바뀐 타입만 다시 짓는다).
         * @details 링크 · 조상 표 · 상속 목록은 독점 잠금 안에서, 로그는 잠금 밖에서 남긴다(리스너가 레지스트리를 다시 물어도 멈추지 않게 — `shared_mutex` 는 재귀 잠금이 안 된다).
         */
        static void populateLookupCaches( const TypeRegistry& registry )
        {
            TypeRegistry&     mutableRegistry = const_cast<TypeRegistry&>( registry ); // 칸 · 개발 메서드 도우미는 비const 객체를 받는다(레지스트리의 잠금이 mutable 이다)
            vector<TypeInfo*> listType;
            // 칸과 메서드는 잠그기 전에 찾는다. 찾는 길(`TypeLookupCache::findDevReflect`)이 같은 레지스트리의 공유 잠금을 잡는다.
            shared_mutex& registryMutex = test::ReflectedFieldRead::edit<shared_mutex>( mutableRegistry, kMutexField );
            auto&         mapClassType  = test::ReflectedFieldRead::edit<unordered_map<hashed_string, unique_ptr<TypeInfo>>>( mutableRegistry, kMapClassTypeField );
            const auto    relinkLocked  = test::ReflectedMethod<void( const vector<TypeInfo*>& )>::bind( mutableRegistry, kRelinkAffectedLocked );
            {
                unique_lock<shared_mutex> lock{ registryMutex };
                for ( const auto& [fullyQualifiedName, pInfo] : mapClassType )
                {
                    (void)fullyQualifiedName;
                    if ( pInfo->isAlive() )
                        listType.push_back( pInfo.get() );
                }
                relinkLocked( listType );
            }
            test::ReflectedMethod<void( const vector<TypeInfo*>& )>::call( mutableRegistry, kRebuildAffected, listType );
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
