/**
 * @file NetMessageTable.h
 * @brief 게임 넷 메시지(종류 바이트 + 본문)의 서술자 표입니다. 메시지마다 (이름표, 영역 안 번호, 방향, 기본 채널, 본문 형식)을 표의 줄 하나에 적고,
 *        받는 종류 마스크 · 종류별 디스패치 · 와이어 버전이 모두 표에서 나옵니다.
 * @details 메시지를 더할 때 고치는 곳은 표의 줄 하나다. 이름표는 그 줄에서 처음 선언하는 빈 형식이고(`struct NetTurnRelayJoinMessage`) 정의는 없다. 네임스페이스 안에 서므로 표마다 다른 이름을 쓴다.
 *          서술자는 표의 `MessageOf<이름표>`, 종류 바이트는 `getTypeOf<이름표>()` 가 준다(복제 타입 표 `NetIDTable` 과 같은 꼴이다).
 *          예전에는 키트마다 종류 상수(`영역 + n`), 손으로 쓴 마스크(`1u << ( kX - kBase )` 16 곳), 손 `switch` · `if` 디스패치, 손으로 올리는 키트 와이어 버전
 *          (`NetKitWireVersion`)이 따로 놀았다. 마스크에서 종류 하나를 빠뜨리면 라우터가 그 메시지를 버렸고, 메시지를 더해도 버전을 올리지 않으면 다른 빌드와 갈리지 않았다.
 *          - 처리기는 `NetTableHandler<TDerived, TTable, 받는 방향>` 으로 선다. 받는 메시지는 줄의 방향(과 `NetHandledMessageDesc`)에서 나오므로 목록을 따로 적지 않고,
 *            받는 메시지마다 `receive( NetMessageKey<이름표>, const NetMessageContext&, const Body& )` 오버로드가 없으면 컴파일되지 않는다.
 *          - 메시지는 모두 본문 형식(`Body`)을 가진다(Engine 의 `NetMessageBodyDesc`, 본문은 `REFLECT` 스키마 결합형). 처리기는 본문을 읽지 않는다 —
 *            표가 본문을 다 읽고(잘림 · 남는 비트 · 범위 밖 값 · 등록 밖 열거자는 Malformed) 넘긴다. 본문 형식이 없는 서술자는 컴파일되지 않는다.
 *            보내는 쪽은 `NetMessageWriter::writeMessage<TTable, 이름표>( body )` 하나다.
 *          - 와이어 버전(`computeWireVersion`)은 영역과 메시지마다 (번호, 방향, 채널, 본문 판)을 섞은 값이다. 메시지를 더하거나 빼거나 방향 · 채널을 바꾸면 저절로 바뀐다.
 *            본문 판은 그 형식의 스키마 해시다(`getBodyRevision`) — 필드 · 범위 · 순서를 바꾸면 저절로 바뀐다(GameServer PacketGenerator 의 자리).
 *          gRPC 서비스 서술자, 언리얼 `NetSerialize` 를 가진 RPC 표의 자리입니다(기억에 의존).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/NetProtocol.h"

#include <type_traits>

namespace sw
{
    /** @brief 메시지 이름표 @p TKey 를 값으로 넘기는 빈 형식입니다. 이름표는 정의가 없어 값으로 만들 수 없다. 처리기의 `receive` · `getHoldKey` 오버로드를 고른다. */
    template <typename TKey>
    struct NetMessageKey
    {
    };

    /**
     * @brief 서술자 @p TMessage 를 처리기 @p THandler 만 받습니다. 한 영역을 여러 처리기가 나눠 받는 표(락스텝 · 롤백)의 줄에 적는다. void 이면 받는 처리기가 없다(라우터가 버린다).
     * @details 나눠 받는 표의 줄에서 빠뜨리면 그 표의 모든 처리기가 받아야 하므로 `receive` 가 없는 쪽이 컴파일되지 않는다.
     */
    template <typename TMessage, typename THandler>
    struct NetHandledMessageDesc : TMessage
    {
        using Handler = THandler;
    };

    /**
     * @brief 서술자 @p TMessage 에 보류를 선언합니다 — 받는 쪽이 아직 처리할 수 없으면(`NetHandleResult::NotReady`) @p HoldMilliseconds 동안 들고 있다가 순서대로 다시 주고, 끝내 못 전하면 보낸 쪽에 알린다.
     * @details 전달 약속은 채널 이름이 아니라 메시지 선언이 갖는다. 처리기에 `uint64 getHoldKey( NetMessageKey<이름표>, const Body& ) const`(같은 열쇠끼리 순서를 지킨다)가 없으면 컴파일되지 않는다.
     */
    template <typename TMessage, uint32 HoldMilliseconds>
    struct NetHeldMessageDesc : TMessage
    {
        static_assert( HoldMilliseconds > 0, "a held message needs a time limit" );
        static constexpr uint32 kHoldMilliseconds = HoldMilliseconds;
    };

    /**
     * @brief 서버 수신 상한의 단계입니다(`NetLimitedMessageDesc` — 한 연결이 `poll` 한 번에 보내는 수). 정상 게임이 닿지 않는 값이다.
     * @details 정상 클라이언트가 `poll` 한 번에 가장 많이 몰아 보내는 때는 서버가 멈췄다 깬 뒤다. 그 길이는 연결 시한(`NetEndpointDesc::_timeout`, 5 초)을 넘지 못한다 —
     *          넘으면 클라이언트가 먼저 끊는다. 신뢰 메시지는 서버가 확인을 보내지 못하는 동안 창(`NetConnection::kReliableWindow`, 256)까지만 나가므로, 상한이 창 이상이면
     *          디버거로 오래 세운 서버에서도 정상 연결이 끊기지 않는다(`NetMessageRouter.cpp` 의 단언). 그래서 사람이 시키는 일도 64 가 아니라 창이다 — 64 면 5 초 멈춤에 초당 13 번이라 연타에 끊긴다.
     */
    struct NetRequestLimit
    {
        static constexpr uint32 kCommand = 256;  ///< 사람이 시키는 일(참가 · 나가기 · 행동 · 건너뛰기) — 신뢰 창 하나. 5 초에 초당 50 번
        static constexpr uint32 kPerTick = 640;  ///< 틱마다 하나씩 보내는 비신뢰(입력 · 확인) — 128 Hz × 5 초. 넘으면 버릴 뿐 끊지 않는다
        static constexpr uint32 kBurst   = 1024; ///< 한꺼번에 몰리는 것(어긋난 대상마다의 요청 · 원격 호출 · 락스텝) — 신뢰는 창 넷, 비신뢰 원격 호출은 초당 200 번 × 5 초
    };

    /**
     * @brief 서술자 @p TMessage 에 서버가 한 연결에게서 `poll` 한 번에 받는 상한을 선언합니다. 서버로 갈 수 있는 메시지(`ToServer` · `Both`)는 이것이 없으면 받는 처리기가 컴파일되지 않는다.
     * @details 상한은 "틱 하나에 한 클라이언트가 시킬 수 있는 일" 이다 — 초당 수가 아니라 `poll` 마다라 서버가 느려진 만큼 저절로 준다(Housing 의 틱당 요청 · 합성 대조 줄 수와 같은 단위).
     *          넘은 비신뢰 메시지는 버리고 센다(늦거나 잃어도 되는 것이다). 넘은 신뢰 메시지는 전달 약속을 어길 수 없어 그 연결을 끊는다(언리얼 RPC DoS 감지의 끊기 단계).
     *          상한은 서버가 멈췄다 깬 뒤 몰려온 정상 트래픽보다 넉넉히 적는다.
     */
    template <typename TMessage, uint32 MaxPerPoll>
    struct NetLimitedMessageDesc : TMessage
    {
        static_assert( TMessage::kDirection != NetMessageDirection::ToClient, "only messages that travel to the server have a request limit" );
        static_assert( 0 < MaxPerPoll && MaxPerPoll <= 0xFFFF, "a request limit is 1 to 65535" );
        static constexpr uint32 kMaxPerPoll = MaxPerPoll;
    };

    namespace internal
    {
        template <typename TMessage, typename = void>
        struct MaxPerPoll : std::integral_constant<uint32, 0u>
        {
        };
        template <typename TMessage>
        struct MaxPerPoll<TMessage, std::void_t<decltype( TMessage::kMaxPerPoll )>> : std::integral_constant<uint32, TMessage::kMaxPerPoll>
        {
        };

        template <typename TMessage, typename = void>
        struct IsHeld : std::false_type
        {
        };
        template <typename TMessage>
        struct IsHeld<TMessage, std::void_t<decltype( TMessage::kHoldMilliseconds )>> : std::true_type
        {
        };

        template <typename TMessage, typename = void>
        struct HasBody : std::false_type
        {
        };
        template <typename TMessage>
        struct HasBody<TMessage, std::void_t<typename TMessage::Body>> : std::true_type
        {
        };

        template <typename TMessage, typename THandler, typename = void>
        struct IsHandledBy : std::true_type
        {
        };
        template <typename TMessage, typename THandler>
        struct IsHandledBy<TMessage, THandler, std::void_t<typename TMessage::Handler>> : std::is_same<typename TMessage::Handler, THandler>
        {
        };

        /** @brief 이름표가 @p TKey 인 첫 서술자(`Type`)입니다. */
        template <typename TKey, typename... TMessage>
        struct FindMessage
        {
            static_assert( sizeof( NetMessageKey<TKey> ) == 0, "the message is not in this table" );
        };
        template <typename TMessage>
        struct FoundMessage
        {
            using Type = TMessage;
        };
        template <typename TKey, typename TFirst, typename... TRest>
        struct FindMessage<TKey, TFirst, TRest...> : std::conditional_t<std::is_same_v<TKey, typename TFirst::Key>, FoundMessage<TFirst>, FindMessage<TKey, TRest...>>
        {
        };
    } // namespace internal

    /** @brief 메시지 서술자 @p TMessage 가 선언한 것을 컴파일 시간에 읽습니다(`std::iterator_traits` 꼴 — 술어마다 형식을 두지 않는다). */
    template <typename TMessage>
    struct NetMessageTraits
    {
        /** @brief 본문 형식(`Body`)이 있으면 true 입니다. 없는 서술자는 `NetMessageDelivery` 가 컴파일에서 막는다. */
        static constexpr bool kHasBody = internal::HasBody<TMessage>::value;
        /** @brief 보류를 선언했으면 true 입니다(`NetHeldMessageDesc`). */
        static constexpr bool kIsHeld = internal::IsHeld<TMessage>::value;
        /** @brief 서버 수신 상한입니다(`NetLimitedMessageDesc`). 선언하지 않았으면 0 입니다. */
        static constexpr uint32 kMaxPerPoll = internal::MaxPerPoll<TMessage>::value;

        /** @brief 처리기 @p THandler 가 받을 수 있는 메시지이면 true 입니다(`NetHandledMessageDesc` — 적지 않은 줄은 누구나 받는다). 방향은 보지 않는다. */
        template <typename THandler>
        static constexpr bool isHandledBy()
        {
            return internal::IsHandledBy<TMessage, THandler>::value;
        }
        /** @brief 처리기 @p THandler 가 @p received 로 가는 메시지를 받을 때 이 메시지가 들면 true 입니다. 받는 종류를 정하는 규칙은 이 함수 하나다. */
        template <typename THandler>
        static constexpr bool isReceivedBy( NetMessageDirection received )
        {
            const bool bTravels = received == NetMessageDirection::Both || TMessage::kDirection == NetMessageDirection::Both || TMessage::kDirection == received;
            return isHandledBy<THandler>() && bTravels;
        }
    };

    /**
     * @brief 영역 하나의 메시지 표입니다. 줄 순서는 와이어 버전에 섞이므로 새 줄은 끝에 더하고, 번호와 이름표는 겹치면 안 됩니다.
     * @tparam RangeBase 영역의 첫 값(`NetKitMessageRange::kLockstep` 등)
     * @tparam TMessage 줄 — 서술자(`NetMessageBodyDesc`)와 그것을 감싸는 `NetLimitedMessageDesc` · `NetHeldMessageDesc` · `NetHandledMessageDesc`
     * @code
     *     using Table = NetMessageTable<NetKitMessageRange::kTurnRelay,
     *                                   NetLimitedMessageDesc<NetMessageBodyDesc<struct NetTurnRelayJoinMessage, 0, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, TurnJoinBody>, NetRequestLimit::kCommand>,
     *                                   NetMessageBodyDesc<struct NetTurnRelayJoinedMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, TurnJoinedBody>>;
     * @endcode
     */
    template <uint8 RangeBase, typename... TMessage>
    struct NetMessageTable
    {
        static constexpr uint8 kRangeBase   = RangeBase;
        static constexpr bool  kWorldScoped = false; ///< 종류 뒤에 월드 세대를 싣는 표인가(`NetWorldMessageTable`)

        /** @brief 이름표 @p TKey 줄의 서술자입니다. 표에 없으면 컴파일되지 않는다. */
        template <typename TKey>
        using MessageOf = typename internal::FindMessage<TKey, TMessage...>::Type;

        /** @brief 이름표 @p TKey 메시지의 종류 바이트입니다. */
        template <typename TKey>
        static constexpr uint8 getTypeOf()
        {
            static_assert( hasUniqueRows(), "two messages of a table share a type or a key" );
            return static_cast<uint8>( RangeBase + MessageOf<TKey>::kOffset );
        }

        /** @brief 이름표 @p TKey 메시지들의 종류 마스크입니다(비트 n 이 영역 + n). 모두 이 표의 메시지여야 합니다. */
        template <typename... TKey>
        static constexpr uint16 makeMask()
        {
            return static_cast<uint16>( ( 0u | ... | ( 1u << MessageOf<TKey>::kOffset ) ) );
        }

        /** @brief 처리기 @p THandler 가 @p received 로 가는 메시지를 받을 때의 종류 마스크입니다(`INetMessageHandler::getMessageTypeMask`). `Both` 는 양쪽 역할을 한 처리기가 맡는다는 뜻입니다. */
        template <typename THandler>
        static constexpr uint16 makeReceivedMask( NetMessageDirection received )
        {
            static_assert( hasUniqueRows(), "two messages of a table share a type or a key" );
            static_assert( ( ( NetMessageTraits<TMessage>::template isHandledBy<THandler>() == false || TMessage::kDirection == NetMessageDirection::ToClient || NetMessageTraits<TMessage>::kMaxPerPoll > 0 ) && ... ),
                           "a message the server receives must declare its request limit (NetLimitedMessageDesc)" );
            return static_cast<uint16>( ( 0u | ... | ( NetMessageTraits<TMessage>::template isReceivedBy<THandler>( received ) ? 1u << TMessage::kOffset : 0u ) ) );
        }

        /** @brief 종류 마스크 @p typeMask 안의 메시지가 갈 수 있는 방향입니다(`INetMessageHandler::getMessageDirectionMask`). 라우터가 받는 쪽 역할과 견준다. */
        static constexpr NetMessageDirectionMask makeDirectionMask( uint16 typeMask )
        {
            NetMessageDirectionMask mask{};
            mask._toServerMask = static_cast<uint16>( typeMask & ( 0u | ... | ( TMessage::kDirection != NetMessageDirection::ToClient ? 1u << TMessage::kOffset : 0u ) ) );
            mask._toClientMask = static_cast<uint16>( typeMask & ( 0u | ... | ( TMessage::kDirection != NetMessageDirection::ToServer ? 1u << TMessage::kOffset : 0u ) ) );
            return mask;
        }

        /** @brief 종류 @p type 를 서버가 한 연결에게서 `poll` 한 번에 받는 상한입니다(`INetMessageHandler::getMaxPerPoll`). 표에 없거나 서버로 가지 않으면 0 입니다. */
        static constexpr uint32 getMaxPerPollOf( uint8 type )
        {
            uint32 maxPerPoll = 0;
            ( ( maxPerPoll = type == static_cast<uint8>( RangeBase + TMessage::kOffset ) ? NetMessageTraits<TMessage>::kMaxPerPoll : maxPerPoll ), ... );
            return maxPerPoll;
        }

        /** @brief 번호가 @p type 인 메시지의 `visitor.visit<TMessage>()` 를 부르고 그 값을 돌려줍니다. 표에 없으면 @p notFound 입니다. */
        template <typename TResult, typename TVisitor>
        static TResult dispatch( uint8 type, TVisitor& visitor, TResult notFound )
        {
            TResult                     result = notFound;
            [[maybe_unused]] const bool bHit   = ( ( type == getTypeOf<typename TMessage::Key>() ? ( result = visitor.template visit<TMessage>(), true ) : false ) || ... );
            return result;
        }

        /**
         * @brief 영역과 메시지마다 (번호, 방향, 채널, 본문 판)을 `Hasher` 로 접은 와이어 버전(아래 32 비트)입니다. 게임은 쓰는 표의 값과 자기 값을 `NetWireVersion::combine` 으로 묶는다.
         * @details 본문 판은 실행 중 코덱의 스키마 해시라(`NetMessageBodyDesc::getBodyRevision`) 상수식이 아니다. 라우터가 등록 · 판 알림 때 부른다.
         */
        static uint32 computeWireVersion()
        {
            static_assert( hasUniqueRows(), "two messages of a table share a type or a key" );
            Hasher hasher;
            hasher.add( static_cast<uint32>( RangeBase ) );
            ( hasher.add( static_cast<uint32>( TMessage::kOffset ) )
                  .add( static_cast<uint32>( TMessage::kDirection ) )
                  .add( static_cast<uint32>( TMessage::kChannel ) )
                  .add( TMessage::getBodyRevision() ),
              ... );
            return static_cast<uint32>( hasher.finish() );
        }

    private:
        /** @brief 이름표가 @p TKey 인 줄의 수입니다. */
        template <typename TKey>
        static constexpr uint32 countRows()
        {
            return ( 0u + ... + ( std::is_same_v<TKey, typename TMessage::Key> ? 1u : 0u ) );
        }
        /** @brief 번호와 이름표가 줄마다 다르면 true 입니다. */
        static constexpr bool hasUniqueRows()
        {
            constexpr uint8 arrOffset[] = { TMessage::kOffset... };
            for ( size_t first = 0; first < sizeof...( TMessage ); ++first )
            {
                for ( size_t second = first + 1; second < sizeof...( TMessage ); ++second )
                {
                    if ( arrOffset[first] == arrOffset[second] )
                        return false;
                }
            }
            return ( ( countRows<typename TMessage::Key>() == 1 ) && ... ); // 두 팩을 한 접기에 넣으면 함께 펼쳐진다 — 안쪽을 함수로 뗀다
        }

        static_assert( sizeof...( TMessage ) > 0, "a message table needs at least one message" );
        // 라우터의 판 알림 종류(엔진 영역 0x0F)를 표 메시지가 쓰면 받는 라우터가 그 메시지를 판 알림으로 읽는다(상대 판을 빈 목록으로 덮어 판 맞춤이 꺼진다).
        static_assert( ( ( NetMessageRange::isRouterType( RangeBase + TMessage::kOffset ) == false ) && ... ), "the router owns the table version and world generation types" );
    };

    /**
     * @brief 월드(씬)의 것을 가리키는 메시지의 표입니다 — 오브젝트 번호 · 복제 객체 번호 · 부지처럼 씬이 바뀌면 다른 것을 뜻하는 값을 싣는 표는 이 형식이다.
     * @details 종류 뒤에 보낸 쪽 월드의 세대 한 바이트가 저절로 실리고(`NetMessageWriter`), 라우터가 처리기에 넘기기 전에 가른다. 서버는 같은 월드에 들어온
     *          연결에만 보낸다(`INetPeers::isInWorld`) — 나머지는 들어올 때 처리기가 처음부터 보낸다. 키트마다 세대 칸을 적고 견주면 빠뜨린 메시지가 새로 생긴다(실제로 하우징 · 복제 스냅샷이 빠져 있었다).
     */
    template <uint8 RangeBase, typename... TMessage>
    struct NetWorldMessageTable : NetMessageTable<RangeBase, TMessage...>
    {
        static constexpr bool kWorldScoped = true;

        /** @brief 세대 바이트가 있는 선 형식이라 같은 메시지의 보통 표와 판이 다르다. */
        static uint32 computeWireVersion() { return static_cast<uint32>( Hasher{}.add( NetMessageTable<RangeBase, TMessage...>::computeWireVersion() ).add( uint8{ 1 } ).finish() ); }
    };

    /**
     * @struct NetMessageDelivery
     * @brief 표 메시지 하나를 처리기의 `receive` 오버로드로 넘깁니다. 표 처리기(`NetTableHandler`)와 역할마다 마스크를 고르는 처리기(엔진 세션)가 함께 쓴다.
     * @details 본문을 다 읽은 뒤에만 넘긴다 — 처리기가 넘침 · 범위 검사를 빠뜨릴 자리가 없다.
     *          잘림 · 남는 비트 · 범위 밖 값 · 등록 밖 열거자는 처리기를 부르지 않고 Malformed 다.
     */
    struct NetMessageDelivery
    {
        template <typename TMessage, typename THandler>
        static NetHandleResult deliver( THandler& handler, const NetMessageContext& context, BitReader& body )
        {
            static_assert( NetMessageTraits<TMessage>::kHasBody, "a table message carries a REFLECT body (NetMessageBodyDesc) - hand-written bit bodies are not supported" );
            typename TMessage::Body value{};
            if ( TMessage::readBody( body, value ) == false )
                return NetHandleResult::Malformed;
            return handler.receive( NetMessageKey<typename TMessage::Key>{}, context, static_cast<const typename TMessage::Body&>( value ) );
        }
    };

    /**
     * @class NetWorldMessageHandler
     * @brief 월드 범위 표의 처리기 기반입니다. 상태는 연결이 아니라 월드에 들고 남에 매입니다 — 연결 사건은 볼 수 없습니다.
     * @details 연결이 열린 때 상태를 보내면 아직 씬을 읽는 클라이언트에 닿지 않고, 서버가 씬을 바꾸면 이미 붙어 있던 클라이언트는 아무것도 받지 못한다(둘 다 실제로 있던 결함이다).
     *          서버는 `onPeerEnteredWorld` · `onPeerLeftWorld`, 클라이언트는 `onWorldOpened` 를 쓴다.
     */
    class NetWorldMessageHandler : public INetMessageHandler
    {
    public:
        void onConnectionOpened( int32 /*connectionID*/ ) final {}
        void onConnectionClosed( int32 /*connectionID*/, NetDisconnectReason /*reason*/ ) final
        {
        }
    };

    /**
     * @class NetTableHandler
     * @brief 표 @p TTable 에서 @p kReceived 로 가는 메시지를 받는 처리기의 기반입니다. 영역 · 마스크 · 디스패치를 표가 맡습니다.
     * @details 파생은 받는 메시지마다 `NetHandleResult receive( NetMessageKey<이름표>, const NetMessageContext&, const Body& )` 를 둡니다(public). 빠지면 컴파일되지 않는다.
     *          한 영역을 둘이 나눠 받으면(락스텝 · 롤백) 표의 줄이 받는 처리기를 적는다(`NetHandledMessageDesc`).
     * @tparam kReceived 서버 쪽은 `ToServer`, 클라이언트 쪽은 `ToClient`, 한 처리기가 두 역할을 하면 `Both`. 양방향 메시지는 어느 쪽이나 받는다
     */
    template <typename TDerived, typename TTable, NetMessageDirection kReceived>
    class NetTableHandler : public std::conditional_t<TTable::kWorldScoped, NetWorldMessageHandler, INetMessageHandler>
    {
    public:
        static constexpr uint16 kReceivedMask = TTable::template makeReceivedMask<TDerived>( kReceived );

        uint8                   getMessageRangeBase() const final { return TTable::kRangeBase; }
        uint16                  getMessageTypeMask() const final { return kReceivedMask; }
        NetMessageDirectionMask getMessageDirectionMask() const final { return TTable::makeDirectionMask( kReceivedMask ); }
        uint32                  getMaxPerPoll( uint8 type ) const final { return TTable::getMaxPerPollOf( type ); }
        uint32                  getWireVersion() const final { return TTable::computeWireVersion(); }

        bool   isWorldScoped() const final { return TTable::kWorldScoped; }
        uint32 getHoldLimit( uint8 type ) const final
        {
            HoldVisitor visitor{};
            return TTable::template dispatch<uint32>( type, visitor, 0u );
        }
        uint64 readMessageHoldKey( uint8 type, BitReader body ) const final
        {
            HoldKeyVisitor visitor{ static_cast<const TDerived&>( *this ), body };
            return TTable::template dispatch<uint64>( type, visitor, uint64{ 0 } );
        }

    protected:
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) final
        {
            ReceiveVisitor visitor{ static_cast<TDerived&>( *this ), context, body };
            return TTable::template dispatch<NetHandleResult>( context._type, visitor, NetHandleResult::Handled ); // 마스크가 거른 뒤라 표 밖 종류는 오지 않는다
        }

    private:
        struct HoldVisitor
        {
            template <typename TMessage>
            uint32 visit()
            {
                if constexpr ( NetMessageTraits<TMessage>::kIsHeld )
                    return TMessage::kHoldMilliseconds;
                else
                    return 0u;
            }
        };

        struct HoldKeyVisitor
        {
            const TDerived& _handler;
            BitReader&      _body;

            template <typename TMessage>
            uint64 visit()
            {
                constexpr bool kIsReceived = NetMessageTraits<TMessage>::template isReceivedBy<TDerived>( kReceived );
                if constexpr ( NetMessageTraits<TMessage>::kIsHeld && kIsReceived )
                {
                    typename TMessage::Body value{};
                    // 깨진 본문은 줄에 세우지 않는다 — 열쇠 0 으로 넘어가 곧 `deliver` 가 Malformed 로 센다.
                    return TMessage::readBody( _body, value ) ? _handler.getHoldKey( NetMessageKey<typename TMessage::Key>{}, static_cast<const typename TMessage::Body&>( value ) ) : uint64{ 0 };
                }
                else
                {
                    return 0;
                }
            }
        };

        struct ReceiveVisitor
        {
            TDerived&                _handler;
            const NetMessageContext& _context;
            BitReader&               _body;

            template <typename TMessage>
            NetHandleResult visit()
            {
                if constexpr ( NetMessageTraits<TMessage>::template isReceivedBy<TDerived>( kReceived ) )
                    return NetMessageDelivery::deliver<TMessage>( _handler, _context, _body );
                else
                    return NetHandleResult::Handled; // 받지 않는 메시지이다(마스크 밖이라 오지 않는다)
            }
        };

    private:
        NetTableHandler() = default; // 처리기(`TDerived`)만 만든다 — 남의 처리기를 `TDerived` 자리에 적은 상속은 컴파일되지 않는다
        friend TDerived;
    };
} // namespace sw
