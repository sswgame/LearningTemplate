#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalCatalog.h"
#include "Game/Samples/Hub/MatchNet/AreaSurvivalNetSession.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAreaSurvivalNetSession )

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
    craft._kind     = sw::SurvivalCommandKind::Craft;
    craft._survivor = 1;
    craft._value    = -1;
    craft._point    = sw::float2{ 12.5f, 40.0f };
    craft._id       = "ration";
    craft._step     = 77;
    sw::BitWriter writer;
    sw::AreaSurvivalNetSession::writeCommand( writer, catalog, craft );

    sw::BitReader       reader( writer.getBytes().data(), writer.getByteCount() );
    sw::SurvivalCommand read;
    SW_EXPECT_TRUE( sw::AreaSurvivalNetSession::readCommand( reader, catalog, read ) );
    SW_EXPECT_TRUE( read._kind == sw::SurvivalCommandKind::Craft && read._id == craft._id );
    SW_EXPECT_EQUAL( 1, read._survivor );
    SW_EXPECT_EQUAL( -1, read._value );
    SW_EXPECT_EQUAL( 77u, read._step );
    SW_EXPECT_NEAR( 12.5f, read._point._x, 0.001f );

    sw::BitReader truncated( writer.getBytes().data(), writer.getByteCount() - 4 );
    SW_EXPECT_FALSE( sw::AreaSurvivalNetSession::readCommand( truncated, catalog, read ) );

    sw::BitWriter unknown;
    unknown.writeBits( 15, 4 );
    for ( int32 word = 0; word < 8; ++word )
    {
        unknown.writeUint32( 0 );
    }
    sw::BitReader unknownReader( unknown.getBytes().data(), unknown.getByteCount() );
    SW_EXPECT_FALSE( sw::AreaSurvivalNetSession::readCommand( unknownReader, catalog, read ) );

    // id 가 없어야 하는 명령(Move)에 장비 번호가 실린 본문
    sw::BitWriter stray;
    stray.writeBits( static_cast<uint32>( sw::SurvivalCommandKind::Move ), 4 );
    stray.writeUint32( 1 );
    stray.writeUint32( 0 );
    stray.writeFloat( 1.0f );
    stray.writeFloat( 1.0f );
    stray.writeUint32( 1 );
    stray.writeUint32( 0 );
    sw::BitReader strayReader( stray.getBytes().data(), stray.getByteCount() );
    SW_EXPECT_FALSE( sw::AreaSurvivalNetSession::readCommand( strayReader, catalog, read ) );
}

/** @brief [AreaSurvivalNetTest] 원격 자리는 호스트(0)를 뺀 모두이고, 다른 팀부터 돌아가며 채워 호스트의 동료가 뒤에 온다 */
SW_TEST_CASE( AreaSurvivalNetTest, SeatsSpreadOverTeams )
{
    SW_EXPECT_EQUAL( 2, sw::AreaSurvivalNetTraits::findSeatSurvivor( 0, 4, 2 ) );
    SW_EXPECT_EQUAL( 4, sw::AreaSurvivalNetTraits::findSeatSurvivor( 1, 4, 2 ) );
    SW_EXPECT_EQUAL( 1, sw::AreaSurvivalNetTraits::findSeatSurvivor( 3, 4, 2 ) );
    SW_EXPECT_EQUAL( 7, sw::AreaSurvivalNetTraits::findSeatSurvivor( 6, 4, 2 ) );
    SW_EXPECT_EQUAL( sw::constant::invalid_index::kInt32, sw::AreaSurvivalNetTraits::findSeatSurvivor( 7, 4, 2 ) );
    SW_EXPECT_EQUAL( sw::constant::invalid_index::kInt32, sw::AreaSurvivalNetTraits::findSeatSurvivor( -1, 4, 2 ) );
}

SW_TEST_FILE_END()
