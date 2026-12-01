/**
 * @file NetObjectTypeID.h
 * @brief 복제 오브젝트의 타입 번호(`NetObjectTypeID`)와 그 번호를 내주는 표(`NetObjectTypeTable`), 오브젝트 id 구간(`NetObjectIDRange`)입니다.
 * @details 타입 번호는 핸드셰이크(`NetMessageChannel::registerReplicatedType`)가 uint8 로 올리는 한 공간이라 한 복제 세션 안에서 겹치면 안 된다.
 *          번호는 게임 · 키트가 정의한 표에서만 나오므로 표에 없는 번호는 컴파일되지 않고, 표 하나의 겹침 · 범위는 표를 만들 때 static_assert 가 본다.
 *          한 세션에 표 둘이 함께 올라가면 `isDisjointWith` 를 static_assert 로 건다(언리얼이 복제 클래스를 NetGUID 표에 등록해 번호를 받는 자리).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include <cstddef>
#include <type_traits>

namespace sw
{
    template <typename TEnum, TEnum... kValues>
    struct NetObjectTypeTable;

    /**
     * @class NetObjectTypeID
     * @brief 복제 오브젝트 타입 번호 하나입니다. `NetObjectTypeTable::get` 만 만든다.
     * @details 와이어에서 읽은 번호(`NetObjectState::_typeID` 같은 uint32)와는 `==` · `!=` 로 견준다. 받은 번호로 이 형식을 만드는 길은 두지 않는다.
     */
    class NetObjectTypeID
    {
    public:
        constexpr uint32 getValue() const { return _value; }

        friend constexpr bool operator==( NetObjectTypeID typeID, uint32 wireValue ) { return typeID._value == wireValue; }
        friend constexpr bool operator==( uint32 wireValue, NetObjectTypeID typeID ) { return typeID._value == wireValue; }
        friend constexpr bool operator!=( NetObjectTypeID typeID, uint32 wireValue ) { return typeID._value != wireValue; }
        friend constexpr bool operator!=( uint32 wireValue, NetObjectTypeID typeID ) { return typeID._value != wireValue; }

        /** @brief 번호들이 모두 핸드셰이크 범위(1 ~ 255) 안이고 서로 다르면 true 입니다. */
        template <size_t N>
        static constexpr bool isValidTable( const uint32 ( &arrValue )[N] )
        {
            for ( size_t left = 0; left < N; ++left )
            {
                if ( arrValue[left] == 0 || arrValue[left] > 0xFFu )
                    return false;
                for ( size_t right = left + 1; right < N; ++right )
                {
                    if ( arrValue[left] == arrValue[right] )
                        return false;
                }
            }
            return true;
        }

    private:
        template <typename TEnum, TEnum... kValues>
        friend struct NetObjectTypeTable;

        constexpr explicit NetObjectTypeID( uint32 value )
            : _value{ value }
        {
        }

    private:
        uint32 _value;
    };

    /**
     * @struct NetObjectTypeTable
     * @brief 열거 @p TEnum 의 값 @p kValues 를 복제 타입 번호로 내주는 표입니다. 열거자를 더하면 이 목록에도 넣어야 `get` 이 컴파일된다.
     */
    template <typename TEnum, TEnum... kValues>
    struct NetObjectTypeTable
    {
        static_assert( std::is_enum_v<TEnum>, "NetObjectTypeTable 은 열거 값으로 정의한다" );

        static constexpr uint32 kArrValue[] = { static_cast<uint32>( kValues )... };
        static_assert( NetObjectTypeID::isValidTable( kArrValue ), "복제 타입 번호가 겹치거나 핸드셰이크 범위(1 ~ 255) 밖이다" );

        static constexpr bool contains( uint32 value )
        {
            for ( const uint32 listed : kArrValue )
            {
                if ( listed == value )
                    return true;
            }
            return false;
        }

        template <TEnum kValue>
        static constexpr NetObjectTypeID get()
        {
            static_assert( contains( static_cast<uint32>( kValue ) ), "표 목록에 없는 열거자다 - NetObjectTypeTable 의 값 목록에 넣어야 겹침 검사를 받는다" );
            return NetObjectTypeID{ static_cast<uint32>( kValue ) };
        }

        /** @brief 같은 복제 세션에 함께 올라가는 표 @p TOther 와 번호가 겹치지 않으면 true 입니다. */
        template <typename TOther>
        static constexpr bool isDisjointWith()
        {
            for ( const uint32 listed : kArrValue )
            {
                if ( TOther::contains( listed ) )
                    return false;
            }
            return true;
        }
    };

    /** @brief 복제 오브젝트 id 구간 `[_first, _end)` 입니다. 한 복제 서버의 구간들은 `areDisjoint` 를 static_assert 로 건다. */
    struct NetObjectIDRange
    {
        uint32 _first;
        uint32 _end;

        constexpr uint32 getCount() const { return _end - _first; }
        constexpr bool   contains( uint32 objectID ) const { return _first <= objectID && objectID < _end; }
        constexpr bool   overlaps( const NetObjectIDRange& other ) const { return _first < other._end && other._first < _end; }

        /** @brief 구간마다 비지 않았고 서로 겹치지 않으면 true 입니다. */
        template <size_t N>
        static constexpr bool areDisjoint( const NetObjectIDRange ( &arrRange )[N] )
        {
            for ( size_t left = 0; left < N; ++left )
            {
                if ( arrRange[left]._first >= arrRange[left]._end )
                    return false;
                for ( size_t right = left + 1; right < N; ++right )
                {
                    if ( arrRange[left].overlaps( arrRange[right] ) )
                        return false;
                }
            }
            return true;
        }
    };
} // namespace sw
