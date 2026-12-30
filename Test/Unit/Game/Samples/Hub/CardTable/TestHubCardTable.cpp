// HubCardTableTest — 카드 탁자의 차례 규칙: 남의 차례 · 손에 없는 패 · 깨진 바이트는 거절하고, 받은 행동 뒤의 차례는 판이 정하며, 같은 방의 행동을 다시 돌리면 같은 판이다.
//                    셰딩 카드 게임 · 맞고 · 포커가 한 중계에 방 번호 구간으로 갈린다. 자리의 모습에는 자기 손패와 상대 장수만 있고,
//                    두 월드를 이은 판은 탁자를 레지스트리로 찾아(개발 명령 hub.cards 의 길) 둔다(nogpu).
#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Matgo/MatgoGame.h"
#include "Game/Samples/Hub/CardTable/HubCardHUDViewModel.h"
#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHubCardTable )

using namespace sw;

namespace
{
    /** @struct HubCardTableComponentTestAccess @brief `HubCardTableComponent` 의 비공개 값을 테스트에 엽니다. */
    struct HubCardTableComponentTestAccess
    {
        static constexpr const utf8* kClientField = "_client";
        static constexpr const utf8* kRoleField = "_role";

        static int32 getActionCount( const HubCardTableComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<TurnRelayClient>( self, kClientField ).getActions().size() ); }
        static int32 getSeat( const HubCardTableComponent& self )
        { return test::ReflectedFieldRead::readReference<NetSessionRole>( self, kRoleField ) == NetSessionRole::Client ? test::ReflectedFieldRead::readReference<TurnRelayClient>( self, kClientField ).getSeat() : constant::InvalidIndex::kInt32; }
        static int32 getStartedValue( const HubCardTableComponent& self )
        { return test::ReflectedFieldRead::readReference<NetSessionRole>( self, kRoleField ) == NetSessionRole::Client && test::ReflectedFieldRead::readReference<TurnRelayClient>( self, kClientField ).isStarted() ? 1 : 0; }
    };

    /** @struct HubCardTurnPolicyTestAccess @brief `HubCardTurnPolicy` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubCardTurnPolicyTestAccess
    {
        static constexpr const utf8* kGetTypeOfRoom = "getTypeOfRoom";

        static constexpr HubCardGameType getTypeOfRoom( uint32 roomID ) { return test::ReflectedMethod<HubCardGameType( uint32 )>::callStatic<HubCardTurnPolicy>( kGetTypeOfRoom, roomID ); }
    };
} // namespace

using test::FakeNetPeers;

namespace
{
    struct HubCardTableTestUtil
    {
        /** @brief 탁자 둘이 거절당한 수의 합입니다. getter 가 없어 반사 칸으로 읽는다 — 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 치명 오류로 멈춘다). */
        static int32 sumRejected( const HubCardTableComponent* pFirst, const HubCardTableComponent* pSecond )
        {
            return test::ReflectedFieldRead::read<int32>( *pFirst, "_rejectedCount" ) + test::ReflectedFieldRead::read<int32>( *pSecond, "_rejectedCount" );
        }

        static vector<uint8> encode( const CardAction& action )
        {
            vector<uint8> buffer;
            CardAction::encodeAction( action, buffer );
            return buffer;
        }

        static vector<uint8> makeDraw()
        {
            CardAction action;
            action._type = static_cast<uint8>( SheddingCardActionType::Draw );
            return encode( action );
        }

        static vector<uint8> makeAction( uint8 type, int32 amount = 0 )
        {
            CardAction action;
            action._type   = type;
            action._amount = amount;
            return encode( action );
        }

        /** @brief 종류 @p type 의 방 하나를 만듭니다(중계는 방의 차례 칸을 처음 0 으로 연다). */
        static TurnRoom makeRoom( HubCardGameType type )
        {
            TurnRoom room;
            room._roomID = HubCardTurnPolicy::getFirstRoomID( type ) + 1;
            room._listSeat.resize( HubCardTurnPolicy::kSeatCount );
            return room;
        }

        /** @brief 정책이 허락한 행동을 중계 서버처럼 목록에 넣고 적용합니다. */
        static void commit( const HubCardTurnPolicy& policy, TurnRoom& room, int32 seat, const vector<uint8>& buffer )
        {
            SW_REQUIRE_TRUE( policy.isActionAllowed( room, seat, buffer ) );
            room._listAction.push_back( TurnAction{ buffer, seat } );
            policy.applyAction( room, seat, buffer );
        }

        /** @brief 자리 @p seat 의 모습을 서버가 보내는 바이트로 쓰고 읽습니다. */
        static HubCardSeatView readView( const HubCardTurnPolicy& policy, const TurnRoom& room, int32 seat )
        {
            vector<uint8>   bytes;
            HubCardSeatView view;
            SW_EXPECT_TRUE( policy.writeSeatView( room, seat, bytes ) );
            SW_EXPECT_TRUE( HubCardTurnPolicy::readSeatView( bytes, view ) );
            return view;
        }

        static bool containsCardID( const vector<uint16>& listCardID, uint16 cardID )
        {
            for ( const uint16 listed : listCardID )
            {
                if ( listed == cardID )
                    return true;
            }
            return false;
        }
    };
    using Util = HubCardTableTestUtil;

    /** @brief 카드 탁자 하나가 있는 월드입니다. */
    struct HubCardTestWorld
    {
        FakeNetPeers           _peers;
        NetMessageRouter       _router;
        GameObjectManager      _manager;
        HubCardTableComponent* _pTable;

        explicit HubCardTestWorld( NetPeerRole role )
            : _peers{ role }
            , _router{}
            , _manager{}
            , _pTable{ nullptr }
        {
            SceneNetContext link;
            link._pPeers          = &_peers;
            link._pRouter         = &_router;
            link._role            = role;
            link._bTicketRequired = SW_TRUE;
            SW_REQUIRE_TRUE( _manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
            _pTable = _manager.createGameObject( hashed_string( "CardTable" ) )->addComponent<HubCardTableComponent>();
            _manager.beginPlay();
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
        }

        void receive( int32 connectionID, const vector<uint8>& bytes )
        {
            SW_REQUIRE_FALSE( bytes.empty() );
            if ( NetMessageRange::isRouterType( bytes[0] ) )
                return; // 월드 시계 · 판 알림은 라우터가 `poll` 에서 스스로 읽는다 — 처리기의 것이 아니다
            NetMessageContext context;
            context._connectionID = connectionID;
            SW_EXPECT_TRUE( _router.dispatch( _peers.isServer() ? NetPeerRole::Server : NetPeerRole::Client, context, bytes.data(), static_cast<int32>( bytes.size() ) ) == NetHandleResult::Handled );
        }

        ~HubCardTestWorld()
        {
            _manager.endPlay();
            _manager.getSubsystem<SceneNetContextSubsystem>().unlink();
        }
    };

    /** @brief 서버 월드 하나와 클라이언트 월드 둘을 이은 판입니다. 클라이언트마다 탁자를 레지스트리로 찾는다(개발 명령 `hub.cards` 의 길). */
    struct HubCardTwoClientFixture
    {
        HubCardTestWorld       _server;
        HubCardTestWorld       _arrClient[2];
        HubCardTableComponent* _arrTable[2];

        HubCardTwoClientFixture()
            : _server{ NetPeerRole::Server }
            , _arrClient{ HubCardTestWorld( NetPeerRole::Client ), HubCardTestWorld( NetPeerRole::Client ) }
            , _arrTable{ nullptr, nullptr }
        {
            for ( int32 index = 0; index < 2; ++index )
            {
                _server._peers.connect( index, 1000u + static_cast<uint64>( index ) ); // 티켓을 받는 링크라 연결마다 계정이 있다 — 계정 없는 주체는 방을 만들지 못한다(`ITurnGame::canCreateRoom`)
                _arrClient[index]._peers.connect( 0 );
            }
            for ( int32 index = 0; index < 2; ++index )
            {
                _arrTable[index] = HubCardTableComponent::findClientTable( _arrClient[index]._manager );
                SW_REQUIRE_NOT_NULL( _arrTable[index] );
                SW_EXPECT_TRUE( _arrTable[index] == _arrClient[index]._pTable );
            }
        }

        void poll()
        {
            for ( int32 round = 0; round < 4; ++round )
            {
                for ( int32 index = 0; index < 2; ++index )
                {
                    const vector<FakeNetPeers::Sent> listSent = _arrClient[index]._peers.takeSent();
                    for ( const FakeNetPeers::Sent& sent : listSent )
                    {
                        _server.receive( index, sent._bytes );
                    }
                }
                _server._manager.update( GameSeconds{ 1.0f / 60.0f } );
                const vector<FakeNetPeers::Sent> outList = _server._peers.takeSent();
                for ( const FakeNetPeers::Sent& sent : outList )
                {
                    _arrClient[sent._connectionID].receive( 0, sent._bytes );
                }
                for ( HubCardTestWorld& client : _arrClient )
                {
                    client._manager.update( GameSeconds{ 1.0f / 60.0f } );
                }
            }
        }

        /** @brief 두 자리가 차례로 @p type 의 탁자에 앉습니다. */
        void seatBoth( HubCardGameType type )
        {
            for ( HubCardTableComponent* pTable : _arrTable )
            {
                SW_REQUIRE_TRUE( pTable->requestSeat( type ) );
                poll();
            }
        }

        /** @brief 지금 내 차례인 탁자입니다. */
        HubCardTableComponent& getMover() const { return _arrTable[0]->getMyTurnValue() != 0 ? *_arrTable[0] : *_arrTable[1]; }
    };
} // namespace

/** @brief [HubCardTableTest] 방 번호 구간이 게임 종류를 정하고, 구간 밖 방은 만들 수 없다 */
SW_TEST_CASE( HubCardTableTest, RoomRangesPickTheGameType )
{
    using Policy = HubCardTurnPolicy;
    SW_EXPECT_TRUE( HubCardTurnPolicyTestAccess::getTypeOfRoom( Policy::getFirstRoomID( HubCardGameType::Shedding ) ) == HubCardGameType::Shedding );
    SW_EXPECT_TRUE( HubCardTurnPolicyTestAccess::getTypeOfRoom( Policy::getLastRoomID( HubCardGameType::Shedding ) ) == HubCardGameType::Shedding );
    SW_EXPECT_TRUE( HubCardTurnPolicyTestAccess::getTypeOfRoom( Policy::getFirstRoomID( HubCardGameType::Matgo ) ) == HubCardGameType::Matgo );
    SW_EXPECT_TRUE( HubCardTurnPolicyTestAccess::getTypeOfRoom( Policy::getLastRoomID( HubCardGameType::Matgo ) ) == HubCardGameType::Matgo );
    SW_EXPECT_TRUE( HubCardTurnPolicyTestAccess::getTypeOfRoom( Policy::getFirstRoomID( HubCardGameType::Poker ) ) == HubCardGameType::Poker );
    SW_EXPECT_EQUAL( Policy::kMaxRoomID, Policy::getLastRoomID( HubCardGameType::Poker ) );

    const Policy policy;
    SW_EXPECT_TRUE( policy.canCreateRoom( Policy::kFirstRoomID, 1000 ) );
    SW_EXPECT_TRUE( policy.canCreateRoom( Policy::kMaxRoomID, 1000 ) );
    SW_EXPECT_FALSE( policy.canCreateRoom( Policy::kFirstRoomID - 1, 1000 ) );
    SW_EXPECT_FALSE( policy.canCreateRoom( Policy::kMaxRoomID + 1, 1000 ) );
    SW_EXPECT_FALSE( policy.canCreateRoom( Policy::kFirstRoomID, 0 ) ); // 계정 없는 주체는 방을 만들지 못한다
}

/** @brief [HubCardTableTest] 차례가 아닌 자리 · 손에 없는 패 · 깨진 바이트는 거절한다 */
SW_TEST_CASE( HubCardTableTest, ForgedActionsAreRefused )
{
    const HubCardTurnPolicy policy;
    TurnRoom                room = Util::makeRoom( HubCardGameType::Shedding );
    SheddingCardGame        game;
    SW_REQUIRE_TRUE( policy.replay( room, game ) );
    const int32 first = game.getCurrentPlayer();
    const int32 other = 1 - first;

    SW_EXPECT_FALSE( policy.isActionAllowed( room, other, Util::makeDraw() ) ); // 남의 차례
    SW_EXPECT_FALSE( policy.isActionAllowed( room, first, vector<uint8>{ 1, 2, 3 } ) );
    SW_EXPECT_FALSE( policy.isActionAllowed( room, first, vector<uint8>{} ) );
    CardAction stolen;
    stolen._type   = static_cast<uint8>( SheddingCardActionType::Play );
    stolen._cardID = game.getHand( other ).getAt( 0 )._id; // 남의 손패
    SW_EXPECT_FALSE( policy.isActionAllowed( room, first, Util::encode( stolen ) ) );
}

/** @brief [HubCardTableTest] 맞고와 포커도 0 번 자리가 먼저이고(중계가 방의 차례 칸을 0 으로 연다), 남의 차례 · 남의 손패 · 규칙 밖 행동 · 깨진 바이트는 거절한다 */
SW_TEST_CASE( HubCardTableTest, MatgoAndPokerRefuseForgedActions )
{
    const HubCardTurnPolicy policy;

    TurnRoom  matgoRoom = Util::makeRoom( HubCardGameType::Matgo );
    MatgoGame matgo;
    SW_REQUIRE_TRUE( policy.replay( matgoRoom, matgo ) );
    SW_EXPECT_EQUAL( 0, matgo.getCurrentPlayer() );
    CardAction ownCard;
    ownCard._type   = static_cast<uint8>( MatgoActionType::Play );
    ownCard._cardID = matgo.getPlayer( 0 )._hand.getAt( 0 )._id;
    CardAction stolenCard = ownCard;
    stolenCard._cardID    = matgo.getPlayer( 1 )._hand.getAt( 0 )._id;
    SW_EXPECT_FALSE( policy.isActionAllowed( matgoRoom, 1, Util::encode( ownCard ) ) ); // 남의 차례
    SW_EXPECT_FALSE( policy.isActionAllowed( matgoRoom, 0, Util::encode( stolenCard ) ) );
    SW_EXPECT_FALSE( policy.isActionAllowed( matgoRoom, 0, Util::makeAction( static_cast<uint8>( MatgoActionType::Go ) ) ) ); // 낼 차례에 고
    SW_EXPECT_FALSE( policy.isActionAllowed( matgoRoom, 0, vector<uint8>{ 1, 2, 3 } ) );
    SW_EXPECT_TRUE( policy.isActionAllowed( matgoRoom, 0, Util::encode( ownCard ) ) );

    TurnRoom   pokerRoom = Util::makeRoom( HubCardGameType::Poker );
    PokerTable poker;
    SW_REQUIRE_TRUE( policy.replay( pokerRoom, poker ) );
    SW_EXPECT_EQUAL( 0, poker.getCurrentSeat() );
    const uint8 check = static_cast<uint8>( PokerActionType::Check );
    const uint8 call  = static_cast<uint8>( PokerActionType::Call );
    const uint8 raise = static_cast<uint8>( PokerActionType::Raise );
    SW_EXPECT_FALSE( policy.isActionAllowed( pokerRoom, 1, Util::makeAction( call ) ) ); // 남의 차례
    SW_EXPECT_FALSE( policy.isActionAllowed( pokerRoom, 0, Util::makeAction( check ) ) ); // 맞춰야 할 칩이 있다
    SW_EXPECT_FALSE( policy.isActionAllowed( pokerRoom, 0, Util::makeAction( raise, 1 ) ) ); // 최소 레이즈 미달
    SW_EXPECT_FALSE( policy.isActionAllowed( pokerRoom, 0, Util::makeAction( 9 ) ) );
    SW_EXPECT_TRUE( policy.isActionAllowed( pokerRoom, 0, Util::makeAction( call ) ) );
}

/** @brief [HubCardTableTest] 받은 행동 뒤의 차례는 판이 정하고, 행동을 다시 돌린 두 판은 같다 */
SW_TEST_CASE( HubCardTableTest, ReplayFollowsTheAppliedActions )
{
    const HubCardTurnPolicy policy;
    TurnRoom                room = Util::makeRoom( HubCardGameType::Shedding );
    SheddingCardGame        game;
    SW_REQUIRE_TRUE( policy.replay( room, game ) );
    int32 seat = game.getCurrentPlayer();
    for ( int32 turn = 0; turn < 6; ++turn )
    {
        Util::commit( policy, room, seat, Util::makeDraw() );
        seat = room._currentSeat;
    }
    SheddingCardGame left;
    SheddingCardGame right;
    SW_REQUIRE_TRUE( policy.replay( room, left ) );
    SW_REQUIRE_TRUE( policy.replay( room, right ) );
    SW_EXPECT_EQUAL( left.getCurrentPlayer(), room._currentSeat );
    SW_EXPECT_EQUAL( left.getHand( 0 ).getCount(), right.getHand( 0 ).getCount() );
    SW_EXPECT_TRUE( left.getTopCard() == right.getTopCard() );
    SW_EXPECT_EQUAL( 20, left.getHand( 0 ).getCount() + left.getHand( 1 ).getCount() ); // 일곱 장씩 + 뽑은 여섯 장
}

/** @brief [HubCardTableTest] 자리의 모습은 자기 손패 · 낼 수 있는 패 · 상대 장수뿐이고, 상대의 패 번호는 들어 있지 않다. 비밀 키가 다르면 다른 판이다 */
SW_TEST_CASE( HubCardTableTest, SeatViewHidesTheOtherHand )
{
    HubCardTurnPolicy policy;
    policy.setShuffleKey( SipHashKey{ 1, 2 } );
    TurnRoom         room = Util::makeRoom( HubCardGameType::Shedding );
    SheddingCardGame game;
    SW_REQUIRE_TRUE( policy.replay( room, game ) );
    for ( int32 seat = 0; seat < HubCardTurnPolicy::kSeatCount; ++seat )
    {
        vector<uint8>   bytes;
        HubCardSeatView view;
        SW_REQUIRE_TRUE( policy.writeSeatView( room, seat, bytes ) );
        SW_REQUIRE_TRUE( HubCardTurnPolicy::readSeatView( bytes, view ) );
        SW_REQUIRE_EQUAL( size_t( 7 ), view._listHandCardID.size() );
        for ( const uint16 cardID : view._listHandCardID )
        {
            SW_EXPECT_TRUE( game.getHand( seat ).findIndexByID( cardID ).has_value() );
            SW_EXPECT_FALSE( game.getHand( 1 - seat ).findIndexByID( cardID ).has_value() );
        }
        for ( const uint16 cardID : view._listPlayableCardID )
        {
            SW_EXPECT_TRUE( game.getHand( seat ).findIndexByID( cardID ).has_value() );
        }
        SW_EXPECT_EQUAL( 7, view._opponentCardCount );
        SW_EXPECT_EQUAL( game.getTopCard()._id, view._topCardID );
        SW_EXPECT_TRUE( seat == game.getCurrentPlayer() || view._listPlayableCardID.empty() );
        bytes.pop_back();
        SW_EXPECT_FALSE( HubCardTurnPolicy::readSeatView( bytes, view ) );
    }
    HubCardTurnPolicy otherPolicy;
    otherPolicy.setShuffleKey( SipHashKey{ 3, 4 } );
    SheddingCardGame otherGame;
    SW_REQUIRE_TRUE( otherPolicy.replay( room, otherGame ) );
    SW_EXPECT_FALSE( game.getHand( 0 ).getCards() == otherGame.getHand( 0 ).getCards() ); // 방만으로는 판을 알 수 없다

    room._generation = 1;
    SheddingCardGame nextGame;
    SW_REQUIRE_TRUE( policy.replay( room, nextGame ) );
    SW_EXPECT_FALSE( game.getHand( 0 ).getCards() == nextGame.getHand( 0 ).getCards() ); // 같은 방을 다시 쓴 다음 판은 다른 판이다
}

/** @brief [HubCardTableTest] 맞고의 모습: 내 손패 열 장 · 바닥 · 낼 수 있는 패, 상대는 장수뿐이다. 낼 차례에는 모든 손패가 낼 수 있다 */
SW_TEST_CASE( HubCardTableTest, MatgoSeatViewHidesTheOtherHand )
{
    HubCardTurnPolicy policy;
    policy.setShuffleKey( SipHashKey{ 5, 6 } );
    TurnRoom  room = Util::makeRoom( HubCardGameType::Matgo );
    MatgoGame game;
    SW_REQUIRE_TRUE( policy.replay( room, game ) );
    for ( int32 seat = 0; seat < HubCardTurnPolicy::kSeatCount; ++seat )
    {
        const HubCardSeatView view = Util::readView( policy, room, seat );
        SW_EXPECT_TRUE( view._gameType == HubCardGameType::Matgo );
        SW_REQUIRE_EQUAL( size_t( 10 ), view._listHandCardID.size() );
        SW_EXPECT_EQUAL( size_t( 8 ), view._listTableCardID.size() );
        SW_EXPECT_EQUAL( 10, view._opponentCardCount );
        for ( const uint16 cardID : view._listHandCardID )
        {
            SW_EXPECT_TRUE( game.getPlayer( seat )._hand.findIndexByID( cardID ).has_value() );
            SW_EXPECT_FALSE( Util::containsCardID( view._listTableCardID, cardID ) );
        }
        for ( const Card& card : game.getPlayer( 1 - seat )._hand.getCards() )
        {
            SW_EXPECT_FALSE( Util::containsCardID( view._listHandCardID, card._id ) );
            SW_EXPECT_FALSE( Util::containsCardID( view._listPlayableCardID, card._id ) );
            SW_EXPECT_FALSE( Util::containsCardID( view._listTableCardID, card._id ) );
        }
        SW_EXPECT_EQUAL( seat == 0 ? size_t( 10 ) : size_t( 0 ), view._listPlayableCardID.size() );
        SW_EXPECT_EQUAL( -1, view._winner );
    }
}

/** @brief [HubCardTableTest] 포커의 모습: 내 홀 카드 둘 · 보드 · 칩 · 팟 · 낼 수 있는 행동. 상대의 홀 카드 번호는 들어 있지 않고, 폴드하면 판이 끝나 이긴 자리가 칩을 가져간다 */
SW_TEST_CASE( HubCardTableTest, PokerSeatViewHidesTheHoleCardsAndAFoldEndsTheRoom )
{
    HubCardTurnPolicy policy;
    policy.setShuffleKey( SipHashKey{ 7, 8 } );
    TurnRoom   room = Util::makeRoom( HubCardGameType::Poker );
    PokerTable poker;
    SW_REQUIRE_TRUE( policy.replay( room, poker ) );
    for ( int32 seat = 0; seat < HubCardTurnPolicy::kSeatCount; ++seat )
    {
        const HubCardSeatView view = Util::readView( policy, room, seat );
        SW_EXPECT_TRUE( view._gameType == HubCardGameType::Poker );
        SW_REQUIRE_EQUAL( size_t( 2 ), view._listHandCardID.size() );
        for ( const Card& hole : poker.getSeat( 1 - seat )._arrHole )
        {
            SW_EXPECT_FALSE( Util::containsCardID( view._listHandCardID, hole._id ) );
        }
        SW_EXPECT_EQUAL( 2, view._opponentCardCount );
        SW_EXPECT_EQUAL( 3, view._pot ); // 블라인드 1 과 2
        SW_EXPECT_EQUAL( 197, view._myValue + view._opponentValue );
        SW_EXPECT_TRUE( seat == 0 ? view.hasChoice( static_cast<uint8>( PokerActionType::Call ) ) : view._choiceMask == 0 );
    }
    const HubCardSeatView smallBlindView = Util::readView( policy, room, 0 );
    SW_EXPECT_FALSE( smallBlindView.hasChoice( static_cast<uint8>( PokerActionType::Check ) ) ); // 맞춰야 할 칩이 있다
    SW_EXPECT_TRUE( smallBlindView.hasChoice( static_cast<uint8>( PokerActionType::Fold ) ) );
    SW_EXPECT_TRUE( smallBlindView.hasChoice( static_cast<uint8>( PokerActionType::Raise ) ) );

    SW_EXPECT_FALSE( policy.isRoomFinished( room ) );
    Util::commit( policy, room, 0, Util::makeAction( static_cast<uint8>( PokerActionType::Fold ) ) );
    SW_EXPECT_TRUE( policy.isRoomFinished( room ) );
    SW_EXPECT_FALSE( policy.isActionAllowed( room, 1, Util::makeAction( static_cast<uint8>( PokerActionType::Check ) ) ) ); // 끝난 판에는 행동하지 못한다
    const HubCardSeatView winnerView = Util::readView( policy, room, 1 );
    const HubCardSeatView loserView  = Util::readView( policy, room, 0 );
    SW_EXPECT_EQUAL( 1, winnerView._winner );
    SW_EXPECT_EQUAL( 1, loserView._winner );
    SW_EXPECT_EQUAL( 101, winnerView._myValue ); // 팟 3 을 가져가 자기 몫 2 를 돌려받고 상대의 1 을 번다
    SW_EXPECT_EQUAL( 99, loserView._myValue );
    SW_EXPECT_EQUAL( 0, winnerView._choiceMask );
}

/** @brief [HubCardTableTest] 받은 모습으로 고르는 행동: 맞고는 낼 수 있는 첫 패(고 · 스톱 차례면 고, 다른 길은 스톱), 포커는 체크(못 하면 콜, 다른 길은 폴드) */
SW_TEST_CASE( HubCardTableTest, ChosenActionFollowsTheOfferedChoices )
{
    const uint8 go    = static_cast<uint8>( MatgoActionType::Go );
    const uint8 stop  = static_cast<uint8>( MatgoActionType::Stop );
    const uint8 check = static_cast<uint8>( PokerActionType::Check );
    const uint8 call  = static_cast<uint8>( PokerActionType::Call );

    HubCardSeatView matgoView;
    matgoView._gameType           = HubCardGameType::Matgo;
    matgoView._listHandCardID     = { uint16{ 3 }, uint16{ 4 } };
    matgoView._listPlayableCardID = { uint16{ 4 } };
    SW_EXPECT_EQUAL( uint16{ 4 }, HubCardTurnPolicy::chooseAction( matgoView, false )._cardID );
    matgoView._listPlayableCardID.clear();
    SW_EXPECT_EQUAL( uint16{ 3 }, HubCardTurnPolicy::chooseAction( matgoView, false )._cardID ); // 내 차례가 아니다 — 서버가 거절할 행동이라도 보낸다
    matgoView._choiceMask = static_cast<uint8>( ( 1u << go ) | ( 1u << stop ) );
    SW_EXPECT_EQUAL( go, HubCardTurnPolicy::chooseAction( matgoView, false )._type );
    SW_EXPECT_EQUAL( stop, HubCardTurnPolicy::chooseAction( matgoView, true )._type );

    HubCardSeatView pokerView;
    pokerView._gameType   = HubCardGameType::Poker;
    pokerView._choiceMask = static_cast<uint8>( 1u << call );
    SW_EXPECT_EQUAL( call, HubCardTurnPolicy::chooseAction( pokerView, false )._type );
    pokerView._choiceMask = static_cast<uint8>( ( 1u << check ) | ( 1u << call ) );
    SW_EXPECT_EQUAL( check, HubCardTurnPolicy::chooseAction( pokerView, false )._type );
    SW_EXPECT_EQUAL( static_cast<uint8>( PokerActionType::Fold ), HubCardTurnPolicy::chooseAction( pokerView, true )._type );
}

/** @brief [HubCardTableTest] 두 클라이언트가 탁자를 레지스트리에서 찾아 앉고(hub.cards 의 길), 서버가 나눈 패로 번갈아 둔다 — 서버가 보낸 모습만으로 낼 패를 고르고 거절이 없다 */
SW_TEST_CASE( HubCardTableTest, TwoClientsPlayOnViewsDealtByTheServer )
{
    HubCardTwoClientFixture fixture;
    fixture.seatBoth( HubCardGameType::Shedding );
    HubCardTableComponent* const* const arrTable = fixture._arrTable;
    SW_EXPECT_TRUE( HubCardTableComponent::findClientTable( fixture._server._manager ) == nullptr ); // 서버의 탁자는 앉는 자리가 아니다
    for ( int32 index = 0; index < 2; ++index )
    {
        SW_EXPECT_EQUAL( 1, HubCardTableComponentTestAccess::getStartedValue( *arrTable[index] ) );
        SW_EXPECT_EQUAL( 7, static_cast<int32>( arrTable[index]->getView()._listHandCardID.size() ) );
        SW_EXPECT_EQUAL( 7, arrTable[index]->getView()._opponentCardCount );
    }
    SW_EXPECT_EQUAL( 1, arrTable[0]->getMyTurnValue() + arrTable[1]->getMyTurnValue() );

    SW_EXPECT_FALSE( arrTable[0]->requestSeat( HubCardGameType::Shedding ) ); // 두는 판이 있으면 다른 탁자에 앉지 않는다

    for ( int32 turn = 0; turn < 12; ++turn )
    {
        HubCardTableComponent& mover = fixture.getMover();
        if ( mover.getView()._winner >= 0 )
            break;
        SW_REQUIRE_TRUE( mover.requestPlay( turn % 3 == 0 ) );
        fixture.poll();
        SW_EXPECT_EQUAL( turn + 1, HubCardTableComponentTestAccess::getActionCount( *arrTable[0] ) );
        SW_EXPECT_EQUAL( static_cast<int32>( arrTable[0]->getView()._listHandCardID.size() ), arrTable[1]->getView()._opponentCardCount );
        SW_EXPECT_EQUAL( static_cast<int32>( arrTable[1]->getView()._listHandCardID.size() ), arrTable[0]->getView()._opponentCardCount );
    }
    SW_EXPECT_EQUAL( 0, HubCardTableTestUtil::sumRejected( arrTable[0], arrTable[1] ) );

    SW_REQUIRE_TRUE( arrTable[0]->requestLeave() );
    SW_EXPECT_FALSE( arrTable[0]->requestLeave() );
    fixture.poll();
    SW_EXPECT_EQUAL( -1, HubCardTableComponentTestAccess::getSeat( *arrTable[0] ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( arrTable[0]->getView()._listHandCardID.size() ) );
    SW_EXPECT_EQUAL( 0, HubCardTableComponentTestAccess::getStartedValue( *arrTable[0] ) );
    SW_REQUIRE_TRUE( arrTable[0]->requestSeat( HubCardGameType::Shedding ) ); // 첫 탁자는 차 있으니 다음 탁자에 앉는다
    fixture.poll();
    SW_EXPECT_EQUAL( 0, HubCardTableComponentTestAccess::getSeat( *arrTable[0] ) );
    SW_EXPECT_EQUAL( 0, HubCardTableComponentTestAccess::getStartedValue( *arrTable[0] ) );
}

/** @brief [HubCardTableTest] 같은 중계로 맞고를 둔다 — 열 장씩 받고 바닥이 보이며 서버가 낼 수 있는 패를 골라 보내 거절이 없다 */
SW_TEST_CASE( HubCardTableTest, TwoClientsPlayMatgoOnTheSameRelay )
{
    HubCardTwoClientFixture fixture;
    fixture.seatBoth( HubCardGameType::Matgo );
    for ( HubCardTableComponent* pTable : fixture._arrTable )
    {
        SW_EXPECT_EQUAL( 1, HubCardTableComponentTestAccess::getStartedValue( *pTable ) );
        SW_EXPECT_EQUAL( 10, static_cast<int32>( pTable->getView()._listHandCardID.size() ) );
        SW_EXPECT_EQUAL( 10, pTable->getView()._opponentCardCount );
        SW_EXPECT_TRUE( pTable->getView()._gameType == HubCardGameType::Matgo );
        SW_EXPECT_EQUAL( size_t( 8 ), pTable->getView()._listTableCardID.size() );
    }
    SW_EXPECT_EQUAL( 1, fixture._arrTable[0]->getMyTurnValue() + fixture._arrTable[1]->getMyTurnValue() );

    constexpr int32 kTurnCount = 6;
    for ( int32 turn = 0; turn < kTurnCount; ++turn )
    {
        SW_REQUIRE_TRUE( fixture.getMover().requestPlay( false ) ); // 낼 수 있는 첫 패(고 · 스톱 차례면 고)
        fixture.poll();
        SW_EXPECT_EQUAL( turn + 1, HubCardTableComponentTestAccess::getActionCount( *fixture._arrTable[0] ) );
    }
    SW_EXPECT_EQUAL( 0, HubCardTableTestUtil::sumRejected( fixture._arrTable[0], fixture._arrTable[1] ) );
    SW_EXPECT_EQUAL( static_cast<int32>( fixture._arrTable[0]->getView()._listHandCardID.size() ), fixture._arrTable[1]->getView()._opponentCardCount );
    SW_EXPECT_EQUAL( static_cast<int32>( fixture._arrTable[1]->getView()._listHandCardID.size() ), fixture._arrTable[0]->getView()._opponentCardCount );
}

/** @brief [HubCardTableTest] 같은 중계로 포커를 둔다 — 콜과 체크로 플랍까지 가고, 폴드하면 판이 끝나 두 자리에 이긴 자리가 보인다 */
SW_TEST_CASE( HubCardTableTest, TwoClientsPlayPokerOnTheSameRelay )
{
    HubCardTwoClientFixture fixture;
    fixture.seatBoth( HubCardGameType::Poker );
    for ( HubCardTableComponent* pTable : fixture._arrTable )
    {
        SW_EXPECT_EQUAL( 1, HubCardTableComponentTestAccess::getStartedValue( *pTable ) );
        SW_EXPECT_EQUAL( 2, static_cast<int32>( pTable->getView()._listHandCardID.size() ) );
        SW_EXPECT_EQUAL( 2, pTable->getView()._opponentCardCount );
        SW_EXPECT_TRUE( pTable->getView()._gameType == HubCardGameType::Poker );
        SW_EXPECT_EQUAL( 3, pTable->getView()._pot );
    }
    for ( int32 turn = 0; turn < 2; ++turn )
    {
        SW_REQUIRE_TRUE( fixture.getMover().requestPlay( false ) ); // 스몰 블라인드의 콜, 빅 블라인드의 체크
        fixture.poll();
    }
    for ( HubCardTableComponent* pTable : fixture._arrTable )
    {
        SW_EXPECT_EQUAL( size_t( 3 ), pTable->getView()._listTableCardID.size() ); // 프리플롭이 끝나 플랍이 깔렸다
        SW_EXPECT_EQUAL( 4, pTable->getView()._pot );
    }

    HubCardTableComponent& folder = fixture.getMover();
    SW_REQUIRE_TRUE( folder.requestPlay( true ) ); // 다른 길은 폴드
    fixture.poll();
    SW_EXPECT_EQUAL( 0, HubCardTableTestUtil::sumRejected( fixture._arrTable[0], fixture._arrTable[1] ) );
    for ( HubCardTableComponent* pTable : fixture._arrTable )
    {
        SW_EXPECT_TRUE( pTable->getView()._winner >= 0 );
        SW_EXPECT_EQUAL( 0, pTable->getMyTurnValue() );
        SW_EXPECT_EQUAL( HubCardTableComponentTestAccess::getSeat( *pTable ) == pTable->getView()._winner ? 102 : 98, pTable->getView()._myValue );
    }
    SW_EXPECT_TRUE( HubCardTableComponentTestAccess::getSeat( folder ) != folder.getView()._winner );
}

/** @brief [HubCardHUDTest] 카드 글은 문자열 표의 키 · 메시지다 — 색 있는 카드는 메시지, 와일드는 값의 키이고, 손은 카드 글을 이은 메시지다 */
SW_TEST_CASE( HubCardHUDTest, CardsAreShownAsStringTableText )
{
    CardPile deck;
    SheddingCardGame::makeDeck( deck );
    HubCardSeatView view;
    uint16          wildID = 0;
    for ( uint16 cardID = 0; cardID < SheddingCardGame::kDeckCardCount; ++cardID )
    {
        if ( deck.getAt( cardID )._rank == static_cast<uint8>( SheddingCardValue::WildDrawFour ) )
            wildID = cardID;
    }
    view._topCardID      = wildID;
    view._listHandCardID = { uint16{ 0 }, wildID };
    HubCardHUDViewModel viewModel;
    viewModel.setTable( true, view, true );
    SW_EXPECT_EQUAL( string( "HubCard.WildDrawFour" ), viewModel.getTableCards() );
    SW_EXPECT_TRUE( LocalizedMessage::isMessage( viewModel.getHand() ) );
    SW_EXPECT_TRUE( viewModel.getHand().find( "HubCard.Card" ) != string::npos );
    SW_EXPECT_TRUE( viewModel.getHand().find( "HubCard.WildDrawFour" ) != string::npos );
}

/** @brief [HubCardHUDTest] 맞고와 포커의 카드 · 점수 · 칩은 기호 글이다(맞고는 월 + 종류, 포커는 숫자 + 무늬) */
SW_TEST_CASE( HubCardHUDTest, MatgoAndPokerCardsAreShownAsSymbols )
{
    HubCardSeatView matgoView;
    matgoView._gameType        = HubCardGameType::Matgo;
    matgoView._listHandCardID  = { uint16{ 0 }, uint16{ 47 } }; // 1 월 광, 12 월 피
    matgoView._listTableCardID = { uint16{ 4 } };               // 2 월 열끗
    matgoView._myValue         = 3;
    matgoView._opponentValue   = 1;
    HubCardHUDViewModel matgoModel;
    matgoModel.setTable( true, matgoView, false );
    SW_EXPECT_TRUE( matgoModel.getHand().find( "1G" ) != string::npos );
    SW_EXPECT_TRUE( matgoModel.getHand().find( "12P" ) != string::npos );
    SW_EXPECT_EQUAL( string( "2Y" ), matgoModel.getTableCards() );
    SW_EXPECT_EQUAL( string( "3 : 1" ), matgoModel.getStatus() );

    HubCardSeatView pokerView;
    pokerView._gameType        = HubCardGameType::Poker;
    pokerView._listHandCardID  = { uint16{ 0 }, uint16{ 51 } }; // 클럽 에이스, 스페이드 킹
    pokerView._listTableCardID = { uint16{ 22 } };              // 다이아몬드 10
    pokerView._myValue         = 98;
    pokerView._opponentValue   = 100;
    pokerView._pot             = 4;
    HubCardHUDViewModel pokerModel;
    pokerModel.setTable( true, pokerView, true );
    SW_EXPECT_TRUE( pokerModel.getHand().find( "Ac" ) != string::npos );
    SW_EXPECT_TRUE( pokerModel.getHand().find( "Ks" ) != string::npos );
    SW_EXPECT_EQUAL( string( "10d" ), pokerModel.getTableCards() );
    SW_EXPECT_EQUAL( string( "98 : 100 / 4" ), pokerModel.getStatus() );
}

SW_TEST_FILE_END()
