#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickTestUtil.h"

SW_TEST_FILE_BEGIN( TestCollectStars )

using namespace sw;

// 구름 계단 코스의 별 회로와 같은 배선이다: 별마다 래치, 둘이면 관, 셋이면 왕관.
SW_TEST_CASE( CollectStarsTest, StarsStayCollectedAndUnlockInSteps )
{
    GimmickNodeRegistry registry;
    GimmickNodeRegistry::registerBuiltinTypes( registry );
    GimmickDef def;
    for ( const utf8* pName : { "s1", "s2", "s3" } )
    {
        (void)def.addNode( hashed_string( pName ), hashed_string( "Signal" ) );
    }
    for ( const utf8* pName : { "got1", "got2", "got3" } )
    {
        (void)def.addNode( hashed_string( pName ), hashed_string( "Latch" ) );
    }
    (void)def.addNode( hashed_string( "gate" ), hashed_string( "And" ) );
    (void)def.addNode( hashed_string( "all" ), hashed_string( "And" ) );
    for ( const utf8* pWire : { "s1.OnActivate>got1.Set", "s2.OnActivate>got2.Set", "s3.OnActivate>got3.Set", "got1.Out>gate.A", "got2.Out>gate.B",
                                "got1.Out>all.A", "got2.Out>all.B", "got3.Out>all.C" } )
    {
        const string_view wire( pWire );
        const size_t      split = wire.find( '>' );
        SW_REQUIRE_TRUE( def.addWire( wire.substr( 0, split ), wire.substr( split + 1 ) ) );
    }

    Gimmick           circuit;
    ValidationContext issues;
    SW_REQUIRE_TRUE( circuit.populate( def, registry, issues ) );
    const int32 gate = circuit.findNode( hashed_string( "gate" ) ).value();
    const int32 all  = circuit.findNode( hashed_string( "all" ) ).value();

    const auto collect = [&]( const utf8* pName )
    {
        const int32 star = circuit.findNode( hashed_string( pName ) ).value();
        circuit.setTriggerValue( star, 1.0f );
        circuit.step();
        circuit.setTriggerValue( star, 0.0f ); // 별에서 멀어져도 모은 것은 남는다
        circuit.step();
    };

    collect( "s1" );
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( circuit, gate, hashed_string( "Out" ) ) );
    collect( "s2" );
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( circuit, gate, hashed_string( "Out" ) ) );
    SW_EXPECT_FALSE( test::GimmickTestUtil::isOutputOn( circuit, all, hashed_string( "Out" ) ) );
    collect( "s3" );
    SW_EXPECT_TRUE( test::GimmickTestUtil::isOutputOn( circuit, all, hashed_string( "Out" ) ) );
}

SW_TEST_FILE_END()
