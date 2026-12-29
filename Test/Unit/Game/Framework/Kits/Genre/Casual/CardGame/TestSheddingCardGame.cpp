#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/SheddingCardGame.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Core/Hash/SecureUtil.h"

SW_TEST_FILE_BEGIN( TestSheddingCardGame )
using namespace sw;

namespace
{
    /** @struct SheddingCardGameTestAccess @brief `SheddingCardGame` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SheddingCardGameTestAccess
    {
        static constexpr const utf8* kPlayCard = "playCard";
        static constexpr const utf8* kDrawCard = "drawCard";
        static constexpr const utf8* kCallLastCard = "callLastCard";
        static constexpr const utf8* kIsPlayable = "isPlayable";
        static constexpr const utf8* kGetPlayerCount = "getPlayerCount";

        static bool  playCard( SheddingCardGame& self, int32 player, uint16 cardID, SheddingCardColor chosenColor = SheddingCardColor::Wild, bool bDeclareLastCard = false ) { return test::ReflectedMethod<bool( int32, uint16, SheddingCardColor, bool )>::call( self, kPlayCard, player, cardID, chosenColor, bDeclareLastCard ); }
        static bool  drawCard( SheddingCardGame& self, int32 player ) { return test::ReflectedMethod<bool( int32 )>::call( self, kDrawCard, player ); }
        static bool  callLastCard( SheddingCardGame& self, int32 caller ) { return test::ReflectedMethod<bool( int32 )>::call( self, kCallLastCard, caller ); }
        static bool  isPlayable( const SheddingCardGame& self, const Card& card ) { return test::ReflectedMethod<bool( const Card& )>::call( self, kIsPlayable, card ); }
        static int32 getPlayerCount( const SheddingCardGame& self ) { return test::ReflectedMethod<int32()>::call( self, kGetPlayerCount ); }
    };
} // namespace

// SheddingCardGameTest — 셰딩 카드 게임의 손패 점수: 숫자는 그 수, 스킵 · 리버스 · +2 는 20, 와일드 두 가지는 50 이다(이긴 사람이 남의 손패 점수를 받는다). 키트 Game_CardGame(nogpu).

namespace
{
    struct SheddingCardGameTestUtil
    {
        static sw::Card makeCard( uint16 cardID, sw::SheddingCardColor color, sw::SheddingCardValue value ) { return sw::Card{ cardID, static_cast<uint8>( color ), static_cast<uint8>( value ) }; }
    };
} // namespace

/** @brief [SheddingCardGameTest] 손패 점수는 카드 종류마다 정해진 값을 더한다. 빈 손패는 0 이다. */
SW_TEST_CASE( SheddingCardGameTest, HandPointsFollowTheScoringTable )
{
    sw::CardPile hand;
    SW_EXPECT_EQUAL( 0, sw::SheddingCardGame::computeHandPoints( hand ) );

    hand.push( SheddingCardGameTestUtil::makeCard( 0, sw::SheddingCardColor::Blue, sw::SheddingCardValue::Zero ) );            // 0
    hand.push( SheddingCardGameTestUtil::makeCard( 1, sw::SheddingCardColor::Red, static_cast<sw::SheddingCardValue>( 7 ) ) ); // 7
    hand.push( SheddingCardGameTestUtil::makeCard( 2, sw::SheddingCardColor::Green, sw::SheddingCardValue::Nine ) );           // 9
    SW_EXPECT_EQUAL( 16, sw::SheddingCardGame::computeHandPoints( hand ) );

    hand.push( SheddingCardGameTestUtil::makeCard( 3, sw::SheddingCardColor::Green, sw::SheddingCardValue::Skip ) );     // 20
    hand.push( SheddingCardGameTestUtil::makeCard( 4, sw::SheddingCardColor::Yellow, sw::SheddingCardValue::Reverse ) ); // 20
    hand.push( SheddingCardGameTestUtil::makeCard( 5, sw::SheddingCardColor::Red, sw::SheddingCardValue::DrawTwo ) );    // 20
    SW_EXPECT_EQUAL( 76, sw::SheddingCardGame::computeHandPoints( hand ) );

    hand.push( SheddingCardGameTestUtil::makeCard( 6, sw::SheddingCardColor::Wild, sw::SheddingCardValue::Wild ) );         // 50
    hand.push( SheddingCardGameTestUtil::makeCard( 7, sw::SheddingCardColor::Wild, sw::SheddingCardValue::WildDrawFour ) ); // 50
    SW_EXPECT_EQUAL( 176, sw::SheddingCardGame::computeHandPoints( hand ) );
}

/** @brief [SheddingCardGameTest] 덱 한 벌(108 장)의 점수 합은 숫자 360 + 색 행동 카드 24 장 × 20 + 와일드 8 장 × 50 = 1240 이다 — 덱 구성과 점수표가 함께 맞아야 나온다. */
SW_TEST_CASE( SheddingCardGameTest, WholeDeckScoresTheKnownTotal )
{
    sw::CardPile deck;
    sw::SheddingCardGame::makeDeck( deck );
    SW_REQUIRE_EQUAL( 108, deck.getCount() );
    SW_EXPECT_EQUAL( 1240, sw::SheddingCardGame::computeHandPoints( deck ) );
}

/** @brief [SheddingCardGameTest] 결정성: 차례인 사람이 걸음 번호로 고른 낼 패를 내거나 뽑고, 선언 누락을 잡으며 다시 섞기까지 가면 두 판의 상태 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다. */
SW_TEST_CASE( SheddingCardGameTest, GameDeterminism )
{
    sw::SheddingCardRules settings;
    settings._bStackDrawTwo  = SW_TRUE;
    settings._bStackDrawFour = SW_TRUE;
    const auto setup         = [&settings]( sw::SheddingCardGame& game )
    { return game.initialize( settings, 7u ); };
    const auto step = []( sw::SheddingCardGame& game, int32 stepIndex )
    {
        if ( game.getWinner() >= 0 )
            return;
        const int32 player = game.getCurrentPlayer();
        if ( stepIndex % 10 == 9 )
            (void)SheddingCardGameTestAccess::callLastCard( game, ( player + 1 ) % SheddingCardGameTestAccess::getPlayerCount( game ) );
        const sw::CardPile& hand  = game.getHand( player );
        const int32         count = hand.getCount();
        for ( int32 offset = 0; offset < count; ++offset )
        {
            const sw::Card& card = hand.getAt( ( stepIndex + offset ) % count );
            if ( SheddingCardGameTestAccess::isPlayable( game, card ) )
            {
                (void)SheddingCardGameTestAccess::playCard( game, player, card._id, static_cast<sw::SheddingCardColor>( stepIndex % 4 ), stepIndex % 3 != 0 );
                return;
            }
        }
        (void)SheddingCardGameTestAccess::drawCard( game, player );
    };
    SW_EXPECT_TRUE( sw::StateBytesTestUtil::isDeterministic<sw::SheddingCardGame>( setup, step, 240 ) );
}

/** @brief [SheddingCardGameTest] 결함: 비밀 섞기 판의 세이브를 키 없는 판이 읽어 약한 난수 섞기로 이어 갔다. 키 없는 판은 거절하고, 같은 키로 연 판은 읽는다. */
SW_TEST_CASE( SheddingCardGameTest, SecretGameReadsOnlyIntoAKeyedGame )
{
    const sw::SheddingCardRules settings;
    const sw::SipHashKey        key{ 11, 12 };
    sw::SheddingCardGame        secret;
    SW_REQUIRE_TRUE( secret.initializeSecret( settings, key, 3 ) );
    sw::Archive written;
    secret.writeState( written );

    sw::SheddingCardGame plain;
    SW_REQUIRE_TRUE( plain.initialize( settings, 7u ) );
    sw::Archive plainReading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( plain.readState( plainReading ) );

    sw::SheddingCardGame keyed;
    SW_REQUIRE_TRUE( keyed.initializeSecret( settings, key, 4 ) );
    sw::Archive keyedReading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( keyed.readState( keyedReading ) );
}

SW_TEST_FILE_END()
