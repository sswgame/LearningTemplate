/**
 * @file DenseHashTable.h
 * @brief 밀집 배열 해시 컨테이너(`unordered_map` · `unordered_set`)의 자체 구현 몸통입니다(기본 구성). 밀집 노드 배열 · 찾기 · 삽입 · 지우기를 두고, 태그 → 번호 색인은 같은 파일의 `internal::DenseHashIndex` 가 든다.
 * @details 두 컨테이너는 노드가 값을 드는 모양만 다르다(키 · 값 쌍 / 키). 노드 형식이 `getKey()` 로 키를 내주고 나머지를 여기 한 벌로 둔다
 *          (MSVC `_Hash` · Abseil `raw_hash_set` 이 map · set 을 한 표 위에 두는 것과 같다).
 *          std 구성(`SW_ENABLE_STL_CONTAINER`)에서는 `sw::unordered_map` · `sw::unordered_set` 이 std 형식의 별칭이라 그쪽은 이 헤더를 읽지 않는다(unordered_map.h).
 *          std 짝이 없는 `LRUCache` 는 두 구성 모두 이 표 위에 선다. 그래서 이 헤더는 std 구성에서도 컴파일된다(`vector` 가 std::vector 여도 된다).
 *
 * [구조와 메모리 배치]
 * 1. 밀집 저장소: 모든 노드가 연속된 `vector<Node>` 에 들어 있어, 순회할 때 L1/L2 캐시 적중률이 높습니다.
 * 2. 버킷 인덱스 표(기본 구성): 해시 충돌 체인을 노드 포인터 대신 4바이트 정수 인덱스(`uint32`, 원소 수 상한 42억)로 이어, 포인터를 따라가는 비용과
 *    메모리 단편화를 없앱니다. 노드는 해시를 32비트로 접은 태그를 들고, 체인을 걸을 때 키를 비교하기 전에 태그부터 견주며
 *    `erase` 와 버킷 다시 만들기는 키를 다시 해시하지 않고 태그로 버킷을 구합니다(문자열 키에서 크다).
 * 3. 순회 순서: 넣은 순서이고, `erase` 는 마지막 원소를 빈 슬롯으로 옮깁니다(swap-and-pop — 기존 이터레이터가 무효화될 수 있다).
 * 4. 이터레이터 세대(검사 구성만): 표가 원소 자리나 밀집 배열 버퍼를 바꿀 때(`erase` · `clear` · 대입 · 새 키 삽입 · `reserve`) 세대를 올리고, 이터레이터는 만들 때의
 *    세대와 다르면 역참조 · 전진에서 단언한다(Abseil 해시 표의 세대 검사 · MSVC `_ITERATOR_DEBUG_LEVEL` 자리). 이름(`unordered_map`)이 말하지 않는 무효화를 실행 때 잡는다.
 *    이터레이터는 번호라 삽입 뒤에도 같은 원소를 가리키지만, 밀집 배열이 커지면 범위 for 가 쥔 `auto& [key, value]` 는 놓아 준 버퍼를 가리킨다. 그래서 삽입도 올려
 *    다음 전진에서 잡는다(언리얼 `TMap` 범위 for 의 크기 검사와 같은 자리). 이미 있는 키의 삽입 · `rehash` 는 원소를 옮기지 않아 올리지 않는다. 배포 구성은 칸도 검사도 없다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Container/is_bitwise_relocatable.h"
#include "Core/Container/pair.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    struct ContainerUtil; // std 해시 컨테이너에 없는 연산(`shrink_to_fit` · 이종 키 조회 `findTransparent`)을 여는 곳 — 멤버로 공개하지 않는다

    namespace internal
    {
        /** @brief 해시 태그로 밀집 배열 번호를 찾는 색인입니다. 노드 배열은 표가 들고 호출마다 넘깁니다(체인이 노드 안에 있다). */
        template <typename Node>
        class DenseHashIndex
        {
        public:
            void clear() noexcept
            {
                for ( uint32& bucket : _listBucket )
                {
                    bucket = kEmptySlot;
                }
            }

            /** @brief 태그가 같고 @p isMatch( node, index ) 인 노드의 번호입니다. 없으면 빈 자리 값입니다. */
            template <typename TMatch>
            SW_INLINE uint32 find( const vector<Node>& listNode, uint32 tag, TMatch&& isMatch ) const
            {
                if ( _listBucket.empty() )
                    return kEmptySlot;
                // 무검사 접근: 버킷 번호는 표 크기로 접은 값이고 체인 번호는 이 표가 쓴 값이다 — 조회 핫 루프에 범위 검사를 두지 않는다
                const uint32* pBucketData  = std::as_const( _listBucket ).data();
                const Node*   pDenseData   = listNode.data();
                uint32        currentIndex = pBucketData[computeBucketIndex( tag, _listBucket.size() )];
                while ( currentIndex != kEmptySlot )
                {
                    if ( pDenseData[currentIndex]._tag == tag && isMatch( pDenseData[currentIndex], currentIndex ) )
                        return currentIndex;
                    currentIndex = pDenseData[currentIndex]._next;
                }
                return kEmptySlot;
            }

            /**
             * @brief 태그가 같고 @p isMatch( node, index ) 인 노드의 번호를 돌려줍니다. 없으면 체인에 걸리지 않은 노드 @p newIndex 를 그 체인 머리에 걸고 @p newIndex 를 돌려줍니다.
             * @details `find` 뒤 `link` 를 부르면 버킷 번호를 두 번 구하고 버킷 표가 비었는지도 두 번 본다. 버킷은 미리 잡아 두었어야 합니다(`reserveForInsert`).
             */
            template <typename TMatch>
            SW_INLINE uint32 findOrLink( vector<Node>& listNode, uint32 tag, uint32 newIndex, TMatch&& isMatch )
            {
                uint32* const pBucket    = &_listBucket[computeBucketIndex( tag, _listBucket.size() )];
                Node* const   pDenseData = listNode.data();
                for ( uint32 currentIndex = *pBucket; currentIndex != kEmptySlot; currentIndex = pDenseData[currentIndex]._next )
                {
                    if ( pDenseData[currentIndex]._tag == tag && isMatch( std::as_const( pDenseData[currentIndex] ), currentIndex ) )
                        return currentIndex;
                }
                pDenseData[newIndex]._next = *pBucket;
                *pBucket                   = newIndex;
                return newIndex;
            }

            /** @brief 원소 수가 버킷 수에 닿으면(부하율 1) 버킷을 두 배로 늘립니다. 버킷이 없으면 최소 개수로 만듭니다. */
            SW_INLINE void reserveForInsert( vector<Node>& listNode )
            {
                if ( _listBucket.empty() || listNode.size() >= _listBucket.size() )
                    rehash( listNode, _listBucket.empty() ? kMinBucketCount : _listBucket.size() * 2 );
            }

            /** @brief 태그를 든 노드 @p index 를 체인 머리에 겁니다. */
            SW_INLINE void link( vector<Node>& listNode, uint32 index )
            {
                const size_t bucketIndex = computeBucketIndex( listNode[index]._tag, _listBucket.size() );
                listNode[index]._next    = _listBucket[bucketIndex];
                _listBucket[bucketIndex] = index;
            }

            /** @brief 태그가 같고 @p isMatch( node, index ) 인 노드를 체인에서 떼고 번호를 돌려줍니다. 없으면 빈 자리 값입니다. */
            template <typename TMatch>
            uint32 unlink( vector<Node>& listNode, uint32 tag, TMatch&& isMatch )
            {
                if ( _listBucket.empty() )
                    return kEmptySlot;
                const size_t bucketIndex   = computeBucketIndex( tag, _listBucket.size() );
                uint32       previousIndex = kEmptySlot;
                for ( uint32 currentIndex = _listBucket[bucketIndex]; currentIndex != kEmptySlot; currentIndex = listNode[currentIndex]._next )
                {
                    if ( listNode[currentIndex]._tag == tag && isMatch( std::as_const( listNode[currentIndex] ), currentIndex ) )
                    {
                        if ( previousIndex == kEmptySlot )
                            _listBucket[bucketIndex] = listNode[currentIndex]._next;
                        else
                            listNode[previousIndex]._next = listNode[currentIndex]._next;
                        return currentIndex;
                    }
                    previousIndex = currentIndex;
                }
                return kEmptySlot;
            }

            /** @brief 태그 @p tag 의 체인에서 @p oldIndex 를 가리키던 자리를 @p newIndex 로 바꿉니다(노드가 자리를 옮겼다). */
            void relocate( vector<Node>& listNode, uint32 tag, uint32 oldIndex, uint32 newIndex )
            {
                uint32* pLink = &_listBucket[computeBucketIndex( tag, _listBucket.size() )];
                while ( *pLink != oldIndex )
                {
                    pLink = &listNode[*pLink]._next;
                }
                *pLink = newIndex;
            }

            /** @brief 버킷 수를 count 이상인 2의 거듭제곱으로 늘립니다(`reserve( 3000 )` 이면 4096). `computeBucketIndex` 가 마스크로 자르는 전제다. */
            void rehash( vector<Node>& listNode, size_t count )
            {
                if ( count <= _listBucket.size() )
                    return;
                rebuild( listNode, MathUtil::max( kMinBucketCount, MathUtil::roundUpToPowerOfTwo( count ) ) );
            }

            /** @brief 버킷 수를 원소 수 이상인 가장 작은 2의 거듭제곱(최소 `kMinBucketCount`)으로 줄입니다. 원소가 없으면 버퍼를 놓습니다. */
            void shrink( vector<Node>& listNode )
            {
                if ( listNode.empty() )
                {
                    _listBucket.clear();
                    _listBucket.shrink_to_fit();
                    return;
                }
                const size_t bucketCount = MathUtil::max( kMinBucketCount, MathUtil::roundUpToPowerOfTwo( listNode.size() ) );
                if ( bucketCount < _listBucket.size() )
                {
                    rebuild( listNode, bucketCount );
                    _listBucket.shrink_to_fit();
                }
            }

        private:
            static constexpr uint32 kEmptySlot = constant::invalid_index::kUint32;

            /** @brief 버킷 수의 최솟값입니다. 버킷 수는 항상 2의 거듭제곱입니다(`computeBucketIndex` 가 마스크로 자르기 때문입니다). */
            static constexpr size_t kMinBucketCount = 16;

            /**
             * @brief 해시 태그를 버킷 번호로 바꿉니다. 곱셈 한 번 · 접기 한 번 · 마스크 한 번입니다. 버킷 수는 항상 2의 거듭제곱입니다(`rehash`).
             * @details `hash % 버킷 수` 를 쓰지 않습니다. 64비트 나눗셈은 이 CPU 에서 수십 사이클이라 캐시에 든 조회 하나와 맞먹습니다.
             *          피보나치 상수를 곱하고 위쪽 절반을 아래쪽 절반에 접어 넣으므로, 아래 비트가 고르지 않은
             *          해시도 고르게 퍼집니다. libstdc++ · libc++ 의 std::hash 는 정수 · 포인터에 대해 항등 함수라서, 2의 거듭제곱 크기에
             *          `%` 만 쓰면 아래 비트만 남아 8바이트 정렬 포인터가 버킷 여덟 개 중 하나에 몰립니다.
             *          순회는 밀집 배열을 따라가므로 버킷 배치가 바뀌어도 순서는 그대로입니다.
             */
            static size_t computeBucketIndex( uint32 tag, size_t bucketCount ) noexcept
            {
                const uint64 product = static_cast<uint64>( tag ) * RandomMix::kGoldenRatio64;
                return static_cast<size_t>( product ^ ( product >> 32 ) ) & ( bucketCount - 1 );
            }

            /** @brief 버킷 표를 bucketCount(2의 거듭제곱) 개로 다시 만들고 체인을 다시 잇습니다. */
            void rebuild( vector<Node>& listNode, size_t bucketCount )
            {
                _listBucket.assign( bucketCount, kEmptySlot );
                for ( uint32 denseIndex = 0; denseIndex < static_cast<uint32>( listNode.size() ); ++denseIndex )
                {
                    link( listNode, denseIndex ); // 태그가 해시를 들고 있다 — 키를 다시 해시하지 않는다
                }
            }

        private:
            vector<uint32> _listBucket; ///< 버킷마다 체인 첫 노드의 인덱스
        };

        /**
         * @brief `unordered_map` 의 밀집 배열 노드입니다(키-값과, 충돌 체인에서 다음 노드의 인덱스, 해시 태그).
         * @details 인덱스는 32비트입니다(원소 수 상한은 빈 슬롯 표식 미만 — 42억 개). 태그는 해시를 32비트로 접은 값입니다.
         */
        template <typename Key, typename T>
        struct DenseHashMapNode
        {
            pair<Key, T> _keyValuePair;
            uint32       _next;
            uint32       _tag;

            /** @brief 이터레이터가 내주는 값(std::unordered_map 의 value_type)입니다. 노드는 옮겨 담으려고 키를 const 없이 든다. */
            using value_type = pair<const Key, T>;

            SW_INLINE const Key&        getKey() const noexcept { return _keyValuePair.first; }
            SW_INLINE const value_type& getValue() const noexcept { return *reinterpret_cast<const value_type*>( &_keyValuePair ); }
        };

        /** @brief `unordered_set` 의 밀집 배열 노드입니다(키와, 충돌 체인에서 다음 노드의 인덱스, 해시 태그). */
        template <typename Key>
        struct DenseHashSetNode
        {
            Key    _key;
            uint32 _next;
            uint32 _tag;

            using value_type = Key;

            SW_INLINE const Key& getKey() const noexcept { return _key; }
            SW_INLINE const Key& getValue() const noexcept { return _key; }
        };

        /**
         * @brief 색인과 밀집 노드 배열로 된 해시 표입니다. 값을 만드는 삽입 함수는 파생 컨테이너가 둡니다.
         * @tparam Node `_next` · `_tag` 칸과 `getKey()` 를 가진 노드(`DenseHashMapNode` · `DenseHashSetNode`). 밀집 순서 이터레이터(`Iterator`)를 쓰면 `value_type` · `getValue()` 도 둔다.
         */
        template <typename Key, typename Node, typename Hash, typename KeyEqual>
        class DenseHashTable
        {
        public:
            using size_type       = size_t;
            using difference_type = ptrdiff_t;
            using hasher          = Hash;
            using key_equal       = KeyEqual;

            /**
             * @brief 밀집 배열을 넣은 순서로 도는 이터레이터입니다. 값은 노드의 `getValue()` 이고, 집합은 언제나 const 판(@p kConst)을 쓴다.
             * @details 번호와 만들 때의 세대를 든다. 세대가 지금과 다르면 역참조 · 전진에서 단언한다(파일 머리말 4).
             */
            template <bool kConst>
            class Iterator
            {
                using Owner     = std::conditional_t<kConst, const DenseHashTable, DenseHashTable>;
                using NodeValue = typename Node::value_type;

            public:
                using iterator_category = std::forward_iterator_tag;
                using value_type        = NodeValue;
                using difference_type   = ptrdiff_t;
                using pointer           = std::conditional_t<kConst, const NodeValue*, NodeValue*>;
                using reference         = std::conditional_t<kConst, const NodeValue&, NodeValue&>;

                Iterator( Owner* pOwner, size_t index )
                    : _pOwner{ pOwner }
                    , _index{ index }
#if defined( SW_DO_CHECKS )
                    , _generation{ pOwner != nullptr ? pOwner->getIteratorGeneration() : 0u }
#endif
                {
                }

                /** @brief iterator → const_iterator 변환입니다. */
                template <bool kOtherConst, typename = std::enable_if_t<kConst && kOtherConst == false>>
                Iterator( const Iterator<kOtherConst>& other ) // NOLINT(misc-explicit-constructor): iterator → const_iterator 는 암시 변환이다(std 컨테이너 요구)
                    : _pOwner{ other._pOwner }
                    , _index{ other._index }
#if defined( SW_DO_CHECKS )
                    , _generation{ other._generation }
#endif
                {
                }

                Iterator& operator++()
                {
                    assertGeneration();
                    ++_index;
                    return *this;
                }

                bool      operator==( const Iterator& other ) const { return _index == other._index; }
                bool      operator!=( const Iterator& other ) const { return _index != other._index; }
                reference operator*() const
                {
                    assertGeneration();
                    // 노드는 const 판으로 읽는다. 비 const 판은 원소가 const 가 아니라 const 를 떼어도 된다
                    return const_cast<reference>( std::as_const( _pOwner->_listDenseData )[_index].getValue() );
                }
                pointer operator->() const { return std::addressof( **this ); }

                /** @brief 밀집 배열 번호입니다. 컨테이너의 `erase( position )` 이 자리로 쓴다. */
                size_t getIndex() const { return _index; }

            private:
                template <bool>
                friend class Iterator;

                void assertGeneration() const noexcept
                {
#if defined( SW_DO_CHECKS )
                    _pOwner->assertIteratorGeneration( _generation );
#endif
                }

            private:
                Owner* _pOwner;
                size_t _index;
#if defined( SW_DO_CHECKS )
                uint32 _generation; ///< 만들 때의 표 세대(`assertIteratorGeneration`)
#endif
            };

        public:
            // ------------------------------------------------------------------------------
            // 1) 생성 · 대입 — 색인 + 밀집 배열. 레이스 컨텍스트는 공유하지 않는다
            // ------------------------------------------------------------------------------
            /** @brief 빈 표로 둡니다. */
            DenseHashTable()
                : _index{}
                , _listDenseData{}
                , _traits{} {}

            /** @brief 복사 생성합니다. */
            DenseHashTable( const DenseHashTable& other )
                : _index{ other._index }
                , _listDenseData{ other._listDenseData }
                , _traits{ other._traits }
            {
                SW_SCOPED_RACE_READ_OTHER( other );
            }

            /** @brief 이동 생성합니다. */
            DenseHashTable( DenseHashTable&& other ) noexcept
                : _index{ std::move( other._index ) }
                , _listDenseData{ std::move( other._listDenseData ) }
                , _traits{ std::move( other._traits ) }
            {
                SW_SCOPED_RACE_WRITE_OTHER( other );
            }

            DenseHashTable& operator=( const DenseHashTable& other )
            {
                if ( this != &other )
                {
                    SW_SCOPED_RACE_WRITE();
                    SW_SCOPED_RACE_READ_OTHER( other );
                    bumpIteratorGeneration();
                    _index         = other._index;
                    _listDenseData = other._listDenseData;
                    _traits        = other._traits;
                }
                return *this;
            }

            DenseHashTable& operator=( DenseHashTable&& other ) noexcept
            {
                if ( this != &other )
                {
                    SW_SCOPED_RACE_WRITE();
                    SW_SCOPED_RACE_WRITE_OTHER( other );
                    bumpIteratorGeneration();
                    other.bumpIteratorGeneration();
                    _index         = std::move( other._index );
                    _listDenseData = std::move( other._listDenseData );
                    _traits        = std::move( other._traits );
                }
                return *this;
            }

            // ------------------------------------------------------------------------------
            // 2) 조회 — 크기 · 버킷 검색
            // ------------------------------------------------------------------------------
            bool empty() const noexcept
            {
                SW_SCOPED_RACE_READ();
                return _listDenseData.empty();
            }

            size_type size() const noexcept
            {
                SW_SCOPED_RACE_READ();
                return _listDenseData.size();
            }

            /** @brief 키와 같은 원소의 개수(0 또는 1)를 반환합니다. */
            size_type count( const Key& key ) const
            {
                SW_SCOPED_RACE_READ();
                return findDenseIndex( key ) != _listDenseData.size() ? 1 : 0;
            }

            /**
             * @brief 키로 바뀌는 인자(`const char*`)와 같은 원소의 개수(0 또는 1)를 키를 만들지 않고 반환합니다.
             * @details 키로 바뀌지 않는 이종 키(`string_view`)는 C++17 std 컨테이너에 없는 조회라 `ContainerUtil::contains` 로 부른다. `contains` 멤버도 같은 까닭으로 없다.
             */
            template <typename K, typename = std::enable_if_t<!std::is_same_v<std::decay_t<K>, Key> && std::is_convertible_v<const K&, Key>>>
            size_type count( const K& key ) const
            {
                SW_SCOPED_RACE_READ();
                return findDenseIndex( key ) != _listDenseData.size() ? 1 : 0;
            }

            // ------------------------------------------------------------------------------
            // 3) 변경 — 비우기 · 지우기 · 용량. erase 뒤 이터레이터가 무효화될 수 있다
            // ------------------------------------------------------------------------------
            /** @brief 모든 원소를 제거합니다. 용량은 남깁니다(놓으려면 이어서 `shrink_to_fit()`). */
            void clear() noexcept
            {
                SW_SCOPED_RACE_WRITE();
                bumpIteratorGeneration();
                // 빈 표의 버킷은 이미 모두 빈 자리다(체인의 노드는 모두 밀집 배열에 있다). 프레임마다 비우는 맵이 버킷 표를 다시 채우지 않게 한다.
                if ( _listDenseData.empty() )
                    return;
                _listDenseData.clear();
                _index.clear();
            }

            /** @brief 키와 같은 원소를 제거하고, 제거한 개수(0 또는 1)를 반환합니다. 마지막 원소가 빈 슬롯으로 옮겨집니다. */
            size_type erase( const Key& key )
            {
                SW_SCOPED_RACE_WRITE();
                if ( _listDenseData.empty() )
                    return 0; // 키를 해시하지 않는다
                const uint32 tag        = makeTag( get_hasher()( key ) );
                const uint32 foundIndex = _index.unlink( _listDenseData, tag, [this, &key]( const Node& node, uint32 )
                { return get_equal()( node.getKey(), key ); } );
                if ( foundIndex == kEmptySlot )
                    return 0;
                removeNode( foundIndex );
                return 1;
            }

            /** @brief 버킷 수를 count 이상인 2의 거듭제곱으로 늘리고 재해시합니다. 지금보다 작으면 아무것도 하지 않습니다. */
            void rehash( size_type count )
            {
                SW_SCOPED_RACE_WRITE();
                _index.rehash( _listDenseData, count );
            }

            /**
             * @brief 원소 count 개를 더 할당하지 않고 넣을 만큼 버킷과 밀집 배열을 함께 잡습니다(언리얼 `TMap::Reserve`).
             * @details 버킷만 잡으면 밀집 배열이 삽입마다 키우기를 거듭한다(감사 C-9). 부하율 1 이라 버킷 수 ≥ count 면 넣는 동안 재해시도 없다.
             */
            void reserve( size_type count )
            {
                SW_SCOPED_RACE_WRITE();
                bumpIteratorGeneration();
                _listDenseData.reserve( count );
                _index.rehash( _listDenseData, count );
            }

        protected:
            friend struct ::sw::ContainerUtil;

            /**
             * @brief 남는 용량을 놓습니다. 비었으면 버킷 테이블과 밀집 배열의 버퍼를 모두 놓아 처음 상태로 돌아갑니다.
             * @details `clear()` 는 용량을 남긴다(다시 채울 때 할당하지 않도록). 버퍼까지 놓는 비우기는 `clear()` 뒤 `ContainerUtil::shrinkToFit` 이다.
             *          원소가 있으면 버킷 수를 원소 수 이상인 가장 작은 2의 거듭제곱으로 줄인다. std 해시 컨테이너에 없는 연산이라 공개하지 않는다.
             */
            void shrink_to_fit()
            {
                SW_SCOPED_RACE_WRITE();
                _listDenseData.shrink_to_fit();
                _index.shrink( _listDenseData );
            }

            /** @brief 빈 자리를 나타내는 센티넬 값(모든 비트 1)입니다. */
            static constexpr uint32 kEmptySlot = constant::invalid_index::kUint32;

            const hasher&    get_hasher() const noexcept { return _traits.first(); }
            const key_equal& get_equal() const noexcept { return _traits.second(); }

#if defined( SW_DO_CHECKS )
            /** @brief 지금 이터레이터 세대입니다(검사 구성만). 이터레이터가 만들 때 읽어 둔다. */
            uint32 getIteratorGeneration() const noexcept { return _iteratorGeneration; }
            /** @brief 이터레이터가 만들 때의 세대 @p generation 이 지금과 다르면 단언합니다 — 그 사이 `erase` · `clear` · 대입이 원소 자리를 옮겼다. */
            void assertIteratorGeneration( uint32 generation ) const noexcept
            {
                SW_LOW_LEVEL_ASSERT( generation == _iteratorGeneration,
                                     "hash container iterator used after erase/clear/assign moved elements (swap-and-pop) - take the iterator again (erase(it) returns the next one)" );
            }
            void bumpIteratorGeneration() noexcept { ++_iteratorGeneration; }
#else
            static void bumpIteratorGeneration() noexcept {}
#endif

            /**
             * @brief 키가 든 밀집 배열 인덱스입니다. 없으면 원소 수(`end()` 의 인덱스)입니다. 레이스 가드는 부르는 쪽이 잡습니다.
             * @details 이종 키(예: `string_view`)로 찾아도 키를 새로 만들지 않습니다 — 해시가 transparent 여야 합니다(`DefaultHash<sw::string>` 의 `string_view` 오버로드).
             */
            template <typename K>
            SW_INLINE size_t findDenseIndex( const K& key ) const
            {
                if ( _listDenseData.empty() )
                    return 0;
                const uint32 index = findByTag( key, makeTag( get_hasher()( key ) ) );
                return index != kEmptySlot ? index : _listDenseData.size();
            }

            /**
             * @brief 키가 있으면 그 인덱스와 false, 없으면 @p makeNode 가 만든 노드를 끝에 넣어 체인에 걸고 그 인덱스와 true 를 돌려줍니다. 키는 한 번만 해시합니다.
             * @param makeNode `Node( uint32 next, uint32 tag )` — 키가 없을 때만 불립니다(키가 있으면 넣으려던 값을 건드리지 않는다).
             * @details 키가 있으면 색인을 늘리지 않습니다. 없을 때만 색인을 키운 뒤 넣습니다.
             *          찾기 · 넣기 길의 도우미는 `SW_INLINE` 이다 — 컨테이너 함수마다 본문이 통째로 있던 예전과 같은 코드가 나오고, Debug 에서도 호출 층이 늘지 않는다.
             */
            template <typename TMakeNode>
            SW_INLINE pair<uint32, bool> getOrCreateNode( const Key& key, TMakeNode&& makeNode )
            {
                const uint32 tag        = makeTag( get_hasher()( key ) );
                const uint32 foundIndex = findByTag( key, tag );
                if ( foundIndex != kEmptySlot )
                    return { foundIndex, false };

                bumpIteratorGeneration();
                _index.reserveForInsert( _listDenseData );
                const uint32 newIndex = static_cast<uint32>( _listDenseData.size() );
                _listDenseData.push_back( makeNode( kEmptySlot, tag ) );
                _index.link( _listDenseData, newIndex );
                return { newIndex, true };
            }

            /**
             * @brief 방금 밀집 배열 끝에 붙인 노드(체인에 걸리지 않은 것)를 체인에 겁니다. 같은 키가 이미 있으면 붙인 노드를 떼고 있던 인덱스와 false 를 돌려줍니다.
             * @details `emplace` 의 길입니다 — 키를 알려면 일단 만들어야 한다(표준 emplace 도 제자리에서 생성한다). 붙이기 전에 `reserveForInsert()` 를 불러 둡니다.
             */
            pair<uint32, bool> linkAppendedNode()
            {
                const uint32 newIndex         = static_cast<uint32>( _listDenseData.size() - 1 );
                const Key&   key              = _listDenseData[newIndex].getKey();
                const uint32 tag              = makeTag( get_hasher()( key ) );
                _listDenseData[newIndex]._tag = tag;
                // 붙인 노드는 아직 체인에 없어 자기와 견주지 않는다. 버킷은 reserveForInsert 가 잡아 두었다.
                const uint32 foundIndex = _index.findOrLink( _listDenseData, tag, newIndex, [this, &key]( const Node& node, uint32 )
                { return get_equal()( node.getKey(), key ); } );
                if ( foundIndex != newIndex )
                {
                    _listDenseData.pop_back();
                    return { foundIndex, false };
                }
                return { newIndex, true };
            }

            /**
             * @brief 밀집 배열 번호로 노드를 지웁니다 — 이터레이터로 지우는 길이다. 키를 다시 해시하거나 견주지 않고 노드가 든 태그로 버킷을 찾아 체인에서 번호만 찾는다
             *        (표준의 `erase( const_iterator )` 가 평균 O(1) 이고 키를 비교하지 않는 것과 같다).
             */
            void eraseAt( size_t index )
            {
                SW_CHECK_INDEX( index, _listDenseData.size() );
                const uint32 targetIndex = static_cast<uint32>( index );
                const uint32 tag         = _listDenseData[targetIndex]._tag;
                _index.unlink( _listDenseData, tag, [targetIndex]( const Node&, uint32 candidateIndex )
                { return candidateIndex == targetIndex; } );
                removeNode( targetIndex );
            }

            /** @brief 컨테이너 `erase( position )` 의 몸통입니다. 끝이면 끝을 돌려주고, 아니면 지우고 같은 번호(옮겨 온 마지막 원소)를 @p TResult 로 돌려줍니다. */
            template <typename TResult, typename TPosition>
            TResult eraseIterator( const TPosition& position )
            {
                const size_t index = position.getIndex();
                if ( index == _listDenseData.size() )
                    return TResult( this, index );
                (void)*position; // 낡은 이터레이터면 여기서 단언한다(세대 검사)
                SW_SCOPED_RACE_WRITE();
                eraseAt( index );
                return TResult( this, index );
            }

            /** @brief 노드 하나를 더 넣을 만큼 색인을 키웁니다(`emplace` 가 노드를 붙이기 전에 부른다). */
            void reserveForInsert()
            {
                bumpIteratorGeneration(); // 곧 밀집 배열 끝에 붙인다. 키가 이미 있어 떼더라도 붙일 때 버퍼가 옮겨질 수 있다
                _index.reserveForInsert( _listDenseData );
            }

        private:
            /** @brief 색인에서 뗀 노드 @p currentIndex 를 지우고 밀집 배열의 마지막 노드를 그 자리로 옮깁니다. */
            void removeNode( uint32 currentIndex )
            {
                bumpIteratorGeneration(); // 지운 자리로 마지막 원소가 옮겨 온다 — 옛 이터레이터가 다른 원소를 가리키게 된다
                const uint32 lastIndex = static_cast<uint32>( _listDenseData.size() - 1 );
                if ( currentIndex != lastIndex )
                {
                    _listDenseData[currentIndex] = std::move( _listDenseData[lastIndex] );
                    _index.relocate( _listDenseData, _listDenseData[currentIndex]._tag, lastIndex, currentIndex );
                }
                _listDenseData.pop_back();
            }

            /** @brief 해시를 32비트 태그로 접습니다. 위쪽 절반을 아래쪽 절반에 섞으므로 64비트 해시의 위쪽 비트도 버킷과 태그 비교에 반영됩니다. */
            static uint32 makeTag( size_t hash ) noexcept
            {
                const uint64 wide = static_cast<uint64>( hash );
                return static_cast<uint32>( wide ^ ( wide >> 32 ) );
            }

            /**
             * @brief 태그가 같고 키가 같은 노드 인덱스입니다. 없으면 `kEmptySlot` 입니다.
             * @details 키를 비교하기 전에 태그부터 견줍니다. 비교자가 이종 키를 받지 못하면(`std::equal_to<Key>`) 키의 `==` 로 견줍니다.
             */
            template <typename K>
            SW_INLINE uint32 findByTag( const K& key, uint32 tag ) const
            {
                return _index.find( _listDenseData, tag, [this, &key]( const Node& node, uint32 )
                {
                    if constexpr ( std::is_invocable_v<KeyEqual, const Key&, const K&> )
                        return get_equal()( node.getKey(), key );
                    else
                        return node.getKey() == key;
                } );
            }

        protected:
            DenseHashIndex<Node>              _index;         ///< 해시 태그 → 밀집 배열 번호
            vector<Node>                      _listDenseData; ///< 연속 메모리에 놓인 밀집 데이터 배열
            CompressedPair<hasher, key_equal> _traits;        ///< 해시 · 키 비교 함수 객체(EBO 로 압축 보관)
#if defined( SW_DO_CHECKS )
            uint32 _iteratorGeneration{ 0 }; ///< 원소 자리를 옮기는 변경마다 오르는 세대(검사 구성만 — 배포 sizeof 는 그대로)
#endif
            SW_RACE_CTX_MEMBER
        };
    } // namespace internal

    template <typename Key, typename T>
    struct is_bitwise_relocatable<internal::DenseHashMapNode<Key, T>> : std::bool_constant<is_bitwise_relocatable_v<Key> && is_bitwise_relocatable_v<T>>
    {
    };

    template <typename Key>
    struct is_bitwise_relocatable<internal::DenseHashSetNode<Key>> : is_bitwise_relocatable<Key>
    {
    };
} // namespace sw
