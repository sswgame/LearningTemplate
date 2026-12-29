/**
 * @file NetTableID.h
 * @brief 표에서만 나오는 네트 번호(`NetTableID`)와 그 표(`NetIDTable`), 와이어에서 읽은 번호를 가르는 모음(`NetTableIDSet`), 오브젝트 id 구간(`NetObjectIDRange`)입니다.
 * @details 번호 공간마다 정책이 기반 정수와 범위를 준다. 복제 타입 번호(`NetObjectTypeID`)와 채널 메시지 종류(`NetMessageTypeID`)는 정책이 달라 형식도 다르므로
 *          한쪽 번호를 다른 쪽 자리에 넘기면 컴파일되지 않는다. 번호는 게임 · 키트가 정의한 표에서만 나와 표에 없는 번호도 컴파일되지 않고,
 *          표 하나의 겹침 · 범위는 표를 만들 때 static_assert 가 본다. 한 세션에 표 둘이 함께 올라가면 `isDisjointWith` 를 static_assert 로 건다.
 *          와이어에서 읽은 정수를 번호로 바꾸는 길은 `NetTableIDSet::tryFromWire` 하나이고, 모음에 없는 번호는 거절한다.
 *          언리얼은 복제 클래스를 NetGUID 표에 등록해 번호를 받고 표에 없는 GUID 가 오면 그 묶음을 버린다. Mirror · NGO 는 메시지 형식 이름의 해시를 메시지 id 로 쓴다.
 *          여기는 번호를 사람이 적은 표에 두어 겹침을 실행 중 해시 충돌로 찾지 않고 컴파일에서 잡는다.
 *          표의 줄 하나(`NetReplicatedTypeDesc`)가 번호 · 상태 형식 · 받는 쪽을 함께 적고, 핸드셰이크 등록(`NetMessageChannel::registerReplicatedTypes`)과 받는 모음(`makeReceivedSet`)은
 *          그 줄에서 나온다. 타입을 더할 때 고치는 곳은 그 줄이다(언리얼은 `UCLASS` 선언 하나가 복제 등록까지 낸다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Foundation/Network/NetProtocol.h"

#include <cstddef>
#include <initializer_list>
#include <type_traits>

namespace sw
{
    /** @brief 복제 타입 번호의 공간입니다. 와이어 칸(스냅샷의 가변 정수 · `MMONetObjectEnterEntry::_typeID`)은 uint32 이고 핸드셰이크(`NetMessageChannel::registerReplicatedType`)가 uint8 로 올려 1 ~ 255 다. */
    struct NetObjectTypePolicy
    {
        using Value                  = uint32;
        static constexpr uint32 kMin = 1;
        static constexpr uint32 kMax = 0xFFu;
    };

    /** @brief 채널 메시지 종류(`NetMessageChannel::registerMessage`)의 공간입니다. 첫 바이트로 라우팅되므로 엔진 · 키트 · 런타임 표와 겹치지 않게 게임 영역(`NetMessageRange::kGame` ~ 0xFF)만 쓴다. */
    struct NetMessageTypePolicy
    {
        using Value                  = uint8;
        static constexpr uint32 kMin = NetMessageRange::kGame;
        static constexpr uint32 kMax = 0xFFu;
    };

    template <typename TPolicy, typename... TDesc>
    struct NetIDTable;
    template <typename TPolicy>
    class NetTableIDSet;

    /**
     * @class NetTableID
     * @brief 정책 @p TPolicy 공간의 번호 하나입니다. 표(`NetIDTable::get`)와 와이어 경계(`NetTableIDSet::tryFromWire`)만 만든다.
     */
    template <typename TPolicy>
    class NetTableID
    {
    public:
        using Policy = TPolicy;
        using Value  = typename TPolicy::Value;

        constexpr Value getValue() const { return _value; }

        friend constexpr bool operator==( NetTableID left, NetTableID right ) { return left._value == right._value; }
        friend constexpr bool operator!=( NetTableID left, NetTableID right ) { return left._value != right._value; }
        // 정수와 견주는 연산자는 두지 않는다. 받은 정수는 `NetTableIDSet::tryFromWire` 로 번호가 된 뒤에만 견준다.

        /** @brief 번호들이 모두 정책 범위(`kMin` ~ `kMax`) 안이고 서로 다르면 true 입니다. */
        template <size_t N>
        static constexpr bool isValidTable( const uint32 ( &arrValue )[N] )
        {
            for ( size_t left = 0; left < N; ++left )
            {
                if ( arrValue[left] < TPolicy::kMin || arrValue[left] > TPolicy::kMax )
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
        template <typename TOtherPolicy, typename... TDesc>
        friend struct NetIDTable;
        friend class NetTableIDSet<TPolicy>;

        constexpr explicit NetTableID( Value value )
            : _value{ value }
        {
        }

    private:
        Value _value;
    };

    /**
     * @struct NetIDDesc
     * @brief 표의 줄 하나입니다. 와이어 번호 @p kWireValue 에 이름표 @p TKey 를 붙인다. 이름표는 이 줄에서 처음 선언하는 빈 형식이고(`struct MyPawnNetType`) 정의는 없다.
     */
    template <typename TKey, uint32 kWireValue>
    struct NetIDDesc
    {
        using Key                      = TKey;
        static constexpr uint32 kValue = kWireValue;
    };

    /**
     * @struct NetReplicatedTypeDesc
     * @brief 복제 타입 표의 줄 하나입니다. 번호에 상태 형식 @p TState 와 받는 쪽 @p kReceivedBy(게임이 정한 열거)를 함께 적는다.
     * @tparam TState `Replicated` 칸이 있는 구조체. 이름으로만 찾으므로 여기서 앞 선언해도 된다. 스스로 스키마 해시를 싣는 코덱의 타입은 void 이고 핸드셰이크에 올리지 않는다
     */
    template <typename TKey, uint32 kWireValue, typename TState, auto kReceivedBy>
    struct NetReplicatedTypeDesc : NetIDDesc<TKey, kWireValue>
    {
        using State                     = TState;
        static constexpr auto kReceiver = kReceivedBy;
    };

    /**
     * @struct NetIDTable
     * @brief 줄 @p TDesc 의 번호를 정책 @p TPolicy 공간의 번호로 내주는 표입니다. 이름 · 번호는 그 줄 하나에만 적는다.
     * @details 줄을 멤버로 선언하는 `StructRows` 대신 형식 묶음이다. 줄마다 상태 형식이 다르고, 겹침을 상수식에서 봐야 한다(넷 메시지 표 `NetMessageTable` 과 같은 꼴이다).
     * @code
     *     using MyTypes = NetObjectTypeTable<NetIDDesc<struct MyPawnNetType, 1>, NetIDDesc<struct MyCrateNetType, 1>>; // 컴파일 실패: "번호가 겹치거나 정책 범위 밖이다"
     *     constexpr NetObjectTypeID kPawnType = MyTypes::get<MyPawnNetType>();
     * @endcode
     */
    template <typename TPolicy, typename... TDesc>
    struct NetIDTable
    {
        using Policy = TPolicy;
        using ID     = NetTableID<TPolicy>;

        static constexpr uint32 kArrID[] = { TDesc::kValue... };
        static_assert( ID::isValidTable( kArrID ), "번호가 겹치거나 정책 범위 밖이다" );

        static constexpr bool contains( uint32 value )
        {
            for ( const uint32 listed : kArrID )
            {
                if ( listed == value )
                    return true;
            }
            return false;
        }

        /** @brief 이름표 @p TKey 줄의 번호입니다. */
        template <typename TKey>
        static constexpr ID get()
        {
            static_assert( ( 0u + ... + ( std::is_same_v<TKey, typename TDesc::Key> ? 1u : 0u ) ) == 1u, "표에 없거나 두 줄이 나눠 쓴 이름표다" );
            return ID{ static_cast<typename ID::Value>( ( 0u + ... + ( std::is_same_v<TKey, typename TDesc::Key> ? TDesc::kValue : 0u ) ) ) };
        }

        /** @brief 받는 쪽이 @p kReceiver 인 줄(`NetReplicatedTypeDesc`)의 번호 모음입니다. 그런 줄이 없으면 컴파일되지 않는다. */
        template <auto kReceiver>
        static constexpr NetTableIDSet<TPolicy> makeReceivedSet()
        {
            static_assert( ( ( TDesc::kReceiver == kReceiver ) || ... ), "받는 번호가 하나도 없는 쪽이다" );
            NetTableIDSet<TPolicy> received{};
            ( ( TDesc::kReceiver == kReceiver ? received.add( get<typename TDesc::Key>() ) : void() ), ... );
            return received;
        }

        /** @brief 같은 세션에 함께 올라가는 같은 공간의 표 @p TOther 와 번호가 겹치지 않으면 true 입니다. */
        template <typename TOther>
        static constexpr bool isDisjointWith()
        {
            static_assert( std::is_same_v<typename TOther::Policy, TPolicy>, "다른 번호 공간의 표와는 견주지 않는다" );
            for ( const uint32 listed : kArrID )
            {
                if ( TOther::contains( listed ) )
                    return false;
            }
            return true;
        }
    };

    /**
     * @class NetTableIDSet
     * @brief 수신 자리 하나가 받는 번호의 모음입니다. 와이어에서 읽은 정수를 번호로 바꾸는 길(`tryFromWire`)은 이것뿐이다.
     * @details 표에서 꺼낸 번호로만 채우므로 모음의 번호는 모두 표를 지난 것이다. 비트 256 개(32 바이트) 값이라 수신자가 그대로 든다.
     */
    template <typename TPolicy>
    class NetTableIDSet
    {
        static constexpr uint32 kValueSpace = 256; ///< 바이트 하나 폭의 번호 공간
        static constexpr uint32 kWordBits   = 32;
        static constexpr uint32 kWordCount  = kValueSpace / kWordBits;
        static_assert( TPolicy::kMax < kValueSpace, "모음은 바이트 하나 폭의 번호 공간만 담는다" );

    public:
        using ID = NetTableID<TPolicy>;

        constexpr NetTableIDSet( std::initializer_list<ID> listID )
            : _arrMask{}
        {
            for ( const ID id : listID )
            {
                add( id );
            }
        }

        constexpr void add( ID id ) { _arrMask[id._value / kWordBits] |= 1u << ( id._value % kWordBits ); }
        constexpr bool contains( ID id ) const { return containsValue( id._value ); }

        /** @brief 와이어에서 읽은 @p wireValue 가 모음에 있으면 그 번호, 없으면 nullopt 입니다. 거절 로그는 무엇을 읽다 거절했는지 아는 부르는 쪽이 남긴다. */
        [[nodiscard]] optional<ID> tryFromWire( uint32 wireValue ) const
        {
            if ( containsValue( wireValue ) == false )
                return nullopt;
            return ID{ static_cast<typename ID::Value>( wireValue ) };
        }

    private:
        constexpr bool containsValue( uint32 value ) const { return value <= TPolicy::kMax && ( ( _arrMask[value / kWordBits] >> ( value % kWordBits ) ) & 1u ) != 0; }

    private:
        uint32 _arrMask[kWordCount];
    };

    using NetObjectTypeID   = NetTableID<NetObjectTypePolicy>;
    using NetObjectTypeSet  = NetTableIDSet<NetObjectTypePolicy>;
    using NetMessageTypeID  = NetTableID<NetMessageTypePolicy>;
    using NetMessageTypeSet = NetTableIDSet<NetMessageTypePolicy>;
    template <typename... TDesc>
    using NetObjectTypeTable = NetIDTable<NetObjectTypePolicy, TDesc...>;
    template <typename... TDesc>
    using NetMessageTypeTable = NetIDTable<NetMessageTypePolicy, TDesc...>;

    /** @brief 복제 오브젝트 id 구간 `[_first, _end)` 입니다. 한 복제 서버의 구간들은 구조체 하나의 멤버로 선언하고 `isDisjoint( StructRows<…>::copy( … )._arrRow )` 를 static_assert 로 건다(구간을 더할 때 목록을 따로 고치지 않는다). */
    struct NetObjectIDRange
    {
        uint32 _first;
        uint32 _end;

        constexpr uint32 getCount() const { return _end - _first; }
        constexpr bool   contains( uint32 objectID ) const { return _first <= objectID && objectID < _end; }
        constexpr bool   overlaps( const NetObjectIDRange& other ) const { return _first < other._end && other._first < _end; }

        /** @brief 구간마다 비지 않았고 서로 겹치지 않으면 true 입니다. */
        template <size_t N>
        static constexpr bool isDisjoint( const NetObjectIDRange ( &arrRange )[N] )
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
