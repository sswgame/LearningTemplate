/**
 * @file ComponentPoolTable.h
 * @brief 씬 하나의 컴포넌트 풀 표입니다. 타입마다 항목(`ComponentPoolEntry` — 블록 풀과 버킷) 하나를 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/PoolAllocator.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class Component;
    struct ObjectPoolUsage;
    struct TypeInfo;

    /**
     * @struct ComponentPoolEntry
     * @brief 정확한 타입 하나의 컴포넌트 풀과 버킷(그 타입 인스턴스 목록)입니다. 저장소가 타입 정규 이름마다 하나 가지며, 주소는 저장소가 죽을 때까지 그대로입니다.
     * @details 매니저의 타입별 순회(`forEachComponentOfType`)는 오브젝트를 훑지 않고 이 버킷들을 돈다. 버킷마다 `_pType->isDerivedFrom( 찾는 타입 )` 을
     *          한 번 묻는다(언리얼 `GetObjectsOfClass` 의 정확한 클래스 버킷과 파생 열거). 풀과 같은 정규 이름 키라 맵을 하나 더 두지 않는다.
     *
     *          `_pType` 은 버킷이 비어 있지 않을 때만 값이 있다. 비면 nullptr 로 놓는다. 모듈 언로드 전에 `destroyComponentsOfModule` 이 그 모듈 타입의
     *          인스턴스를 모두 지우므로, 언로드된 모듈의 `TypeInfo` 를 가리키는 버킷이 구조적으로 생기지 않는다(묘비 처리를 따로 두지 않는다).
     *          풀과 버킷 벡터의 용량과 항목은 남긴다(같은 타입을 스폰하고 지우기를 거듭하는 게임이 매번 할당하지 않게).
     */
    struct ComponentPoolEntry
    {
        /** @brief 오브젝트 · 컴포넌트 풀의 청크를 세는 용도입니다(`GameObjectRegistry` 의 오브젝트 풀도 이 값). 청크는 스폰한 쪽(게임 · 에디터 · 씬 로드)이 함께 쓴다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Scene;

        PoolAllocator      _pool;          ///< 그 타입의 블록 풀이다. 자체 잠금이 있어 반납은 저장소 잠금 밖에서 한다
        vector<Component*> _listComponent; ///< 버킷이다. 저장소 `_mutex` 아래에서만 바뀐다. 순서는 약속하지 않는다(제거가 마지막 원소를 빈 자리로 옮긴다)
        const TypeInfo*    _pType;         ///< 버킷의 타입이다. 버킷이 비면 nullptr 이다
        /** @brief 블록 크기 @p typeSize · 정렬 @p alignment 의 풀로 만듭니다(`alignas( 32 )` 컴포넌트가 어긋난 주소에 지어지지 않게). 버킷은 비어 있습니다. */
        ComponentPoolEntry( size_t typeSize, size_t alignment )
            : _pool{ typeSize, kMemoryTag, 64u, alignment }
            , _listComponent{}
            , _pType{ nullptr }
        {
        }

        ComponentPoolEntry( const ComponentPoolEntry& )            = delete;
        ComponentPoolEntry& operator=( const ComponentPoolEntry& ) = delete;
    };

    /**
     * @class ComponentPoolTable
     * @brief 타입 정규 이름마다 하나인 컴포넌트 항목(`ComponentPoolEntry`)의 표와, 항목의 버킷에 컴포넌트를 넣고 빼는 일입니다. `GameObjectRegistry` 가 하나 가진다.
     * @details 잠금을 모른다. 레지스트리가 `SW_GUARDED_BY( _mutex )` 로 들고 있어 고치는 메서드는 배타 잠금, const 메서드는 공유 잠금 아래에서만 부를 수 있다(스레드 안전 분석).
     *          항목은 한 번 만들면 표가 죽을 때까지 같은 주소에 있다. 컴포넌트가 `_pPoolEntry` 로 자기 항목을 들고 있어 반납은 표를 찾지 않는다.
     *          언리얼 `GetObjectsOfClass` 의 클래스별 버킷 · 유니티 DOTS 의 아키타입 청크 목록 자리다.
     */
    class SW_API ComponentPoolTable
    {
    public:
        ComponentPoolTable()                                       = default;
        ComponentPoolTable( const ComponentPoolTable& )            = delete;
        ComponentPoolTable& operator=( const ComponentPoolTable& ) = delete;

        /**
         * @brief 타입별 항목(풀과 버킷)을 얻거나 만듭니다. 타입이 없거나 정규 이름이 비었으면 nullptr 입니다.
         * @details 키는 정규 이름이고 TypeInfo 포인터가 아니다. 재등록은 같은 객체에 덮어써서 주소가 고정이지만 레지스트리 밖 사본도
         *          있을 수 있으므로, 재등록에도 변하지 않는 정규 이름을 쓴다. 포인터로 키를 잡아 한 클래스에 `TypeInfo` 가 둘이 되면
         *          생성할 때와 해제할 때가 서로 다른 풀을 가리켜 `PoolAllocator::free` 의 "Pointer does not belong to any allocated chunk"
         *          단언이 걸린다. 같은 이유로 버킷도 같은 항목에 둔다(한 클래스의 인스턴스가 두 버킷으로 갈리지 않는다).
         */
        ComponentPoolEntry* getOrCreate( const TypeInfo* pTypeInfo, size_t typeSize, size_t alignment );
        /** @brief 항목이 있는 컴포넌트를 자기 항목의 버킷 끝에 넣습니다. 버킷이 비어 있었으면 `_pType` 을 그 컴포넌트의 타입으로 채웁니다. */
        void addToBucket( Component* pComp );
        /** @brief 버킷에 든 컴포넌트를 뺍니다(마지막 원소를 빈 자리로 옮긴다). 버킷이 비면 `_pType` 을 놓아 언로드된 모듈의 `TypeInfo` 를 가리키지 않게 합니다. */
        void removeFromBucket( Component* pComp );
        /** @brief 항목을 처음 나온 순서로 돌려줍니다. 타입별 순회(`visitComponentsOfType`)가 이 목록을 돈다. */
        const vector<ComponentPoolEntry*>& getEntries() const { return _listEntry; }
#if defined( SW_DO_CHECKS )
        /** @brief 타입(정규 이름)마다 풀 사용량을 @p outListUsage 뒤에 더합니다. */
        void appendPoolUsage( vector<ObjectPoolUsage>& outListUsage ) const;
#endif
        /** @brief 모든 항목의 풀을 비웁니다. 항목 · 버킷 용량은 남긴다(같은 타입을 다시 스폰할 때 할당하지 않게). 버킷은 이미 비어 있어야 합니다. */
        void clearPools();

    private:
        unordered_map<hashed_string, unique_ptr<ComponentPoolEntry>> _mapEntry;  ///< 키는 타입 정규 이름이다(`getOrCreate` 설명 참고)
        vector<ComponentPoolEntry*>                                  _listEntry; ///< 항목을 처음 나온 순서로 둔다
    };
} // namespace sw
