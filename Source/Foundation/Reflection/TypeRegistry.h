/**
 * @file TypeRegistry.h
 * @brief 리플렉션 형식 정보를 등록하고 찾는 TypeRegistry 입니다.
 * @details 형식 정보는 포인터로만 다룬다 — `TypeInfo` · `EnumInfo` 의 멤버를 읽는 파일이 그 헤더를 직접 include 한다. 생성 코드의 등록자는 `DescAutoRegister.h` 다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/CoreMinimal.h"
#include "Core/String/Name/NameHashCollisionMap.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct EnumEditorMetadata;
    struct TypeEditorMetadataSet;

    /**
     * @class TypeRegistry
     * @brief 리플렉션 TypeInfo 와 EnumInfo 를 등록하고 조회하며, 별칭을 관리합니다.
     */
    REFLECT( DevReflect )
    class SW_API TypeRegistry
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::Reflection; ///< 할당 용도(`Subsystem::getSubsystemMemoryTag`)
        // ------------------------------------------------------------------------------
        // 1) 수명: 모듈별 등록과 해제, 복제 금지
        // ------------------------------------------------------------------------------
        /** @brief 빈 레지스트리를 만듭니다. */
        TypeRegistry();
        /** @brief 등록된 타입을 정리합니다. */
        ~TypeRegistry();

        /** @brief 복사를 금지합니다. */
        TypeRegistry( const TypeRegistry& ) = delete;
        /** @brief 대입을 금지합니다. */
        TypeRegistry& operator=( const TypeRegistry& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) 모듈 일괄 등록: 등록자 사슬을 맵에 넣고, 핫 리로드 때 모듈 단위로 해제한다
        // ------------------------------------------------------------------------------
        /** @brief 모듈의 대기 중인 Type/Enum 등록기 체인을 등록합니다. */
        void registerPendingTypes( TypeAutoRegister* pClassHead, EnumAutoRegister* pEnumHead );
        /**
         * @brief 해당 모듈이 등록한 타입을 모두 해제합니다.
         * @details 엔진에서는 핫 리로드(개발 빌드)만 부르지만 모든 구성에서 컴파일한다. 구성마다 있고 없는 API 는 부르는 쪽(테스트)마다
         *          `SW_SHIPPING` 가드를 기억해야 하고, 잊은 곳은 Shipping 빌드에서야 깨진다(`b206e2a26`). 레지스트리 연산이라 구성과 무관하게 맞다.
         */
        void unregisterTypesByModule( string_view moduleName );
        /**
         * @brief 호스트의 모든 타입 공급자(엔진, GameFramework, 킷, 게임 모듈)가 등록을 끝냈다고 기록합니다. 기동 단계 `ModuleLoadStage` 가 부릅니다.
         * @details 씬을 읽는 쪽(`SceneSubsystem::loadSceneAsync`, `SceneCooker::cookAllScenes`)은 이 뒤에만 읽는다. 그 전에 읽으면 아직 올라오지
         *          않은 모듈의 컴포넌트가 `MissingComponent` 로 생성된다. 핫 리로드가 모듈을 언로드했다 다시 로드해도 이 값은 내리지 않는다.
         *          그 사이에 만든 씬은 세대를 비교해 다시 만든다(`SceneSubsystem::updateTransitions`).
         */
        void markAllModuleTypesRegistered();
        /** @brief `markAllModuleTypesRegistered` 가 불렸으면 true 입니다. 씬을 읽어도 되는지 나타냅니다. */
        bool isEveryModuleTypeRegistered() const;

        // ------------------------------------------------------------------------------
        // 3) 단건 등록과 별칭: REFLECT(Alias=…), ReflectBuiltins 코드젠
        // ------------------------------------------------------------------------------
        /** @brief 생성 코드의 서술자로 타입을 등록하고 옛 이름(별칭) · 지운 이름까지 잇습니다. */
        void registerType( const TypeDesc& desc );

        // ------------------------------------------------------------------------------
        // 4) 조회: 이름, 정규 이름, 해시로 찾고 별칭도 찾는다
        // ------------------------------------------------------------------------------
        /** @brief 이름 또는 정규 이름으로 TypeInfo를 찾습니다. */
        const TypeInfo* findType( const hashed_string& nameOrFullyQualifiedName ) const;
        /** @brief 이름이 반사 구조체(내장 타입 · 값 형식이 아님)면 그 타입입니다(`TypeResolver::findStructType`). 컨테이너 모양처럼 칸의 값 묶음이 없는 곳이 이름으로 찾는다. */
        const TypeInfo* findStructType( const hashed_string& nameOrFullyQualifiedName ) const;
        /**
         * @brief 타입 테이블이 바뀔 때마다 오르는 세대입니다. 기록해 둔 빈 결과(`TypeLookupCache` 의 미등록, 찾지 못한 부모)를
         *        다시 찾을지 이 값으로 정합니다.
         * @details 타입 · 열거형의 등록, 별칭, 모듈 해제, 레지스트리 파괴 모두에서 오른다. 0 은 "아직 아무것도 등록되지 않음"이다.
         *          레지스트리는 엔진에 하나뿐이라 정적 함수다(서비스 조회 없이 읽는다). 인라인 경로는 `TypeTableGeneration::getCurrent` 가 같은 값을 읽는다.
         *          `findType` 이 반환한 포인터는 이 레지스트리가 살아 있는 동안 유효하다(묘비, 다시 등록되면 물러난 판). 살아 있는지는
         *          `TypeInfo::isAlive()` 가 알려 준다. 레지스트리보다 오래 사는 캐시는 세대를 담은 칸(`TypeCacheSlot`)에 둔다.
         */
        static uint32 getGeneration();
        /**
         * @brief 이름, 정규 이름, 별칭으로 EnumInfo 를 찾습니다. 어느 이름으로 찾든 같은 객체이고, 다른 enum 이 더 등록돼도 주소는 바뀌지 않습니다.
         * @details 모듈이 언로드되면 nullptr 를 반환하지만 객체는 남는다(묘비). 같은 정규 이름이 다시 등록되면 새 객체가 서고 옛 것은 내용 그대로 남는다(세대가 오른다).
         */
        const EnumInfo* findEnum( const hashed_string& nameOrFullyQualifiedName ) const;

        /**
         * @brief 이 타입이 실제로 무엇으로 등록됐는지 사람이 읽을 수 있는 텍스트로 반환합니다(진단용).
         * @details 모듈, 크기, 부모 체인을 보여 주고, 체인의 단계마다 선언된 프로퍼티(타입, 이 빌드의 실제 오프셋, 비트필드의 바이트와
         *          마스크, 접근자, 컨테이너, 범위, 플래그, 별칭)와 함수를 보여 준다. "왜 인스펙터에 없나", "왜 씬이 이 값을 못 읽나", "부모가 왜
         *          안 붙나"를 확인할 때 쓴다. 파서 쪽의 짝은 `ReflectionParser --dump` 이다.
         *          `-gv_dumpReflection=이름,이름` 을 주면 첫 프레임에 로그로 남긴다. 등록되지 않았으면 그렇다고 적는다.
         */
        string describeType( const hashed_string& nameOrFullyQualifiedName ) const;
        /** @brief 이 enum 의 등록 내용(모듈, 크기, 부호, 플래그, 열거자별 값)을 사람이 읽을 수 있는 텍스트로 반환합니다(`describeType` 의 짝). */
        string describeEnum( const hashed_string& nameOrFullyQualifiedName ) const;

        /** @brief 컴파일러가 만든 enum 정규 이름(`ReflectTypeName::typeFullyQualifiedName<E>()`)으로 찾고, 없으면 마지막 이름(leaf)으로 찾습니다. 없으면 nullptr 입니다. */
        const EnumInfo* findEnumByTypeFullyQualifiedName( const hashed_string& fullyQualifiedName ) const;

        /** @brief 지금까지 상속 캐시를 다시 지은 타입 수의 누계입니다(계측 — `engine::ModuleRegistrationUtil::registerModuleTypes` 가 모듈마다 차이를 남긴다). */
        uint64 getInheritedCacheInvalidations() const;

        /** @brief 등록된 모든 고유 TypeInfo를 순회합니다. */
        template <typename Func>
        void forEachType( Func&& func ) const
        {
            for ( const TypeInfo* pTypeInfo : collectAliveTypes() )
            {
                func( *pTypeInfo );
            }
        }

        /** @brief 등록된 모든 고유 EnumInfo를 순회합니다. */
        template <typename Func>
        void forEachEnum( Func&& func ) const
        {
            for ( const EnumInfo* pEnumInfo : collectEnums() )
            {
                func( *pEnumInfo );
            }
        }

        /** @brief BaseType으로부터 파생된 모든 등록 TypeInfo 목록을 반환합니다. */
        template <typename BaseType>
        vector<const TypeInfo*> getDerivedTypes() const
        {
            return collectDerivedTypes( findType<BaseType>() );
        }

        /** @brief 별칭까지 따라가 canonical `_name` 을 반환합니다. 미등록이면 입력을 그대로 반환합니다. */
        hashed_string canonicalTypeName( const hashed_string& nameOrFullyQualifiedName ) const;
        /**
         * @brief 바이너리 태그에 기록된 타입 해시(이름 · 정규 이름 · 별칭의 32 비트 해시)의 이름입니다. 타입이면 canonical `_name`, enum 이면 정규 이름, 모르면 빈 이름입니다.
         * @details 타입과 enum 은 한 해시 공간이다(태그는 어느 쪽인지 적지 않는다). 등록이 같은 해시의 다른 이름을 거절하므로 답은 하나다.
         */
        hashed_string findWireTypeNameByHash( uint32 nameHash ) const;

        // ------------------------------------------------------------------------------
        // 5) 문맥 없는 조회: 형식으로 묻는 길(`EnumNameCache::getEnumName( value )` · `T::StaticType()` · `TypeInfo::getTypeChain`)은 받는 인자에 문맥이 없어 엔진이 묶은 표를 스스로 찾는다.
        //    그 길만 쓰고, 나머지 코드는 `EngineScopeUtil` · `GameInstanceSubsystem` · `EditorSubsystem` 의 `getSubsystem<TypeRegistry>()` 나 인자로 받는다. 레지스트리 자체는 내주지 않는다(등록을 부를 수 없다).
        // ------------------------------------------------------------------------------
        /** @brief 엔진이 타입 표를 묶었으면 true 입니다. 묶이기 전(엔진 없는 도구 · 테스트)이면 false 입니다. */
        static bool isBound();
        /** @brief 엔진이 묶은 표가 이 레지스트리이면 true 입니다. 엔진 레지스트리의 세대로 적어 둔 답(`ReflectValueBinding`)을 써도 되는지 가린다. */
        bool isBoundRegistry() const;
        /** @brief 묶인 표에서 `findType` 한 답을 @p pOutType 에 담습니다(미등록이면 nullptr). 묶인 표가 없으면 false 입니다 — 부르는 쪽이 "없음" 으로 적지 않게 가린다. */
        [[nodiscard]] static bool tryFindBoundType( const hashed_string& nameOrFullyQualifiedName, const TypeInfo*& pOutType );
        /** @brief 묶인 표에서 `findEnumByTypeFullyQualifiedName` 한 답을 @p pOutEnum 에 담습니다. 묶인 표가 없으면 false 입니다. */
        [[nodiscard]] static bool tryFindBoundEnum( const hashed_string& fullyQualifiedName, const EnumInfo*& pOutEnum );
        /** @brief 묶인 표에서 개발 전용 반사(`REFLECT( DevReflect )`) 형식까지 찾습니다. 묶인 표가 없거나 미등록이면 nullptr 입니다(`TypeLookupCache::findDevReflect`). */
        static const TypeInfo* findBoundDevReflectType( const hashed_string& fullyQualifiedName );

    private:
        /** @brief 생성 코드의 서술자로 열거형을 등록하고 옛 이름(별칭)을 잇습니다. */
        void registerEnum( const EnumInfoDesc& desc );
        /** @brief TypeInfo를 등록합니다. 값으로 받는다 — 옮겨 넘기면 프로퍼티 목록을 복사하지 않는다. */
        FUNCTION( TestCallable )
        void registerClass( TypeInfo&& info );
        /** @brief EnumInfo를 등록합니다. 값으로 받아 옮겨 담는다(생성 등록은 옮겨 넘겨 열거자 표를 다시 복사하지 않는다, `registerClass` 와 같은 꼴). */
        FUNCTION( TestCallable )
        void registerEnumInfo( EnumInfo&& info );
        /**
         * @brief 지운 타입 이름(`REFLECT( RemovedType = … )`)을 등록합니다. 그 이름의 32 비트 해시는 옛 세이브의 타입 태그에 남아 있어 비워 두지 않는다.
         * @details 새 타입 · enum 이 그 이름이나 해시를 쓰면 등록이 `Reflection.TypeNameHashClash` 오류를 남기고 들이지 않는다. 해시로 찾으면 빈 이름이라
         *          옛 태그를 새 타입으로 잘못 옮기지 않는다. 언리얼 CoreRedirects 의 지운 클래스 기록과 같은 자리다(그쪽은 ini 데이터, 여기는 뒤를 이은 타입의 선언).
         */
        FUNCTION( TestCallable )
        void registerRetiredTypeName( const utf8* pRetiredName );
        /** @brief 이 레지스트리의 `findType` 으로 찾는 해석기입니다. 레지스트리가 살아 있는 동안만 쓴다. */
        TypeResolver makeResolver() const;

        /** @brief 템플릿 인자 타입 T의 TypeInfo를 조회합니다. */
        template <typename T>
        const TypeInfo* findType() const
        {
            return findType( ReflectTypeName::typeFullyQualifiedName<T>() );
        }

    private:
        /**
         * @brief 엔진이 묶은 타입 표입니다. 묶이기 전이면 nullptr 입니다. 위 "문맥 없는 조회" 만 쓴다.
         * @details 이 형식의 서브시스템 칸(`engine::EngineScopeUtil::getSubsystem<TypeRegistry>()` 가 읽는 칸)을 읽는다. 반사 몸통은 Engine 아래 층이라 엔진 창구를 include 하지 못해
         *          이것으로 찾는다. 칸의 정의와 바인딩은 엔진의 등록 줄(`ReflectionSubsystem.cpp`)이 한다.
         */
        static TypeRegistry* findBound();

        /**
         * @brief 별칭(이름을 바꾸기 전의 이름)을 이미 등록된 canonical TypeInfo 에 연결합니다(직렬화와 컴포넌트 키 호환).
         * @details `registerType` 이 서술자의 별칭(`REFLECT( Alias = … )`)마다 부른다. 별칭이 이미 다른 살아 있는 타입을 가리키면 덮지 않고 오류다(`Reflection.TypeAliasConflict`).
         */
        FUNCTION( TestCallable )
        void registerTypeAlias( const utf8* pAliasName, const utf8* pCanonicalName );
        /** @brief 별칭(이름을 바꾸기 전의 이름)을 이미 등록된 canonical EnumInfo 에 연결합니다(`registerEnum` 이 부른다). */
        FUNCTION( TestCallable )
        void registerEnumAlias( const utf8* pAliasName, const utf8* pCanonicalName );

        // 아래 내부 클래스 다섯은 잠금을 모른다 — 칸이 `SW_GUARDED_BY( _mutex )` 라 부르는 쪽이 이 레지스트리의 잠금을 쥐어야 하고, 로그는 남기지 않고 돌려준다
        // (로그 리스너가 레지스트리를 다시 물으면 재귀가 아닌 `spin_lock` 이 멈춘다). 서로 필요한 것은 인자로 받는다.

        /** @brief 자손 찾기의 뿌리 타입 집합입니다. 정의는 TypeRegistry.cpp 다 — 등록 길(차가운 경로)만 쓰므로 헤더가 unordered_set 을 끌지 않게 숨겼다. */
        struct TypeInvalidationRoots;

        /**
         * @class WireNameTable
         * @brief 타입 · enum 이름(정규 이름 · 짧은 이름 · 별칭)의 32 비트 해시 → 이름 표입니다(`findWireTypeNameByHash`). 바이너리 태그가 이 해시를 싣는다.
         * @details 공용 충돌 검사 map 이라 같은 해시의 다른 이름은 들지 않고 등록이 오류를 남긴다(`Reflection.TypeNameHashClash`) — 예전 표는 나중 것이 조용히 이겼다.
         *          언리얼은 태그에 FName(이름 풀 번호 + 글)을, Godot 은 StringName 을 실어 충돌이 없다. 여기는 4 바이트 해시를 싣는 대신 등록에서 충돌을 막는다.
         */
        class WireNameTable
        {
        public:
            /** @brief 항목의 종류입니다. 같은 이름이 종류가 다른 대상을 가리키면(클래스와 enum, 지운 이름의 재사용) 조용한 승자 없이 충돌이다. */
            enum class Category : uint8
            {
                Class,
                Enum,
                Retired,
            };

            /** @brief 이름 하나를 넣습니다. 같은 해시에 다른 이름이 있으면 넣지 않고 처음 충돌을 @p inoutClash 에 적습니다. */
            void assign( const hashed_string& key, const hashed_string& wireName, Category category, string& inoutClash );
            /** @brief 내려가는 이름 @p name 을 뺍니다. 같은 해시에 든 것이 다른 이름이거나 종류가 @p category 가 아니면 남의 항목이라 둡니다. */
            void remove( const hashed_string& name, Category category );
            /** @brief @p nameHash 의 이름입니다. 없거나 지운 이름이면 빈 이름입니다. */
            hashed_string findName( uint32 nameHash ) const;

        private:
            struct Entry
            {
                hashed_string _name; ///< 해시로 찾았을 때의 이름(클래스는 canonical `_name`, enum 은 정규 이름, 지운 이름은 빈 이름)
                Category      _category{ Category::Class };
            };

            NameHashCollisionMap<uint32, Entry> _mapHashToEntry;
        };

        /**
         * @class EditorMetadataTable
         * @brief 개발 전용 생성 단위가 올린 에디터 메타데이터(`TypeEditorMetadataSource`)의 보관소입니다. 배포 구성은 비어 있다.
         * @details 다시 등록하면 새 묶음을 만들고 옛 묶음은 버리지 않고 모아 둔다(밖에서 든 옛 정보 사본이 가리킬 수 있다 — 핫 리로드 한 번에 타입 몇 개 분량이다).
         */
        class EditorMetadataTable
        {
        public:
            /** @brief @p info 와 그 프로퍼티 · 이벤트 · 메서드에 붙입니다. 줄이 없으면(배포 구성 · 적은 것 없음) 아무것도 하지 않아 포인터가 빈 채다. */
            void attach( TypeInfo& info );
            /** @brief 열거형 @p info 에 붙입니다. */
            void attach( EnumInfo& info );

        private:
            unordered_map<hashed_string, unique_ptr<TypeEditorMetadataSet>> _mapType; ///< 타입 정규 이름마다 지금 묶음
            unordered_map<hashed_string, unique_ptr<EnumEditorMetadata>>    _mapEnum; ///< 열거형 정규 이름마다 지금 묶음
            vector<unique_ptr<TypeEditorMetadataSet>>                       _listRetiredType;
            vector<unique_ptr<EnumEditorMetadata>>                          _listRetiredEnum;
        };

        /**
         * @class RegisteredTypeTable
         * @brief 정규 이름 하나당 살아 있는 TypeInfo 하나와, 짧은 이름 · 별칭에서 그 항목으로 가는 표입니다.
         * @details `const TypeInfo*` 를 키로 쓰는 쪽(컴포넌트 풀 등)이 이름을 무엇으로 조회했느냐에 따라 다른 포인터를 받으면 안 되므로, 짧은 이름과 별칭은 복사본이 아니라 정규 이름을 가리킨다.
         *          객체는 옮기지 않고, 모듈을 해제해도 지우지 않고 `_castHeader._bAlive` 를 내린다(묘비). 같은 정규 이름을 다시 등록하면 새 객체로 바꾸고 옛 것은 물러난 판으로 남긴다.
         */
        class RegisteredTypeTable
        {
        public:
            /** @brief 이름 · 별칭으로 찾습니다. 살아 있는 타입이 먼저이고, 없을 때 @p bIncludeDead 이면 묘비를 돌려줍니다 — 해제가 내려가는 타입의 자손을 찾을 때 쓴다. */
            TypeInfo* find( const hashed_string& nameOrFullyQualifiedName, bool bIncludeDead ) const;
            /**
             * @brief 이름으로 답하는 길입니다. `findType` 과, 판정(`TypeInfo::computeDerivedFlags`)이 칸 타입을 찾는 `TypeResolver::_pFind` 가 쓴다. @p pContext 는 이 표입니다.
             * @details 살아 있는 타입만 답하고 개발 전용 반사 형식(`TypeDescFlag::DevReflect`)은 답하지 않는다. 부모 잇기 · 자손 찾기는 `find` 를 직접 써 그 형식의 사슬도 이어진다.
             */
            static const TypeInfo* findAlive( const void* pContext, const hashed_string& name );
            /** @brief 타입을 넣고 넣은 객체를 돌려줍니다. 같은 정규 이름이 있으면 판을 바꾸고 물러난 옛 객체를 @p pOutRetired 에 담습니다(없으면 nullptr). */
            TypeInfo& insert( TypeInfo&& info, const TypeInfo*& pOutRetired );
            /** @brief @p alias 가 @p target 을 가리키게 합니다. 이미 다른 살아 있는 타입의 이름이면 덮지 않고 그 타입의 정규 이름을 돌려줍니다. 이었으면 빈 이름입니다. */
            [[nodiscard]] hashed_string linkAlias( const hashed_string& alias, const TypeInfo& target );
            /** @brief 살아 있는 타입을 담습니다. 개발 전용 반사 형식은 뺀다. */
            void collectAlive( vector<const TypeInfo*>& outListType ) const;
            /** @brief @p moduleName 의 살아 있는 타입을 @p outRoots 에 넣습니다. */
            void collectModule( const hashed_string& moduleName, TypeInvalidationRoots& outRoots ) const;
            /**
             * @brief @p roots 의 타입이거나 그 자손인 살아 있는 타입을 더합니다. 부모 이름을 걸어 올라가 본다 — 타입 수 × 사슬 깊이.
             * @details 상속 캐시를 다시 짓는 범위다. 예전에는 등록 한 번마다 모든 타입을 비워 무관한 키트 하나가 오를 때도 모든 상속 목록이
             *          다시 지어졌다(밖에서 든 `const PropertyInfo*` 가 매달리고 등록이 O(타입²)). 언리얼도 클래스를 다시 올릴 때 그 자식 클래스만 다시 잇는다.
             */
            void collectAffected( const TypeInvalidationRoots& roots, vector<TypeInfo*>& outListType ) const;
            /** @brief 내려가는 모듈의 타입(@p unloading, `collectModule` 이 모은 것)을 묘비로 바꾸고 물러난 판을 비웁니다. 그 이름 · 별칭은 @p wireNameTable 에서도 뺍니다. */
            void retireModule( const hashed_string& moduleName, const TypeInvalidationRoots& unloading, WireNameTable& wireNameTable );
            /** @brief 표의 키입니다. 정규 이름이고, 없으면 짧은 이름입니다. */
            static const hashed_string& getKey( const TypeInfo& info );

        private:
            unordered_map<hashed_string, unique_ptr<TypeInfo>> _mapType;
            unordered_map<hashed_string, hashed_string>        _mapAlias; ///< 짧은 이름과 별칭 → 정규 이름
            /**
             * @brief 다시 등록되어 물러난 옛 판입니다(죽은 채 내용 그대로). 잠금 없이 든 포인터로 읽던 스레드가 끝까지 온전한 내용을 보도록 레지스트리가 사는 동안 지우지 않는다.
             * @details 핫 리로드 한 번에 그 모듈의 타입 수만큼 는다(재등록은 개발 중에만 일어난다). 그 모듈을 내리면 내용만 비운다(`retireModule`).
             */
            vector<unique_ptr<TypeInfo>> _listRetired;
        };

        /**
         * @class RegisteredEnumTable
         * @brief 정규 이름 하나당 살아 있는 EnumInfo 하나와, 모든 이름(정규 이름 · 짧은 이름 · 별칭)에서 그 객체로 가는 표입니다. 옮기지 않고 지우지 않는다(TypeInfo 와 같은 규칙).
         * @details 맵은 밀집 배열이라 값으로 보관하면 enum 이 하나 더 등록되어 배열이 커질 때 모든 EnumInfo 가 옮겨져 `findEnum` 이 반환한
         *          포인터가 죽는다(워커가 씬을 만드는 동안 모듈이 로드되는 경우). 별칭도 같은 객체를 가리킨다 — 복사본이면 핫 리로드로 열거자가 늘어도 별칭 쪽이 이전 목록으로 답한다.
         */
        class RegisteredEnumTable
        {
        public:
            EnumInfo* find( const hashed_string& nameOrFullyQualifiedName ) const;
            /** @brief 열거형을 넣고 넣은 객체를 돌려줍니다. 같은 정규 이름이 있으면 새 객체로 바꾸고 옛 것을 가리키던 이름을 모두 새 것으로 옮깁니다. */
            EnumInfo& insert( EnumInfo&& info );
            /** @brief @p name 이 @p target 을 가리키게 합니다. 이미 다른 열거형의 이름이면 덮지 않고 그 열거형의 정규 이름을 돌려줍니다. 이었으면 빈 이름입니다. */
            [[nodiscard]] hashed_string linkName( const hashed_string& name, EnumInfo& target );
            void                        collect( vector<const EnumInfo*>& outListEnum ) const;
            /** @brief 내려가는 모듈의 이름을 뺍니다(@p wireNameTable 에서도). 객체는 묘비로 남는다. */
            void retireModule( const hashed_string& moduleName, WireNameTable& wireNameTable );

        private:
            unordered_map<hashed_string, unique_ptr<EnumInfo>> _mapEnum;
            unordered_map<hashed_string, EnumInfo*>            _mapName;
            vector<unique_ptr<EnumInfo>>                       _listRetired; ///< 다시 등록되어 물러난 옛 판(내용 그대로). 든 포인터의 읽기가 끝까지 온전하도록 레지스트리가 사는 동안 지우지 않는다
        };

        /**
         * @class InheritanceCacheBuilder
         * @brief 바뀐 타입과 그 자손의 부모 링크 · 조상 표 · 상속 목록 · 판정을 다시 잇습니다. 배치 안이면 바뀐 타입만 모으고 배치 끝이 자손을 한 번에 찾는다(등록마다 찾으면 배치가 O(타입²) 이다).
         */
        class InheritanceCacheBuilder
        {
        public:
            InheritanceCacheBuilder();

            void beginBatch() { ++_batchDepth; }
            /** @brief 배치를 닫습니다. 가장 바깥 배치면 모은 타입과 자손을 다시 잇고 @p outListRebuilt 에 담습니다. */
            void endBatch( const RegisteredTypeTable& registeredTypeTable, vector<TypeInfo*>& outListRebuilt );
            /** @brief @p changed 의 내용이나 이름이 바뀌었습니다. 배치 밖이면 그 자리에서 다시 잇고 @p outListRebuilt 에 담습니다. */
            void markChanged( const TypeInfo& changed, const RegisteredTypeTable& registeredTypeTable, vector<TypeInfo*>& outListRebuilt );
            /** @brief 배치 안에서 물러난 판을 뿌리에서 뺍니다. 자손 찾기의 뿌리는 새 판이다. */
            void removeRetired( const TypeInfo* pRetired );
            /**
             * @brief @p listType 의 부모 포인터 · 조상 표 · 상속 목록 · 판정을 새 값으로 바꿉니다(상속 목록은 새 판을 지어 원자 교체 — `TypeInfo::InheritedPropertySlot`).
             * @details 이것들을 쓰는 쪽은 이 함수 하나다(레지스트리 타입). 읽기(캐스트 · 사슬 걷기 · 상속 목록)는 잠금 없이 원자값만 보고, 비는 틈이 없다.
             */
            void   rebuild( const vector<TypeInfo*>& listType, const RegisteredTypeTable& registeredTypeTable );
            uint64 getRebuiltCount() const { return _rebuiltCount; }

        private:
            unique_ptr<TypeInvalidationRoots> _pBatchRoot; ///< 이 배치에서 다시 등록됐거나 별칭이 붙은 타입. 생성자가 만들고 비지 않는다
            uint64                            _rebuiltCount{ 0 };
            uint32                            _batchDepth{ 0 };
        };

        /**
         * @brief @p listType(다시 이은 타입)의 사슬 순환 · 가려진 기반 칸 · 필드 해시 충돌 · 인터페이스 겹침을 알립니다.
         * @details 잠금 밖에서 부른다 — 로그 리스너가 레지스트리를 다시 잠근다. 다시 잇기는 `InheritanceCacheBuilder::rebuild` 가 잠금 안에서 이미 끝냈다.
         */
        void reportInheritanceProblems( const vector<TypeInfo*>& listType ) const SW_EXCLUDES_LOCK( _mutex );

        /** @brief 살아 있는 타입입니다(`forEachType`). 부르는 쪽이 잠금 밖에서 돈다 — 방문 안에서 레지스트리를 다시 찾아도 잠금이 겹치지 않고, 포인터는 레지스트리 수명 동안 산다(묘비). */
        vector<const TypeInfo*> collectAliveTypes() const;
        /** @brief 등록된 열거형입니다(`forEachEnum`, `collectAliveTypes` 와 같은 규칙). */
        vector<const EnumInfo*> collectEnums() const;
        /** @brief @p pBaseType 의 살아 있는 파생 타입입니다(자신은 뺀다). nullptr 이면 비었습니다. */
        vector<const TypeInfo*> collectDerivedTypes( const TypeInfo* pBaseType ) const;

    private:
        mutable spin_lock _mutex;
        /** @brief 모든 타입 공급자가 등록을 끝냈는지 나타냅니다(`markAllModuleTypesRegistered`). 기동 스레드가 쓰고 씬을 읽는 쪽이 읽습니다. */
        atomic<bool>                                     _bAllModuleTypesRegistered{ false };
        RegisteredTypeTable _registeredTypeTable         SW_GUARDED_BY( _mutex );
        RegisteredEnumTable _registeredEnumTable         SW_GUARDED_BY( _mutex );
        WireNameTable _wireNameTable                     SW_GUARDED_BY( _mutex );
        EditorMetadataTable _editorMetadataTable         SW_GUARDED_BY( _mutex );
        InheritanceCacheBuilder _inheritanceCacheBuilder SW_GUARDED_BY( _mutex );

        SW_SUBSYSTEM_SLOT( TypeRegistry, Required, GameVisible );
    };
} // namespace sw
