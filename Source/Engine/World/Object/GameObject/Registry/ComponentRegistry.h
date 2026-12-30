/**
 * @file ComponentRegistry.h
 * @brief 타입별 컴포넌트 레지스트리입니다 — "그 타입의 컴포넌트를 모두" 를 씬 전체를 훑지 않고 돌려줍니다.
 *
 * [왜 필요한가]
 * `GameObjectManager::forEachComponentOfType` 은 모든 오브젝트를 공유 잠금 아래 훑고 오브젝트마다 타입 검사를 합니다. 빛 찾기가 그랬을 때
 * 큐브 20,000 개 벤치에서 게임 스레드 7.6 ms 중 2.9 ms 를 썼고, 상호작용 하는 쪽 하나가 그 훑기로 대상을 찾을 때 Release 오브젝트 10,000 개에서
 * 틱이 약 200 us 늘었습니다. 찾지 말고 등록받습니다 — 언리얼이 `TObjectIterator` 대신 서브시스템이 등록받은 목록을
 * 쓰는 것과 같습니다. 프레임 비용이 "씬의 오브젝트 수" 가 아니라 "그 타입의 수" 가 됩니다.
 *
 * [규약]
 * - 목록을 가지는 형식은 클래스 본문에 `SW_REGISTERED_COMPONENT( T )` 를 적습니다(`EngineFwd.h`). 그 형식과 파생의 인스턴스는 등록될 때 저절로 오르고 해제될 때 내립니다
 *   (`Component::dispatchRegister` · `dispatchUnregister`). 손으로 올리는 길은 없고, 표시가 없는 T 를 찾으면 컴파일되지 않습니다. 두 훅은 등록마다 정확히 한 번이라
 *   (해체는 `destroyComponentInstance` 하나를 지난다) 핫 리로드 · 모듈 해제 · 씬 내리기에서도 목록이 맞습니다. 에디터(플레이 전)에서도 찾아집니다.
 * - 키는 표시한 타입(`T::StaticType()` 의 정규 이름)과 칸 번호입니다. 파생은 조상의 목록에도 듭니다(자기 목록은 자기도 표시할 때만).
 *   정규 이름이라 모듈을 다시 올려 `TypeInfo` 주소가 바뀌어도 같은 칸입니다.
 * - 칸(`channel`)은 한 타입 안의 하위 목록입니다(빛은 종류 — 방향광 · 점광 · 스포트, `Component::getRegistryChannel`).
 * - 목록은 등록 순서를 지키고, 빼도 남은 것의 순서가 그대로입니다(모두 도는 순회가 실행마다 같다). 하나를 고를 때는 등록 순서에 기대지 않습니다 —
 *   씬에 하나여야 하는 것은 `findUnique`(둘이면 오류 · nullptr), 여럿이 맞는 것은 부르는 쪽이 기준(가장 밝은 것 · 가까운 것 · 대상 핸들)을 둡니다.
 * - 활성 여부는 부르는 쪽이 봅니다(`Component::isActiveInHierarchy`). 레지스트리는 "무엇이 있나" 만 압니다.
 * - 항목은 컴포넌트 핸들(오브젝트 id + 컴포넌트 id — 다시 쓰지 않는 id 라 세대와 같다)을 함께 듭니다. 프레임을 넘겨 들 것은 핸들로 들고 매니저로 풉니다.
 *
 * @note 락은 `PrimitiveRegistry` 와 같이 가장 안쪽입니다. 등록 · 해제는 매니저 락 안에서 불릴 수 있습니다. 조회는 잠그지 않습니다 —
 *       목록이 바뀌는 등록 · 해제는 틱 밖(구조 변경은 틱 뒤로 미뤄진다)에서만 일어나므로 병렬 틱 중의 조회와 겹치지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

namespace sw
{
    struct TypeInfo;

    class Component;

    /**
     * @class ComponentRegistry
     * @brief 씬(`GameObjectManager`) 하나의 타입별 컴포넌트 목록입니다. 소유하지 않습니다(수명은 GameObject 가 쥡니다).
     */
    class SW_API ComponentRegistry
    {
    public:
        /** @brief 등록된 컴포넌트 하나입니다. */
        struct Entry
        {
            Component*      _pComponent{};
            ComponentHandle _handle;
            uint64          _serial{ 0 }; ///< 칸 안의 등록 순번(목록에서 오름차순 — 뺄 자리를 이분 검색으로 찾는다)
        };

        /**
         * @brief 한 칸의 목록을 `T*` 로 보는 창입니다. 등록 · 해제가 일어나면 버립니다(그 사이에만 씁니다).
         * @details @p bPort 면 칸에 든 컴포넌트마다 인터페이스 표에서 포트를 찾아 낸다(`findPort` — 인터페이스 칸), 아니면 컴포넌트 자신이다(형식 칸).
         */
        template <typename T, bool bPort>
        class EntryView
        {
        public:
            /** @brief 항목을 `T*` 로 내는 반복자입니다. */
            class Iterator
            {
            public:
                Iterator( const Entry* pEntry, const TypeInfo* pInterface )
                    : _pEntry{ pEntry }
                    , _pInterface{ pInterface }
                {
                }
                T*        operator*() const { return project( *_pEntry, _pInterface ); }
                Iterator& operator++()
                {
                    ++_pEntry;
                    return *this;
                }
                bool operator==( const Iterator& other ) const { return _pEntry == other._pEntry; }
                bool operator!=( const Iterator& other ) const { return _pEntry != other._pEntry; }

            private:
                const Entry*    _pEntry;
                const TypeInfo* _pInterface;
            };

            /** @brief @p pInterface 는 포트 창(`bPort`)의 인터페이스이고 형식 칸이면 nullptr 입니다. */
            EntryView( const vector<Entry>& listEntry, const TypeInfo* pInterface )
                : _pListEntry{ &listEntry }
                , _pInterface{ pInterface }
            {
            }
            Iterator begin() const { return Iterator( _pListEntry->data(), _pInterface ); }
            Iterator end() const { return Iterator( _pListEntry->data() + _pListEntry->size(), _pInterface ); }
            size_t   size() const { return _pListEntry->size(); }
            bool     empty() const { return _pListEntry->empty(); }
            /** @brief 등록 순서로 @p index 번째입니다. */
            T* operator[]( size_t index ) const { return project( ( *_pListEntry )[index], _pInterface ); }
            /** @brief 등록 순서로 @p index 번째의 핸들입니다. */
            ComponentHandle getHandle( size_t index ) const { return ( *_pListEntry )[index]._handle; }
            /** @brief 등록 순서로 @p index 번째 항목의 컴포넌트입니다(로그 · 핸들용 — 포트 창의 계약은 `T*` 로 쓴다). */
            const Component* getComponent( size_t index ) const { return ( *_pListEntry )[index]._pComponent; }

        private:
            static T* project( const Entry& entry, const TypeInfo* pInterface )
            {
                if constexpr ( bPort )
                    return static_cast<T*>( findPort( entry, pInterface ) );
                else
                    return static_cast<T*>( entry._pComponent );
            }

            const vector<Entry>* _pListEntry;
            const TypeInfo*      _pInterface;
        };
        /** @brief 형식 T 의 칸을 `T*` 로 보는 창입니다(`getAll`). */
        template <typename T>
        using View = EntryView<T, false>;
        /** @brief 인터페이스 I 의 칸을 `I*`(각 컴포넌트의 포트)로 보는 창입니다(`getAllInterfaces`). */
        template <typename I>
        using InterfaceView = EntryView<I, true>;

        ComponentRegistry();
        ~ComponentRegistry();

        ComponentRegistry( const ComponentRegistry& )            = delete;
        ComponentRegistry& operator=( const ComponentRegistry& ) = delete;

        /**
         * @brief @p component 를 형식(조상 포함)이 표시한 목록(`SW_REGISTERED_COMPONENT`, 칸 `getRegistryChannel`)과 내보내는 인터페이스(`PROPERTY( Interface )`) 칸(0)에 올립니다. `Component::dispatchRegister` 가 부른다.
         * @details 언리얼 `UInterface` 로 찾는 쪽이 객체를 훑는 대신 등록받은 목록을 쓰는 자리다 — 인터페이스로 찾는 씬 전체 조회(`getAllInterfaces`)가 씬을 훑지 않는다.
         */
        void addComponent( Component& component );
        /** @brief `addComponent` 의 반대입니다. 남은 것의 순서는 그대로입니다. 멱등입니다. `Component::dispatchUnregister` 가 부른다. */
        void removeComponent( const Component& component );
        /** @brief 인터페이스 I 를 내보내는 컴포넌트들의 포트(등록 순서)입니다. 없으면 빈 창입니다. */
        template <typename I>
        InterfaceView<I> getAllInterfaces() const
        {
            const TypeInfo* pInterface = I::StaticType();
            return InterfaceView<I>( findEntries( computeTypeKey( pInterface ), 0 ), pInterface );
        }

        /** @brief 타입 T 의 칸 @p channel 에 등록된 것(등록 순서)입니다. 없으면 빈 창입니다. */
        template <typename T>
        View<T> getAll( uint32 channel = 0 ) const
        {
            static_assert( HasRegistryList<T>::value, "T has no registry list - put SW_REGISTERED_COMPONENT( T ) in the component class body" );
            return View<T>( findEntries( computeTypeKey( T::StaticType() ), channel ), nullptr );
        }
        /**
         * @brief 씬에 하나여야 하는 T(칸 @p channel) 가운데 @p isCounted 를 만족하는 것입니다. 없으면 nullptr 입니다.
         * @details 둘 이상이면 오류(`ComponentRegistry.DuplicateUnique`, 타입마다 한 번)를 남기고 nullptr 이다 — 등록 순서로 첫 것을 고르지 않는다
         *          (언리얼 `GetActorOfClass` 의 "첫 것" 은 레벨이 둘째를 들이면 조용히 바뀐다). @p isCounted 는 `bool ( const T& )` 입니다(활성 · 열림 같은 셀 조건).
         */
        template <typename T, typename TPredicate>
        T* findUnique( TPredicate&& isCounted, uint32 channel = 0 ) const
        {
            T* pFound = nullptr;
            for ( T* pComponent : getAll<T>( channel ) )
            {
                if ( isCounted( static_cast<const T&>( *pComponent ) ) == false )
                    continue;
                if ( pFound != nullptr )
                {
                    reportDuplicateUnique( T::StaticType(), *pFound, *pComponent );
                    return nullptr;
                }
                pFound = pComponent;
            }
            return pFound;
        }
        /** @brief 조건 없는 `findUnique` 입니다 — 등록된 T 가 둘 이상이면 오류 · nullptr 입니다. */
        template <typename T>
        T* findUnique( uint32 channel = 0 ) const
        {
            return findUnique<T>( []( const T& )
            { return true; }, channel );
        }
        /** @brief 켜진(지우는 중이 아니고 `isActiveInHierarchy`) T 가운데 씬에 하나인 것입니다. 둘 이상이면 `findUnique` 처럼 오류 · nullptr 입니다(하늘 · 안개 · 바람 같은 씬 전역). */
        template <typename T>
        T* findUniqueActive( uint32 channel = 0 ) const
        {
            return findUnique<T>( []( const T& component )
            { return component.isPendingDestroy() == false && component.isActiveInHierarchy(); }, channel );
        }
        /** @brief @p handle 의 컴포넌트가 타입 T 의 칸 @p channel 에 등록되어 있으면 true 입니다(지워진 컴포넌트의 핸들이면 false). */
        template <typename T>
        bool isRegistered( ComponentHandle handle, uint32 channel = 0 ) const
        {
            static_assert( HasRegistryList<T>::value, "T has no registry list - put SW_REGISTERED_COMPONENT( T ) in the component class body" );
            return containsHandle( computeTypeKey( T::StaticType() ), channel, handle );
        }

    private:
        /** @brief 한 (타입, 칸) 의 목록입니다. */
        struct Bucket
        {
            vector<Entry>                           _listEntry{};            ///< 등록 순서
            unordered_map<const Component*, uint64> _mapComponentToSerial{}; ///< 컴포넌트 → 등록 순번. 등록 여부를 목록을 훑지 않고 안다
            uint64                                  _nextSerial{ 0 };
        };

        void addEntry( uint32 typeKey, uint32 channel, Component* pComponent );
        void removeEntry( uint32 typeKey, uint32 channel, const Component* pComponent );
        /** @brief @p component 가 등록되는 (타입 키, 칸)마다 @p apply(`addEntry` · `removeEntry`)를 부릅니다. 형식 칸은 컴포넌트의 칸, 인터페이스 칸은 0 입니다. */
        template <typename TComponent>
        void                 forEachEntryKey( TComponent& component, void ( ComponentRegistry::*apply )( uint32, uint32, TComponent* ) );
        const vector<Entry>& findEntries( uint32 typeKey, uint32 channel ) const;
        bool                 containsHandle( uint32 typeKey, uint32 channel, ComponentHandle handle ) const;
        Bucket*              findBucket( uint32 typeKey, uint32 channel ) const;
        /** @brief (타입, 칸) 을 이은 칸 키입니다. */
        static uint64 makeBucketKey( uint32 typeKey, uint32 channel ) { return ( static_cast<uint64>( typeKey ) << 32 ) | channel; }
        /** @brief `findUnique` 가 둘째를 만났을 때의 오류입니다(타입마다 한 번 — 프레임마다 도는 길이 쏟아내지 않는다). */
        static void reportDuplicateUnique( const TypeInfo* pType, const Component& first, const Component& second );
        /** @brief 항목 컴포넌트의 인터페이스 @p pInterface 포트입니다(`Component::findInterfacePort` — 이 헤더는 `Component` 를 전방 선언만 한다). */
        static void* findPort( const Entry& entry, const TypeInfo* pInterface );
        /** @brief 레지스트리의 키입니다 — 타입의 정규 이름 해시입니다. nullptr 이면 0 입니다. */
        static uint32 computeTypeKey( const TypeInfo* pType );

    private:
        /** @brief (타입, 칸) 마다 하나입니다(키 = `makeBucketKey`). 주소가 움직이지 않게 따로 잡습니다 — 받아 간 창이 다른 칸의 등록으로 무너지지 않는다. */
        unordered_map<uint64, unique_ptr<Bucket>> _mapBucket;
        /** @brief 등록 · 해제를 지킵니다(가장 안쪽 락). */
        mutable mutex _mutex;
    };
} // namespace sw
