/**
 * @file LRUCache.h
 * @brief 쓴 순서(앞이 가장 오래 안 씀)를 함께 드는 해시 맵입니다. 예산 캐시의 퇴출 순서(LRU) 한 벌입니다.
 * @details 언리얼 `TLruCache`(키 집합 + 엔트리의 앞 · 뒤 번호) · Java `LinkedHashMap( accessOrder )` 와 같은 자리다. 얼마를 남길지(바이트 · 개수 · 지금 쓰는 중인지)는 주인이
 *          정하고, 이 형식은 순서와 조회만 든다.
 *
 *          엔트리는 밀집 해시 표(`internal::DenseHashTable`)의 노드 그 자체이고 앞 · 뒤는 4 바이트 번호다. 순서를 새로 해도 할당이 없다. 순회(`begin()`)는 쓴 순서다.
 *          키 → 번호 맵을 따로 들면 지울 때 지운 키와 옮겨 온 엔트리의 키를 한 번씩 더 해시한다. 노드가 해시 태그를 들고 있어 넣기 · 찾기 · 지우기 모두 키 해시가 한 번이다.
 *          std 짝이 없는 형식이라 `SW_ENABLE_STL_CONTAINER` 구성에서도 같은 표를 쓴다.
 *          주의: `erase` 는 마지막 엔트리를 빈 자리로 옮긴다(`unordered_map` 과 같은 규칙). 값의 주소 · 반복자는 삽입 · 삭제를 넘겨 쥐지 않는다. 걸으며 지울 때는
 *          `erase( it )` 가 돌려준 다음 반복자를 쓴다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/DenseHashTable.h"
#include "Core/Hash/Hash.h"

namespace sw
{
    template <typename Key, typename T, typename Hash>
    class LRUCache;

    namespace internal
    {
        /**
         * @brief `LRUCache` 의 엔트리이자 밀집 해시 표의 노드입니다(키 · 값, 충돌 체인 · 해시 태그, 쓴 순서의 앞 · 뒤 번호).
         * @details 순회가 이 노드를 그대로 내주므로 링크 칸은 private 이다. 쓰는 곳은 `_key` · `_value` 만 본다.
         */
        template <typename Key, typename T>
        struct LRUCacheNode
        {
            Key _key;
            T   _value;

            // NOLINTNEXTLINE(modernize-pass-by-value): 넣는 쪽이 늘 `const Key&` 를 전달한다 — 값으로 받으면 복사 하나에 이동이 하나 더 붙는다
            LRUCacheNode( const Key& key, T&& value, uint32 next, uint32 tag )
                : _key{ key }
                , _value{ std::move( value ) }
                , _next{ next }
                , _tag{ tag }
                , _older{ constant::InvalidIndex::kUint32 }
                , _newer{ constant::InvalidIndex::kUint32 }
            {
            }

            SW_INLINE const Key& getKey() const noexcept { return _key; }

        private:
            template <typename>
            friend class DenseHashIndex;
            template <typename, typename, typename, typename>
            friend class DenseHashTable;
            template <typename, typename, typename>
            friend class sw::LRUCache;

            uint32 _next;  ///< 충돌 체인에서 다음 노드 번호(표가 쓴다)
            uint32 _tag;   ///< 접은 해시(표가 쓴다)
            uint32 _older; ///< 이보다 먼저 쓴 엔트리의 번호(가장 오래면 빈 번호)
            uint32 _newer; ///< 이보다 나중에 쓴 엔트리의 번호(가장 최근이면 빈 번호)
        };
    } // namespace internal

    template <typename Key, typename T>
    struct is_bitwise_relocatable<internal::LRUCacheNode<Key, T>> : std::bool_constant<is_bitwise_relocatable_v<Key> && is_bitwise_relocatable_v<T>>
    {
    };

    /**
     * @class LRUCache
     * @brief 키 → 값 맵이면서 쓴 순서를 듭니다. 넣기 · 찾기 · 순서 새로 하기 · 지우기가 모두 키 해시 한 번입니다.
     */
    template <typename Key, typename T, typename Hash = DefaultHash<Key>>
    class LRUCache : private internal::DenseHashTable<Key, internal::LRUCacheNode<Key, T>, Hash, std::equal_to<>>
    {
        using Base = internal::DenseHashTable<Key, internal::LRUCacheNode<Key, T>, Hash, std::equal_to<>>;

    public:
        /** @brief 순회가 내주는 엔트리 하나입니다(`_key` · `_value`). */
        using Entry = internal::LRUCacheNode<Key, T>;

        /** @brief 쓴 순서(가장 오래 안 쓴 것부터)로 도는 상수 반복자입니다. */
        class const_iterator
        {
        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type        = Entry;
            using difference_type   = ptrdiff_t;
            using pointer           = const Entry*;
            using reference         = const Entry&;

            const_iterator( const LRUCache* pMap, uint32 index )
                : _pMap{ pMap }
                , _index{ index }
#if defined( SW_DO_CHECKS )
                , _generation{ pMap->getIteratorGeneration() }
#endif
            {
            }

            const_iterator& operator++()
            {
                assertGeneration();
                _index = _pMap->_listDenseData[_index]._newer;
                return *this;
            }

            reference operator*() const
            {
                assertGeneration();
                return _pMap->_listDenseData[_index];
            }
            pointer operator->() const
            {
                assertGeneration();
                return &_pMap->_listDenseData[_index];
            }
            bool operator==( const const_iterator& other ) const { return _index == other._index; }
            bool operator!=( const const_iterator& other ) const { return _index != other._index; }

        private:
            friend LRUCache;

            /** @brief 만든 뒤 넣기 · 지우기 · 비우기가 엔트리 자리를 옮겼으면 단언합니다(`unordered_map` 이터레이터와 같은 세대 검사). */
            void assertGeneration() const noexcept
            {
#if defined( SW_DO_CHECKS )
                _pMap->assertIteratorGeneration( _generation );
#endif
            }

        private:
            const LRUCache* _pMap;
            uint32          _index; ///< 엔트리 번호. 끝이면 `kNoEntry`
#if defined( SW_DO_CHECKS )
            uint32 _generation; ///< 만들 때의 표 세대
#endif
        };

    public:
        LRUCache()
            : Base{}
            , _oldest{ kNoEntry }
            , _newest{ kNoEntry }
        {
        }
        LRUCache( const LRUCache& )            = default;
        LRUCache& operator=( const LRUCache& ) = default;
        /** @brief 옮겨 온 쪽은 빈 맵이 됩니다(순서의 처음 · 끝이 사라진 엔트리를 가리키지 않게). */
        LRUCache( LRUCache&& other ) noexcept
            : Base{ static_cast<Base&&>( other ) } // 기반 몫만 옮긴다. 아래 순서 칸은 아직 그대로다
            , _oldest{ std::exchange( other._oldest, kNoEntry ) }
            , _newest{ std::exchange( other._newest, kNoEntry ) }
        {
        }
        LRUCache& operator=( LRUCache&& other ) noexcept
        {
            if ( this != &other )
            {
                Base::operator=( static_cast<Base&&>( other ) ); // 기반 몫만 옮긴다. 아래 순서 칸은 아직 그대로다
                _oldest = std::exchange( other._oldest, kNoEntry );
                _newest = std::exchange( other._newest, kNoEntry );
            }
            return *this;
        }

        using Base::empty;
        using Base::size;

        /** @brief 쓴 순서의 처음(가장 오래 안 쓴 것)입니다. */
        const_iterator begin() const
        {
            SW_SCOPED_RACE( Read, *this );
            return const_iterator( this, _oldest );
        }
        const_iterator end() const
        {
            SW_SCOPED_RACE( Read, *this );
            return const_iterator( this, kNoEntry );
        }

        /** @brief 키의 값을 찾습니다(순서는 그대로). 없으면 nullptr 입니다. */
        T* find( const Key& key )
        {
            SW_SCOPED_RACE( Read, *this );
            const uint32 index = findIndex( key );
            return index != kNoEntry ? &this->_listDenseData[index]._value : nullptr;
        }

        /** @brief 키의 값을 찾습니다(순서는 그대로). 없으면 nullptr 입니다. */
        const T* find( const Key& key ) const
        {
            SW_SCOPED_RACE( Read, *this );
            const uint32 index = findIndex( key );
            return index != kNoEntry ? &this->_listDenseData[index]._value : nullptr;
        }

        /** @brief 키의 값을 찾아 가장 최근에 쓴 것으로 옮깁니다. 없으면 nullptr 입니다. 순서를 고치므로 쓰기다. */
        T* touch( const Key& key )
        {
            SW_SCOPED_RACE( Write, *this );
            const uint32 index = findIndex( key );
            if ( index == kNoEntry )
                return nullptr;
            markNewest( index );
            return &this->_listDenseData[index]._value;
        }

        /** @brief 키가 없으면 @p value 를 넣고, 있으면 값을 바꿉니다. 어느 쪽이든 가장 최근에 쓴 것이 됩니다. */
        T& insertOrAssign( const Key& key, T value )
        {
            SW_SCOPED_RACE( Write, *this );
            const pair<uint32, bool> slot = this->getOrCreateNode( key, [&key, &value]( uint32 next, uint32 tag )
            { return Entry( key, std::move( value ), next, tag ); } );
            if ( slot.second )
            {
                linkNewest( slot.first );
                return this->_listDenseData[slot.first]._value;
            }
            markNewest( slot.first );
            this->_listDenseData[slot.first]._value = std::move( value );
            return this->_listDenseData[slot.first]._value;
        }

        /** @brief 키의 엔트리를 지웁니다. 있었으면 true 입니다. */
        bool erase( const Key& key )
        {
            SW_SCOPED_RACE( Write, *this );
            const uint32 index = findIndex( key );
            if ( index == kNoEntry )
                return false;
            removeEntry( index );
            return true;
        }

        /** @brief 반복자가 가리키는 값입니다. 걸으며 고치거나, 지우기 전에 꺼내 잠금 밖에서 놓을 때 씁니다(순서는 그대로). */
        T& valueAt( const_iterator it )
        {
            SW_SCOPED_RACE( Read, *this ); // 원소 하나를 고치는 접근이라 `vector::operator[]` 처럼 읽기 가드다
            it.assertGeneration();
            return this->_listDenseData[it._index]._value;
        }

        /** @brief 반복자가 가리키는 엔트리를 지우고 쓴 순서의 다음을 돌려줍니다. */
        const_iterator erase( const_iterator it )
        {
            SW_SCOPED_RACE( Write, *this );
            it.assertGeneration();
            const uint32 index     = it._index;
            const uint32 lastIndex = static_cast<uint32>( this->_listDenseData.size() - 1 );
            uint32       newer     = this->_listDenseData[index]._newer;
            removeEntry( index );
            if ( newer == lastIndex )
                newer = index; // 다음 엔트리가 배열 끝에 있었다 — 지운 자리로 옮겨 왔다
            return const_iterator( this, newer );
        }

        /** @brief 모두 지웁니다. 용량은 남깁니다. */
        void clear()
        {
            SW_SCOPED_RACE( Write, *this );
            Base::clear();
            _oldest = kNoEntry;
            _newest = kNoEntry;
        }

    private:
        static constexpr uint32 kNoEntry = constant::InvalidIndex::kUint32;

        /** @brief 키가 든 엔트리 번호입니다. 없으면 `kNoEntry` 입니다. */
        uint32 findIndex( const Key& key ) const
        {
            const size_t index = this->findDenseIndex( key );
            return index != this->_listDenseData.size() ? static_cast<uint32>( index ) : kNoEntry;
        }

        /** @brief 순서에서 뗍니다(배열 자리는 그대로). */
        void unlink( uint32 index )
        {
            const uint32 older = this->_listDenseData[index]._older;
            const uint32 newer = this->_listDenseData[index]._newer;
            // 뗄 때는 두 이웃을 서로에게 잇는다
            relinkNeighbors( older, newer, newer, older );
        }

        /** @brief 순서의 끝(가장 최근)에 겁니다. */
        void linkNewest( uint32 index )
        {
            this->_listDenseData[index]._older = _newest;
            this->_listDenseData[index]._newer = kNoEntry;
            relinkNeighbors( _newest, kNoEntry, index, index );
        }

        void markNewest( uint32 index )
        {
            if ( index == _newest )
                return;
            unlink( index );
            linkNewest( index );
        }

        /** @brief @p older 의 다음을 @p nextOfOlder 로, @p newer 의 앞을 @p previousOfNewer 로 잇습니다. 이웃이 없으면 순서의 처음 · 끝 칸을 바꿉니다. */
        void relinkNeighbors( uint32 older, uint32 newer, uint32 nextOfOlder, uint32 previousOfNewer )
        {
            if ( older != kNoEntry )
                this->_listDenseData[older]._newer = nextOfOlder;
            else
                _oldest = nextOfOlder;
            if ( newer != kNoEntry )
                this->_listDenseData[newer]._older = previousOfNewer;
            else
                _newest = previousOfNewer;
        }

        /** @brief 엔트리를 순서와 표에서 지웁니다. 표가 배열 끝 엔트리를 빈 자리로 옮기면(태그로 체인을 고쳐 키를 해시하지 않는다) 그 이웃의 번호를 고칩니다. */
        void removeEntry( uint32 index )
        {
            unlink( index );
            const uint32 lastIndex = static_cast<uint32>( this->_listDenseData.size() - 1 );
            Base::eraseAt( index );
            if ( index != lastIndex )
            {
                const Entry& moved = this->_listDenseData[index];
                relinkNeighbors( moved._older, moved._newer, index, index );
            }
        }

    private:
        uint32 _oldest; ///< 가장 오래 안 쓴 엔트리
        uint32 _newest; ///< 가장 최근에 쓴 엔트리
    };
} // namespace sw
