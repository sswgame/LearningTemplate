#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechHangar.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMechHangar )

using namespace sw;

namespace
{
    /** @brief vanguard(50) → bulwark(150, vanguard 필요) 트리와 그 위의 격납고입니다. */
    struct MechHangarTest
    {
        SkillTreeDef _tree{};
        MechHangar   _hangar{};

        MechHangarTest()
        {
            SkillDef vanguard;
            vanguard._id   = hashed_string( "vanguard" );
            vanguard._cost = 50;
            SkillDef bulwark;
            bulwark._id   = hashed_string( "bulwark" );
            bulwark._cost = 150;
            bulwark._listRequirement.push_back( SkillRequirement{ hashed_string( "vanguard" ), 1 } );
            _tree._listSkill = { vanguard, bulwark };
            _hangar.initialize( &_tree );
        }
    };
} // namespace

SW_TEST_CASE_F( MechHangarTest, DevelopNeedsPointsAndParent )
{
    SW_EXPECT_TRUE( _hangar.isOwned( hashed_string( "trooper" ) ) ); // 트리 밖 기체는 처음부터
    SW_EXPECT_FALSE( _hangar.isOwned( hashed_string( "vanguard" ) ) );
    SW_EXPECT_TRUE( _hangar.develop( hashed_string( "vanguard" ) ) == SkillResult::NotEnoughPoints );
    _hangar.earn( 200 );
    SW_EXPECT_TRUE( _hangar.develop( hashed_string( "bulwark" ) ) == SkillResult::RequirementMissing );
    SW_EXPECT_TRUE( _hangar.develop( hashed_string( "vanguard" ) ) == SkillResult::Ok );
    SW_EXPECT_TRUE( _hangar.isOwned( hashed_string( "vanguard" ) ) );
    SW_EXPECT_EQUAL( 150, _hangar.getPoints() );
    SW_EXPECT_TRUE( _hangar.developNext() == hashed_string( "bulwark" ) );
    SW_EXPECT_EQUAL( 0, _hangar.getPoints() );
    SW_EXPECT_FALSE( _hangar.developNext().has_value() );
}

SW_TEST_CASE_F( MechHangarTest, TextRestoresOwnership )
{
    _hangar.earn( 80 );
    SW_EXPECT_TRUE( _hangar.develop( hashed_string( "vanguard" ) ) == SkillResult::Ok );
    MechHangar restored;
    restored.initialize( &_tree );
    SW_EXPECT_TRUE( restored.fromText( _hangar.toText() ) );
    SW_EXPECT_TRUE( restored.isOwned( hashed_string( "vanguard" ) ) );
    SW_EXPECT_FALSE( restored.isOwned( hashed_string( "bulwark" ) ) );
    SW_EXPECT_EQUAL( 30, restored.getPoints() );
}

SW_TEST_CASE_F( MechHangarTest, BadTextIsRefusedAndKeepsState )
{
    _hangar.earn( 10 );
    SW_EXPECT_FALSE( _hangar.fromText( "vanguard\n" ) );               // 포인트 줄이 없다
    SW_EXPECT_FALSE( _hangar.fromText( "points=abc\n" ) );             // 수가 아니다
    SW_EXPECT_FALSE( _hangar.fromText( "points=0\nbulwark\n" ) );      // 부모 없이 가진 기체
    SW_EXPECT_FALSE( _hangar.fromText( "points=0\nunknown_mech\n" ) ); // 트리에 없는 기체
    SW_EXPECT_EQUAL( 10, _hangar.getPoints() );
}

SW_TEST_CASE_F( MechHangarTest, LiveryIsSavedPerMech )
{
    SW_EXPECT_TRUE( _hangar.getLivery( hashed_string( "trooper" ) ).empty() );
    _hangar.setLivery( hashed_string( "trooper" ), hashed_string( "crimson" ) );
    _hangar.setLivery( hashed_string( "duelist" ), hashed_string( "azure" ) );
    _hangar.setLivery( hashed_string( "trooper" ), hashed_string( "desert" ) );
    MechHangar restored;
    restored.initialize( &_tree );
    SW_EXPECT_TRUE( restored.fromText( _hangar.toText() ) );
    SW_EXPECT_TRUE( restored.getLivery( hashed_string( "trooper" ) ) == hashed_string( "desert" ) );
    SW_EXPECT_TRUE( restored.getLivery( hashed_string( "duelist" ) ) == hashed_string( "azure" ) );
    // 도색 없는 옛 저장은 그대로 읽히고, 빈 기체 · 도색 이름은 거절한다
    SW_EXPECT_TRUE( restored.fromText( "points=5\n" ) );
    SW_EXPECT_TRUE( restored.getLivery( hashed_string( "trooper" ) ).empty() );
    SW_EXPECT_FALSE( restored.fromText( "points=0\nlivery.=crimson\n" ) );
    SW_EXPECT_FALSE( restored.fromText( "points=0\nlivery.trooper=\n" ) );
    SW_EXPECT_EQUAL( 5, restored.getPoints() );
}

SW_TEST_FILE_END()
