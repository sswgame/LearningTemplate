/**
 * @file IndexIterator.h
 * @brief 주인 컨테이너와 앞에서 센 번호로 원소를 가리키는 임의 접근 반복자입니다(`deque` · `PagedArray` 줄 · 단일 스레드 `RingBuffer`).
 * @details 번호라서 링이 커지거나 감겨도 같은 자리를 가리킨다. 원소는 주인의 `getIteratorSlot( index )` 로 찾고 범위 검사도 주인이 한다
 *          (끝을 넘은 번호를 역참조하면 링이 마스크로 감겨 남의 원소를 조용히 읽는다. 개발 구성에서 알린다).
 *          컨테이너마다 같은 반복자를 손으로 두지 않는다(libstdc++ `__normal_iterator` 가 vector · string 에 한 벌인 것과 같은 자리).
 */
#pragma once
#include "Core/Base/StdHeaders.h"

namespace sw::internal
{
    /**
     * @brief 주인 @p TOwner 의 번호 반복자입니다. const 판은 `IndexIterator<const Owner, const T>` 이고, 그쪽으로 가는 변환만 된다.
     * @tparam TOwner `TValue* getIteratorSlot( size_t index )`(const 판은 const 멤버)를 내는 컨테이너입니다. 그 함수를 private 로 두고 이 형식을 friend 로 둔다.
     */
    template <typename TOwner, typename TValue>
    class IndexIterator
    {
    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type        = std::remove_const_t<TValue>;
        using difference_type   = std::ptrdiff_t;
        using pointer           = TValue*;
        using reference         = TValue&;

        IndexIterator() = default;
        IndexIterator( TOwner* pOwner, size_t index )
            : _pOwner{ pOwner }
            , _index{ index }
        {
        }
        /** @brief iterator → const_iterator 변환입니다. */
        template <typename TOtherOwner, typename TOtherValue,
                  typename = std::enable_if_t<std::is_const_v<TOwner> && std::is_same_v<TOwner, const TOtherOwner> && std::is_same_v<TValue, const TOtherValue>>>
        IndexIterator( const IndexIterator<TOtherOwner, TOtherValue>& other ) // NOLINT(misc-explicit-constructor): iterator → const_iterator 는 암시 변환이다(std 컨테이너 요구)
            : _pOwner{ other._pOwner }
            , _index{ other._index }
        {
        }

        reference operator*() const { return *_pOwner->getIteratorSlot( _index ); }
        pointer   operator->() const { return _pOwner->getIteratorSlot( _index ); }
        reference operator[]( difference_type offset ) const { return *_pOwner->getIteratorSlot( static_cast<size_t>( static_cast<difference_type>( _index ) + offset ) ); }

        IndexIterator& operator++()
        {
            ++_index;
            return *this;
        }
        IndexIterator operator++( int )
        {
            IndexIterator previous = *this;
            ++_index;
            return previous;
        }
        IndexIterator& operator--()
        {
            --_index;
            return *this;
        }
        IndexIterator operator--( int )
        {
            IndexIterator previous = *this;
            --_index;
            return previous;
        }
        IndexIterator& operator+=( difference_type offset )
        {
            _index = static_cast<size_t>( static_cast<difference_type>( _index ) + offset );
            return *this;
        }
        IndexIterator& operator-=( difference_type offset ) { return *this += -offset; }
        IndexIterator  operator+( difference_type offset ) const
        {
            IndexIterator result = *this;
            return result += offset;
        }
        friend IndexIterator operator+( difference_type offset, const IndexIterator& iter ) { return iter + offset; }
        IndexIterator        operator-( difference_type offset ) const
        {
            IndexIterator result = *this;
            return result -= offset;
        }
        difference_type operator-( const IndexIterator& other ) const { return static_cast<difference_type>( _index ) - static_cast<difference_type>( other._index ); }

        bool operator==( const IndexIterator& other ) const { return _index == other._index; }
        bool operator!=( const IndexIterator& other ) const { return _index != other._index; }
        bool operator<( const IndexIterator& other ) const { return _index < other._index; }
        bool operator>( const IndexIterator& other ) const { return _index > other._index; }
        bool operator<=( const IndexIterator& other ) const { return _index <= other._index; }
        bool operator>=( const IndexIterator& other ) const { return _index >= other._index; }

        /** @brief 앞(`front`)에서 센 번호입니다. 주인의 넣기 · 지우기가 자리로 쓴다. */
        size_t getIndex() const { return _index; }

    private:
        template <typename, typename>
        friend class IndexIterator;

        TOwner* _pOwner = nullptr;
        size_t  _index  = 0;
    };
} // namespace sw::internal
