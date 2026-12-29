#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechHangar.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMechHangar )

using namespace sw;

namespace
{
    /** @struct MechHangarTestAccess @brief `MechHangar` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MechHangarTestAccess
    {
        static constexpr const utf8* kUnlockMech = "unlockMech";

        static SkillResult unlockMech( MechHangar& self, const hashed_string& mechID ) { return test::ReflectedMethod<SkillResult( const hashed_string& )>::call( self, kUnlockMech, mechID ); }
    };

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
    SW_EXPECT_TRUE( MechHangarTestAccess::unlockMech( _hangar, hashed_string( "vanguard" ) ) == SkillResult::NotEnoughPoints );
    _hangar.earn( 200 );
    SW_EXPECT_TRUE( MechHangarTestAccess::unlockMech( _hangar, hashed_string( "bulwark" ) ) == SkillResult::RequirementMissing );
    SW_EXPECT_TRUE( MechHangarTestAccess::unlockMech( _hangar, hashed_string( "vanguard" ) ) == SkillResult::Ok );
    SW_EXPECT_TRUE( _hangar.isOwned( hashed_string( "vanguard" ) ) );
    SW_EXPECT_EQUAL( 150, _hangar.getPoints() );
    SW_EXPECT_TRUE( _hangar.unlockNextMech() == hashed_string( "bulwark" ) );
    SW_EXPECT_EQUAL( 0, _hangar.getPoints() );
    SW_EXPECT_FALSE( _hangar.unlockNextMech().has_value() );
}

SW_TEST_CASE_F( MechHangarTest, SavedBytesRestoreOwnership )
{
    _hangar.earn( 80 );
    SW_EXPECT_TRUE( MechHangarTestAccess::unlockMech( _hangar, hashed_string( "vanguard" ) ) == SkillResult::Ok );
    Archive written;
    _hangar.writeState( written );
    MechHangar restored;
    restored.initialize( &_tree );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.isOwned( hashed_string( "vanguard" ) ) );
    SW_EXPECT_FALSE( restored.isOwned( hashed_string( "bulwark" ) ) ); // 읽은 뒤에도 트리를 본다
    SW_EXPECT_EQUAL( 30, restored.getPoints() );
}

SW_TEST_CASE_F( MechHangarTest, BadBytesAreRefusedAndKeepState )
{
    // 부모 없이 가진 기체, 트리에 없는 기체, 음수 점수를 형식 그대로 꾸민다.
    const auto isAccepted = [this]( const utf8* pMechID, int32 points, const utf8* pLiveryID )
    {
        Archive written;
        {
            StateIO io( written );
            io.header( MechHangar::kStateFormat );
            vector<hashed_string> listMechID{ hashed_string( pMechID ) };
            io.value( points );
            io.list( listMechID, []( StateIO& element, hashed_string& mechID )
            { element.value( mechID ); } );
            vector<MechLiveryChoice> listLivery{
                MechLiveryChoice{ hashed_string( pMechID ), hashed_string( pLiveryID ) }
            };
            io.list( listLivery, []( StateIO& element, MechLiveryChoice& choice )
            {
                element.value( choice._mechID );
                element.value( choice._liveryID );
            } );
        }
        Archive reading( written.getData(), written.getSize() );
        return _hangar.readState( reading );
    };
    _hangar.earn( 10 );
    SW_EXPECT_FALSE( isAccepted( "bulwark", 0, "azure" ) );
    SW_EXPECT_FALSE( isAccepted( "unknown_mech", 0, "azure" ) );
    SW_EXPECT_FALSE( isAccepted( "vanguard", -1, "azure" ) );
    SW_EXPECT_FALSE( isAccepted( "vanguard", 5, "" ) ); // 이름 없는 도색
    const uint8 empty = 0;
    Archive     truncated( &empty, 0 );
    SW_EXPECT_FALSE( _hangar.readState( truncated ) );
    SW_EXPECT_EQUAL( 10, _hangar.getPoints() );
    SW_EXPECT_TRUE( isAccepted( "vanguard", 5, "azure" ) ); // 꾸민 바이트가 형식과 맞다
}

SW_TEST_CASE_F( MechHangarTest, LiveryIsSavedPerMech )
{
    SW_EXPECT_TRUE( _hangar.getLivery( hashed_string( "trooper" ) ).empty() );
    _hangar.setLivery( hashed_string( "trooper" ), hashed_string( "crimson" ) );
    _hangar.setLivery( hashed_string( "duelist" ), hashed_string( "azure" ) );
    _hangar.setLivery( hashed_string( "trooper" ), hashed_string( "desert" ) );
    Archive written;
    _hangar.writeState( written );
    MechHangar restored;
    restored.initialize( &_tree );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getLivery( hashed_string( "trooper" ) ) == hashed_string( "desert" ) );
    SW_EXPECT_TRUE( restored.getLivery( hashed_string( "duelist" ) ) == hashed_string( "azure" ) );
}

SW_TEST_FILE_END()
