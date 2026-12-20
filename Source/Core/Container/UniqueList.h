/**
 * @file UniqueList.h
 * @brief 넣은 차례를 지키고 같은 키를 두 번 받지 않는 목록입니다. 차례 목록과 중복 검사 집합을 한 형식이 함께 바꿔 둘이 어긋날 수 없게 한다.
 * @details 에디터 선택(주 선택은 맨 앞) · 핫 리로드의 줄 세운 파일처럼 "차례 + 포함 확인 상수 시간" 이 함께 필요한 곳이 쓴다.
 *          키는 원소 자체(@p TKey = @p T)이거나, 원소와 따로 주는 값(소문자 경로처럼 원소의 정규화 키)이다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

#include <type_traits>

namespace sw
{
    template <typename T, typename TKey = T>
    class UniqueList
    {
        static constexpr bool kKeyIsElement = std::is_same_v<T, TKey>;

    public:
        /** @brief 키 @p key 가 없으면 @p value 를 뒤에 붙이고 true 입니다. 있으면 그대로 두고 false 입니다. */
        bool add( T value, const TKey& key )
        {
            if ( _unique.insert( key ).second == false )
                return false;
            _list.push_back( std::move( value ) );
            return true;
        }
        /** @brief 원소가 곧 키인 목록에서 @p value 가 없으면 뒤에 붙이고 true 입니다. */
        bool add( const T& value )
        {
            static_assert( kKeyIsElement, "a UniqueList with a separate key takes add( value, key )" );
            return add( value, value );
        }
        /** @brief 원소가 곧 키인 목록에서 임시 값을 옮겨 붙입니다. 이미 있으면 @p value 는 그대로입니다(옮기지 않는다). */
        bool add( T&& value )
        {
            static_assert( kKeyIsElement, "a UniqueList with a separate key takes add( value, key )" );
            if ( _unique.insert( value ).second == false )
                return false;
            _list.push_back( std::move( value ) );
            return true;
        }

        /** @brief 키 @p key 를 가진 원소가 있으면 true 입니다(상수 시간). 키와 견줄 수 있는 값(`string` 키에 `string_view`)도 받아 사본을 만들지 않는다. */
        template <typename TQuery>
        bool contains( const TQuery& key ) const
        {
            return ContainerUtil::contains( _unique, key ); // 해시 집합의 이종 키 조회는 이 창구로만 열린다
        }

        /** @brief @p shouldRemove 가 true 인 원소를 빼고 뺀 수를 반환합니다. 남은 차례는 그대로입니다. */
        template <typename TPredicate>
        size_t removeIf( TPredicate&& shouldRemove )
        {
            static_assert( kKeyIsElement, "removing from a UniqueList with a separate key needs the key - clear it instead" );
            return compact( [&]( const T& value )
            {
                if ( shouldRemove( value ) == false )
                    return false;
                _unique.erase( value );
                return true;
            } );
        }

        /**
         * @brief 원소 묶음 @p listValue 를 차례로 넣거나 뺍니다. @p shouldRemove( bPresent ) 가 true 인 원소는 빼고, 아니면 없을 때 넣는다.
         * @details 뺀 원소는 집합에서 바로 지우고 목록은 끝에 한 번만 접는다(빼기마다 목록을 훑으면 제곱이다). 같은 묶음에서 뺐다가 다시 넣으면 원래 칸을 살린다.
         *          에디터 선택의 바꾸기 · 더하기 · 토글 · 빼기가 이 한 함수를 쓴다(@p shouldRemove 가 모드를 판정한다).
         */
        template <typename TShouldRemove>
        void apply( const vector<T>& listValue, TShouldRemove&& shouldRemove )
        {
            static_assert( kKeyIsElement, "a UniqueList with a separate key takes add( value, key )" );
            unordered_set<T> uniqueRemoved;
            for ( const T& value : listValue )
            {
                const bool bPresent = contains( value );
                if ( shouldRemove( bPresent ) )
                {
                    if ( bPresent )
                    {
                        _unique.erase( value );
                        uniqueRemoved.insert( value );
                    }
                }
                else if ( bPresent == false )
                {
                    _unique.insert( value );
                    if ( uniqueRemoved.erase( value ) == 0 )
                        _list.push_back( value );
                }
            }
            if ( uniqueRemoved.empty() == false )
            {
                (void)compact( [&uniqueRemoved]( const T& value )
                { return uniqueRemoved.find( value ) != uniqueRemoved.end(); } );
            }
        }

        /** @brief 목록을 넘기고 비웁니다(집합도 비운다). */
        vector<T> takeAll()
        {
            vector<T> listTaken = std::move( _list );
            clear();
            return listTaken;
        }

        void clear()
        {
            _list.clear();
            _unique.clear();
        }
        void reserve( size_t capacity )
        {
            _list.reserve( capacity );
            _unique.reserve( capacity );
        }

        const vector<T>& getList() const { return _list; }
        size_t           size() const { return _list.size(); }
        bool             empty() const { return _list.empty(); }
        const T&         front() const { return _list.front(); }
        const T&         operator[]( size_t index ) const { return _list[index]; }
        auto             begin() const { return _list.begin(); }
        auto             end() const { return _list.end(); }

    private:
        /** @brief @p shouldDrop 이 true 인 원소를 목록에서 접고(차례 유지) 뺀 수를 반환합니다. 집합은 부르는 쪽이 맞춘다. */
        template <typename TPredicate>
        size_t compact( TPredicate&& shouldDrop )
        {
            return VectorUtil::removeIf( _list, [&shouldDrop]( const T& value )
            { return shouldDrop( value ); } );
        }

    private:
        vector<T>           _list;   ///< 넣은 차례
        unordered_set<TKey> _unique; ///< `_list` 의 키. 같이 바꾼다
    };
} // namespace sw
