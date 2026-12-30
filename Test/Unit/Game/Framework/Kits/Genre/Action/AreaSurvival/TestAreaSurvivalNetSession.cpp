#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalCatalog.h"
#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalNetSession.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAreaSurvivalNetSession )
using namespace sw;

namespace
{
    /** @struct AreaSurvivalNetTraitsTestAccess @brief `AreaSurvivalNetTraits` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AreaSurvivalNetTraitsTestAccess
    {
        static constexpr const utf8* kFindSeatSurvivor = "findSeatSurvivor";

        static int32 findSeatSurvivor( int32 order, int32 teamCount, int32 teamSize ) { return test::ReflectedMethod<int32( int32, int32, int32 )>::callStatic<AreaSurvivalNetTraits>( kFindSeatSurvivor, order, teamCount, teamSize ); }
    };
} // namespace

/** @brief 팀 둘 · 장비 둘의 카탈로그를 읽습니다(코덱은 장비 id 를 목록 번호로 싣는다). */
bool loadNetCatalog( sw::AreaSurvivalCatalog& outCatalog )
{
    const sw::string_view text =
        "<AreaSurvivalCatalog teamCount=\"2\" teamSize=\"1\">"
        "<Area id=\"a\" x=\"10\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_scrap\"/><Area id=\"b\" x=\"60\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_wood\"/>"
        "<Wild id=\"hound\" area=\"b\" lootTable=\"crate\"/>"
        "<Gear id=\"salvage_blade\" slot=\"Weapon\" weapon=\"Blade\" attack=\"18\"/><Gear id=\"ration\" slot=\"Food\" heal=\"30\"/>"
        "</AreaSurvivalCatalog>";
    return outCatalog.loadFromDetachedText( text );
}

/** @brief [AreaSurvivalNetTest] 명령 본문은 장비 id 까지 그대로 되돌아오고, 모르는 종류 · 잘린 본문 · id 가 있을 수 없는 명령의 id 는 거절한다 */
SW_TEST_CASE( AreaSurvivalNetTest, CommandBodyRoundTripAndRejects )
{
    sw::AreaSurvivalCatalog catalog;
    SW_EXPECT_TRUE( loadNetCatalog( catalog ) );

    sw::SurvivalCommand craft;
    craft._type     = sw::SurvivalCommandType::Craft;
    craft._survivor = 1;
    craft._value    = -1;
    craft._point    = sw::float2{ 12.5f, 40.0f };
    craft._id       = "ration";
    craft._step     = 77;
    using Traits                        = sw::AreaSurvivalNetTraits;
    using CommandMessage                = sw::test::NetBodyTestUtil::MessageOf<sw::SurvivalCommandBody>;
    const sw::SurvivalCommandBody body = Traits::makeBody( catalog, craft );
    sw::test::NetBodyTestUtil::expectStrict<CommandMessage>( body );

    sw::SurvivalCommand read;
    SW_EXPECT_TRUE( Traits::tryFromBody( catalog, body, read ) );
    SW_EXPECT_TRUE( read._type == sw::SurvivalCommandType::Craft && read._id == craft._id );
    SW_EXPECT_EQUAL( 1, read._survivor );
    SW_EXPECT_EQUAL( -1, read._value );
    SW_EXPECT_EQUAL( 77u, read._step );
    SW_EXPECT_NEAR( 12.5f, read._point._x, 0.001f );

    // 모르는 종류(목록의 끝 다음 값)
    sw::BitWriter unknown;
    unknown.writeBits( static_cast<uint32>( sw::SurvivalCommandType::Count ), 4 );
    for ( int32 word = 0; word < 8; ++word )
    {
        unknown.writeUint32( 0 );
    }
    sw::test::NetBodyTestUtil::expectReadRefused<CommandMessage>( unknown );

    // 목록 밖 장비 번호 · 번호가 빠진 장비 명령 · id 가 없어야 하는 명령(Move)에 실린 장비 번호
    sw::SurvivalCommandBody beyond = body;
    beyond._gearCode               = 3;
    SW_EXPECT_FALSE( Traits::tryFromBody( catalog, beyond, read ) );
    beyond._gearCode = 0;
    SW_EXPECT_FALSE( Traits::tryFromBody( catalog, beyond, read ) );
    sw::SurvivalCommandBody stray;
    stray._gearCode = 1;
    SW_EXPECT_FALSE( Traits::tryFromBody( catalog, stray, read ) );
}

/** @brief [AreaSurvivalNetTest] 세션은 제 명령 형식의 바이트만 명령으로 읽는다 — 해시가 다른 형식 · 판에 없는 장비 번호 · 상태를 보내는 판의 줄 · 상한을 넘는 걸음은 거절한다 */
SW_TEST_CASE( AreaSurvivalNetTest, SessionReadsOnlyItsOwnCommandFormat )
{
    AreaSurvivalCatalog catalog;
    SW_REQUIRE_TRUE( loadNetCatalog( catalog ) );
    const RecipeCatalog recipes;
    LootCatalog         loot;
    SW_REQUIRE_TRUE( loot.loadFromDetachedText( "<LootCatalog><Table id=\"crate\" rolls=\"1\"><Entry item=\"salvage_scrap\" weight=\"1\"/></Table></LootCatalog>" ) );
    AreaSurvivalMatch match;
    SW_REQUIRE_TRUE( match.initialize( catalog, recipes, loot, 3 ) );
    AreaSurvivalNetSession session;
    SW_REQUIRE_TRUE( session.open( match ) ); // 넷 세션이 없으니 혼자 하는 판이다. 받기는 그대로 부른다
    const NetMessageContext context;
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchJoinMessage>{}, context, MatchJoinBody{} ) == NetHandleResult::Handled );

    SurvivalCommandBody command;
    const auto          receive = [&]() { return session.receive( NetMessageKey<MatchCommandMessage>{}, context, MatchInputBody{ test::NetBodyTestUtil::packPayload( command ) } ); };
    SW_EXPECT_TRUE( receive() == NetHandleResult::Handled );
    command._gearCode = 99;
    SW_EXPECT_TRUE( receive() == NetHandleResult::Malformed );
    SW_EXPECT_LOG( "MatchNet.SchemaMismatch" );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchCommandMessage>{}, context, MatchInputBody{ test::NetBodyTestUtil::packPayload( MatchStepBody{ 1u } ) } ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchStateMessage>{}, context, MatchStateBody{} ) == NetHandleResult::Malformed );
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MatchStepMessage>{}, context, MatchStepBody{ AreaSurvivalNetSession::kMaxStep + 1u } ) == NetHandleResult::Malformed );
}

/** @brief [AreaSurvivalNetTest] 원격 자리는 호스트(0)를 뺀 모두이고, 다른 팀부터 돌아가며 채워 호스트의 동료가 뒤에 온다 */
SW_TEST_CASE( AreaSurvivalNetTest, SeatsSpreadOverTeams )
{
    SW_EXPECT_EQUAL( 2, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( 0, 4, 2 ) );
    SW_EXPECT_EQUAL( 4, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( 1, 4, 2 ) );
    SW_EXPECT_EQUAL( 1, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( 3, 4, 2 ) );
    SW_EXPECT_EQUAL( 7, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( 6, 4, 2 ) );
    SW_EXPECT_EQUAL( sw::constant::InvalidIndex::kInt32, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( 7, 4, 2 ) );
    SW_EXPECT_EQUAL( sw::constant::InvalidIndex::kInt32, AreaSurvivalNetTraitsTestAccess::findSeatSurvivor( -1, 4, 2 ) );
}

SW_TEST_FILE_END()
