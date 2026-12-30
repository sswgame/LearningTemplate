/**
 * @file TrackedList.h
 * @brief 원소가 제 자리 번호를 멤버로 드는 포인터 목록입니다. 넣기 · 빼기 · 포함 확인이 상수 시간이고 해시도 원소마다의 할당도 없다.
 * @details 뺄 때는 끝 원소를 그 자리로 옮긴다(차례는 넣고 뺀 이력만 따른다). 번호 칸은 목록만 고친다 — 원소 형식이 비공개 번호 칸을 담은 별칭을 공개하면 친구 선언 없이
 *          목록 주인이 쓴다(`PhysicsComponent::SceneList`). 원소는 번호 칸을 `kNotInList` 로 시작하고, 번호 칸 하나는 한 번에 한 목록에만 든다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    template <typename T, uint32 T::* kIndexMember>
    class TrackedList
    {
    public:
        /** @brief 목록에 없는 원소의 번호입니다. */
        static constexpr uint32 kNotInList = constant::InvalidIndex::kUint32;

        TrackedList() = default;

        TrackedList( const TrackedList& )            = delete; ///< 원소의 번호는 목록 하나의 것이다
        TrackedList& operator=( const TrackedList& ) = delete;

        /** @brief @p item 을 끝에 넣습니다. 이미 어느 목록에 들었으면 그대로 두고 false 입니다. */
        bool add( T& item )
        {
            if ( item.*kIndexMember != kNotInList )
                return false;
            item.*kIndexMember = static_cast<uint32>( _list.size() );
            _list.push_back( &item );
            return true;
        }
        /** @brief @p item 을 뺍니다. 이 목록에 없으면 false 입니다. */
        bool remove( T& item )
        {
            if ( contains( item ) == false )
                return false;
            VectorUtil::removeAtSwapTracked( _list, item, kIndexMember, kNotInList );
            return true;
        }
        /** @brief @p item 이 이 목록에 들었으면 true 입니다. */
        bool contains( const T& item ) const
        {
            const uint32 index = item.*kIndexMember;
            return index < _list.size() && _list[index] == &item;
        }

        const vector<T*>& getItems() const { return _list; }
        size_t            size() const { return _list.size(); }
        bool              empty() const { return _list.empty(); }
        auto              begin() const { return _list.begin(); }
        auto              end() const { return _list.end(); }

    private:
        vector<T*> _list;
    };
} // namespace sw
