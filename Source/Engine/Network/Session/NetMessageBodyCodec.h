/**
 * @file NetMessageBodyCodec.h
 * @brief 본문이 스키마 결합형(B, `REFLECT` 구조체)인 게임 넷 메시지의 서술자입니다. 본문 판이 그 형식의 스키마 해시라 손으로 올리지 않습니다.
 * @details 넷 메시지의 본문은 모두 이 서술자다. 손으로 쓰는 비트 본문은 키트마다 넘침 검사 · 열거자 범위 검사를 따로 적었고, 배치를 바꾸고 손 판을 올리지 않으면
 *          다른 빌드와 갈리지 않아 없앴다. 이 서술자는 본문 형식 하나에서 셋을 낸다(GameServer PacketGenerator 의 스키마 → 코드 · 판 자리, 언리얼 `USTRUCT` 넷 직렬화).
 *          - 쓰기: `NetMessageWriter::writeMessage<TTable, 이름표>( body )` — 범위 밖 값은 오류 로그와 false(보내지 않는다).
 *          - 읽기: 표 처리기(`NetTableHandler`)가 본문을 다 읽고 `receive( NetMessageKey<이름표>, const NetMessageContext&, const Body& )` 를 부른다. 잘림 · 남는 비트 · 범위 밖 값은 Malformed.
 *          - 판: `getBodyRevision` 이 스키마 해시를 접은 값이고 `NetMessageTable::computeWireVersion` 에 섞인다. 라우터가 영역마다 그 판을 상대와 맞추고 다르면 끊는다 —
 *            그래서 본문은 스키마 해시 머리 없이 싣는다(`NetMessageChannel` 이 핸드셰이크로 확인한 채널 안에서 머리를 빼는 것과 같은 이유).
 * @code
 *     REFLECT() struct TurnJoinBody { REFLECT_BODY(); PROPERTY() uint32 _roomID{ 0 }; };
 *     using Table = NetMessageTable<NetKitMessageRange::kTurnRelay, NetMessageBodyDesc<struct NetTurnRelayJoinMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, TurnJoinBody>>;
 *     if ( _messageWriter.writeMessage<Table, NetTurnRelayJoinMessage>( body ) ) (void)_messageWriter.send( peers, NetSendTarget::connection( 0 ) );
 *     NetHandleResult receive( NetMessageKey<NetTurnRelayJoinMessage>, const NetMessageContext& context, const TurnJoinBody& body );
 * @endcode
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Message/NetSendBudget.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct NetMessageBodyCodec
     * @brief 넷 메시지 본문을 스키마 해시 머리 없이 쓰고 읽는 창구입니다(`LayoutSerializer` 의 friend). `NetMessageBodyDesc` 만 부른다.
     */
    struct NetMessageBodyCodec
    {
        template <typename TBody>
        [[nodiscard]] static bool write( const TBody& body, BitWriter& writer )
        {
            if ( LayoutSerializer::writeBody( body, writer ) )
                return true;
            SW_LOG_ERROR_ID( "Net.MessageBodyOutOfRange", "NetMessageBody: a field of %# is out of its declared range - the message is not sent", ReflectTypeName::typeFullyQualifiedName<TBody>().c_str() );
            return false;
        }

        template <typename TBody>
        [[nodiscard]] static bool read( BitReader& reader, TBody& outBody )
        {
            return LayoutSerializer::readBody( reader, outBody ) == LayoutReadResult::Ok;
        }

        /** @brief 64 비트 스키마 해시를 와이어 버전 칸(32 비트)으로 접습니다. */
        template <typename TBody>
        [[nodiscard]] static uint32 computeRevision()
        {
            const uint64 schemaHash = LayoutSerializer::getSchemaHash<TBody>();
            return static_cast<uint32>( schemaHash ) ^ static_cast<uint32>( schemaHash >> 32 );
        }
    };

    /**
     * @brief 본문이 스키마 결합형 @p TBody 인 메시지 서술자입니다.
     * @tparam TKey 이름표. 표의 줄에서 처음 선언하는 빈 형식이다(`struct NetTurnRelayJoinMessage`)
     * @tparam Offset 영역 안 번호(0 ~ 15)
     * @tparam Channel 이 메시지가 나가는 채널. 보내는 쪽이 고르는 메시지는 `NetSenderChannelBodyDesc` 다
     * @tparam TBody `REFLECT` 구조체. 레이아웃 스키마가 없으면 첫 사용(처리기 등록 때 판 계산)에서 이유를 남기고 멈춘다(`LayoutSerializer::findSchema`)
     */
    template <typename TKey, uint8 Offset, NetMessageDirection Direction, NetChannelType Channel, typename TBody>
    struct NetMessageBodyDesc
    {
        using Key  = TKey;
        using Body = TBody;

        static constexpr uint8               kOffset        = Offset;
        static constexpr NetMessageDirection kDirection     = Direction;
        static constexpr NetChannelType      kChannel       = Channel;
        static constexpr NetChannelPolicy    kChannelPolicy = NetChannelPolicy::Descriptor;
        static_assert( Offset < NetMessageRange::kSize, "a message must fit inside its range" );

        /** @brief 본문 판 — 본문 형식의 스키마 해시입니다. 필드 · 범위 · 순서를 바꾸면 저절로 바뀐다. */
        static uint32             getBodyRevision() { return NetMessageBodyCodec::computeRevision<TBody>(); }
        [[nodiscard]] static bool writeBody( const TBody& body, BitWriter& writer ) { return NetMessageBodyCodec::write( body, writer ); }
        /** @brief 남은 비트 전체를 본문 하나로 읽습니다. 잘림 · 남는 비트 · 범위 밖 값이면 false 이고 @p outBody 는 그대로다. */
        [[nodiscard]] static bool readBody( BitReader& reader, TBody& outBody ) { return NetMessageBodyCodec::read( reader, outBody ); }
    };

    /**
     * @brief 보내는 쪽이 상태에 따라 채널을 고르는 메시지의 서술자입니다(원격 호출의 신뢰 여부, 멈춘 덩어리 자세). @p DefaultChannel 은 평소 채널이다.
     * @details 고르는 자리는 `NetMessageWriter::writeMessage( body, channel )` 하나다 — 이 서술자가 아니면 채널을 받는 쓰기가 컴파일되지 않는다.
     */
    template <typename TKey, uint8 Offset, NetMessageDirection Direction, NetChannelType DefaultChannel, typename TBody>
    struct NetSenderChannelBodyDesc : NetMessageBodyDesc<TKey, Offset, Direction, DefaultChannel, TBody>
    {
        static constexpr NetChannelPolicy kChannelPolicy = NetChannelPolicy::SenderChooses;
    };

    /**
     * @class NetBodyBudget
     * @brief 본문 하나에 들어가는 만큼만 목록 항목을 담게 합니다. 항목의 크기는 따로 셈하지 않고 스키마로 써 본 비트 수입니다.
     * @details 크기를 세는 함수를 쓰기와 짝으로 손으로 맞추면 칸을 더할 때 어긋난다. 목록 길이 칸은 스키마의 `MaxCount` 로 폭이 정해져 있어 빈 본문의 크기에 이미 들어 있다.
     *          첫 항목의 예외(작은 예산이어도 채널 상한까지 허용)는 `NetSendBudget` 그대로다.
     * @code
     *     NetBodyBudget budget{ maxBytes };
     *     budget.reserve( body );                                   // 종류 바이트 · 월드 세대 · 목록을 비운 본문
     *     for ( each item ) if ( budget.tryReserve( item ) ) body._listItem.push_back( item );
     * @endcode
     */
    REFLECT( DevReflect )
    class NetBodyBudget
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 메시지 전체가 @p maxBytes 를 넘지 않게 합니다. @p limitBytes 는 보낼 채널의 상한입니다(`NetSendBudget`). */
        explicit NetBodyBudget( int32 maxBytes, int32 limitBytes = NetConnection::kMaxSingleMessageSize )
            : _budget{ maxBytes, limitBytes }
            , _scratch{}
        {
            _budget.reserveBits( kMessageHeadBits );
        }

        /** @brief 반드시 싣는 @p part(목록을 아직 채우지 않은 본문)의 비트를 셉니다. */
        template <typename TPart>
        void reserve( const TPart& part )
        {
            _budget.reserveBits( measureBits( part ) );
        }
        /** @brief @p item 이 남은 예산에 들어가면 세고 true 입니다. 범위 밖 값이 있어 실을 수 없는 항목도 false 입니다(그 항목만 빠지고 메시지는 나간다). */
        template <typename TItem>
        [[nodiscard]] bool tryReserve( const TItem& item )
        {
            const int32 bitCount = measureBits( item );
            return bitCount >= 0 && _budget.tryReserveBits( bitCount );
        }
        /** @brief 범위 없는 부호 없는 정수 항목(`vector<uint32>` — 번호 목록)입니다. 구조체가 아니라 써 볼 스키마가 없다. */
        [[nodiscard]] bool tryReserveUint( uint64 value ) { return _budget.tryReserveBits( BitMath::computeVarUintBits( value ) ); }

    private:
        static constexpr int32 kMessageHeadBits = 16; ///< 종류 바이트 + 월드 세대 바이트(월드 범위가 아닌 표는 한 바이트 덜 쓴다)

        /** @brief 써 본 비트 수입니다. 범위 밖 값이 있으면 음수입니다. */
        template <typename TPart>
        int32 measureBits( const TPart& part )
        {
            _scratch.clear();
            return NetMessageBodyCodec::write( part, _scratch ) ? _scratch.getBitCount() : constant::invalid_index::kInt32;
        }

    private:
        PROPERTY( NoSave )
        NetSendBudget _budget;
        BitWriter     _scratch; ///< 크기를 재는 버퍼. 항목마다 다시 쓴다
    };
} // namespace sw
