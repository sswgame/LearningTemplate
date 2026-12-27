/**
 * @file QuickSlotBar.h
 * @brief 아이템 · 스킬 · 매크로를 함께 올리는 공용 퀵슬롯입니다. 쪽(page)마다 8 칸이라 패드 휠 한 바퀴가 한 쪽입니다(던파 · 검은사막의 퀵슬롯 쪽 넘김).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 칸에 올린 것의 종류입니다. */
    ENUM()
    enum class QuickSlotKind : uint8
    {
        Empty = 0,
        Item,    ///< 가방의 아이템(id). 쓰면 하나를 소비한다
        Ability, ///< 어빌리티(id)
        Macro,   ///< 매크로(이름)
    };

    /** @struct QuickSlotEntry @brief 칸 하나입니다. */
    REFLECT()
    struct SW_GAME_API QuickSlotEntry
    {
        REFLECT_BODY();

        PROPERTY()
        QuickSlotKind _kind{ QuickSlotKind::Empty };
        PROPERTY()
        hashed_string _entryID{}; ///< 종류에 따라 아이템 id · 어빌리티 id · 매크로 이름

        bool isEmpty() const { return _kind == QuickSlotKind::Empty || _entryID.empty(); }
    };

    /** @struct QuickSlotBar @brief 퀵슬롯 전체와 지금 쪽입니다. 칸 번호는 0 부터 `kSlotCount` 미만의 전체 번호입니다. */
    REFLECT()
    struct SW_GAME_API QuickSlotBar
    {
        REFLECT_BODY();

        static constexpr int32 kSlotsPerPage = 8;
        static constexpr int32 kPageCount    = 4;
        static constexpr int32 kSlotCount    = kSlotsPerPage * kPageCount;

        PROPERTY()
        vector<QuickSlotEntry> _entryList{};
        PROPERTY()
        int32 _activePage{ 0 };

        /** @brief 지금 쪽의 칸 @p local(0 ~ 7)의 전체 번호입니다. */
        int32 toSlotIndex( int32 local ) const { return _activePage * kSlotsPerPage + local; }

        /** @brief 칸 @p index 에 @p entry 를 올립니다(빈 것이면 비웁니다). 번호가 범위 밖이면 false 입니다. */
        [[nodiscard]] bool assign( int32 index, const QuickSlotEntry& entry )
        {
            if ( index < 0 || index >= kSlotCount )
                return false;
            if ( static_cast<int32>( _entryList.size() ) != kSlotCount )
                _entryList.resize( static_cast<size_t>( kSlotCount ) );
            _entryList[static_cast<size_t>( index )] = entry.isEmpty() ? QuickSlotEntry{} : entry;
            return true;
        }

        /** @brief 어빌리티 @p fromID 를 올린 칸을 모두 @p toID 로 바꿉니다(스킬 진화 · 되돌리기). */
        void replaceAbility( const hashed_string& fromID, const hashed_string& toID )
        {
            for ( QuickSlotEntry& entry : _entryList )
            {
                if ( entry._kind == QuickSlotKind::Ability && entry._entryID == fromID )
                    entry._entryID = toID;
            }
        }

        /** @brief 두 칸을 맞바꿉니다. */
        [[nodiscard]] bool swapSlots( int32 first, int32 second )
        {
            const QuickSlotEntry firstEntry  = getEntry( first );
            const QuickSlotEntry secondEntry = getEntry( second );
            const bool           bInRange    = 0 <= first && first < kSlotCount && 0 <= second && second < kSlotCount;
            if ( bInRange == false )
                return false;
            (void)assign( first, secondEntry );
            (void)assign( second, firstEntry );
            return true;
        }

        /** @brief 칸의 내용입니다. 비었거나 범위 밖이면 빈 칸입니다. */
        QuickSlotEntry getEntry( int32 index ) const
        {
            return 0 <= index && index < static_cast<int32>( _entryList.size() ) ? _entryList[static_cast<size_t>( index )] : QuickSlotEntry{};
        }

        /** @brief 쪽을 @p direction 만큼 넘깁니다(끝에서 처음으로 돕니다). */
        void cyclePage( int32 direction ) { _activePage = MathUtil::wrapIndex( _activePage + direction, kPageCount ); }

        bool isEmpty() const
        {
            for ( const QuickSlotEntry& entry : _entryList )
            {
                if ( entry.isEmpty() == false )
                    return false;
            }
            return true;
        }
    };
} // namespace sw
