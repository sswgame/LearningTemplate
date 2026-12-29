#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLaneBattleNetSession )
using namespace sw;

namespace
{
    /** @struct LaneBattleNetTraitsTestAccess @brief `LaneBattleNetTraits` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LaneBattleNetTraitsTestAccess
    {
        static constexpr const utf8* kFindSeatChampion = "findSeatChampion";

        static int32 findSeatChampion( int32 order, int32 teamSize ) { return test::ReflectedMethod<int32( int32, int32 )>::callStatic<LaneBattleNetTraits>( kFindSeatChampion, order, teamSize ); }
    };
} // namespace

/** @brief 챔피언 둘 · 아이템 하나의 카탈로그를 읽습니다(코덱은 id 를 목록 번호로 싣는다). */
bool loadNetCatalog( sw::LaneBattleCatalog& outCatalog )
{
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" firstWave=\"1\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/><Champion id=\"b\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
        "<Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/><Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Item id=\"blade\" cost=\"300\" attack=\"10\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\" health=\"500\"/><Unit id=\"nexus\" health=\"500\"/><Unit id=\"ward\" health=\"1\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"30\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"30\" y=\"56\"/>"
        "<Place id=\"m0\" type=\"LanePoint\" lane=\"mid\" x=\"30\" y=\"8\"/><Place id=\"m1\" type=\"LanePoint\" lane=\"mid\" x=\"30\" y=\"52\"/>"
        "<Place id=\"t0\" type=\"Turret\" team=\"0\" x=\"30\" y=\"18\"/><Place id=\"t1\" type=\"Turret\" team=\"1\" x=\"30\" y=\"42\"/>"
        "<Place id=\"n0\" type=\"Nexus\" team=\"0\" x=\"30\" y=\"10\"/><Place id=\"n1\" type=\"Nexus\" team=\"1\" x=\"30\" y=\"50\"/>"
        "</LaneBattleCatalog>";
    return outCatalog.loadFromDetachedText( text );
}

/** @brief [LaneBattleNetTest] 명령 본문은 id 까지 그대로 되돌아오고, 모르는 종류 · 잘린 본문은 거절한다 */
SW_TEST_CASE( LaneBattleNetTest, CommandBodyRoundTripAndRejects )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadNetCatalog( catalog ) );

    sw::LaneCommand buy;
    buy._type     = sw::LaneCommandType::Buy;
    buy._champion = 1;
    buy._value    = -1;
    buy._point    = sw::float2{ 12.5f, 40.0f };
    buy._id       = "blade";
    buy._step     = 77;
    using Traits                    = sw::LaneBattleNetTraits;
    using Message                   = sw::LaneBattleNetSession::Message;
    const sw::LaneCommandBody body = Traits::makeBody( catalog, buy );
    sw::test::NetBodyTestUtil::expectStrict<Message::Table::MessageOf<sw::CommandLogNetCommandMessage>>( body );

    sw::LaneCommand read;
    SW_EXPECT_TRUE( Traits::tryFromBody( catalog, body, read ) );
    SW_EXPECT_TRUE( read._type == sw::LaneCommandType::Buy && read._id == buy._id );
    SW_EXPECT_EQUAL( -1, read._value );
    SW_EXPECT_EQUAL( 77u, read._step );
    SW_EXPECT_NEAR( 12.5f, read._point._x, 0.001f );

    sw::BitWriter unknown;
    unknown.writeBits( static_cast<uint32>( sw::LaneCommandType::Count ), 4 );
    for ( int32 word = 0; word < 8; ++word )
    {
        unknown.writeUint32( 0 );
    }
    sw::test::NetBodyTestUtil::expectReadRefused<Message::Table::MessageOf<sw::CommandLogNetCommandMessage>>( unknown );

    // 목록 밖 아이템 번호 · id 를 쓰지 않는 명령(Move)에 실린 번호
    sw::LaneCommandBody beyond = body;
    beyond._idCode             = 2;
    SW_EXPECT_FALSE( Traits::tryFromBody( catalog, beyond, read ) );
    sw::LaneCommandBody stray;
    stray._idCode = 1;
    SW_EXPECT_FALSE( Traits::tryFromBody( catalog, stray, read ) );
}

/** @brief [LaneBattleNetTest] 원격 자리는 호스트(0)를 뺀 모두이고, 온 차례대로 두 팀을 번갈아 채운다 */
SW_TEST_CASE( LaneBattleNetTest, SeatsAlternateTeams )
{
    SW_EXPECT_EQUAL( 2, LaneBattleNetTraitsTestAccess::findSeatChampion( 0, 2 ) );
    SW_EXPECT_EQUAL( 1, LaneBattleNetTraitsTestAccess::findSeatChampion( 1, 2 ) );
    SW_EXPECT_EQUAL( 3, LaneBattleNetTraitsTestAccess::findSeatChampion( 2, 2 ) );
    SW_EXPECT_EQUAL( sw::kNoLaneIndex, LaneBattleNetTraitsTestAccess::findSeatChampion( 3, 2 ) );
    SW_EXPECT_EQUAL( 1, LaneBattleNetTraitsTestAccess::findSeatChampion( 0, 1 ) );
    SW_EXPECT_EQUAL( sw::kNoLaneIndex, LaneBattleNetTraitsTestAccess::findSeatChampion( -1, 2 ) );
}

SW_TEST_FILE_END()
