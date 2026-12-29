// RaisingScreenTest — 육성 화면의 줄과 누름(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Progression/RaisingScreenComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRaisingScreen )

using namespace sw;

namespace
{
    /** @struct RaisingScreenComponentTestAccess @brief `RaisingScreenComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RaisingScreenComponentTestAccess
    {
        static constexpr const utf8* kPopulateRows = "populateRows";

        static void populateRows( RaisingScreenComponent& self, vector<PanelRow>& outListRow ) { test::ReflectedMethod<void( vector<PanelRow>& )>::call( self, kPopulateRows, outListRow ); }
    };
} // namespace

/** @brief [RaisingScreenTest] 활동 줄을 누르면 대상이 칸을 쓰고, 칸이 없으면 활동 줄이 꺼진다 */
SW_TEST_CASE( RaisingScreenTest, RowsSpendSlotsOfTheSubject )
{
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 문서 에셋 없이 줄과 누름만 본다
    GameObjectManager       manager;
    RaisingComponent* const pSubject = manager.createGameObject( hashed_string( "Pupil" ) )->addComponent<RaisingComponent>();
    RaisingActivityDef      lift;
    lift._id = hashed_string( "lift" );
    lift._listGain.push_back( RaisingGain{ hashed_string( "str" ), 5 } );
    test::ReflectedFieldRead::edit<vector<RaisingActivityDef>>( *pSubject, "_listActivity" ) = vector<RaisingActivityDef>{ lift };
    test::ReflectedFieldRead::write( *pSubject, "_slotsPerDay", int32{ 1 } );
    RaisingScreenComponent* const pScreen = manager.createGameObject( hashed_string( "Board" ) )->addComponent<RaisingScreenComponent>();
    test::ReflectedFieldRead::write( *pScreen, "_subject", hashed_string( "Pupil" ) );
    manager.beginPlay();

    vector<PanelRow> listRow;
    RaisingScreenComponentTestAccess::populateRows( *pScreen, listRow );
    const optional<int32> open = RowPanelScreen::findNthRow( listRow, hashed_string( "performActivity" ), 0 );
    SW_REQUIRE_TRUE( open.has_value() );
    SW_REQUIRE_TRUE( pScreen->pickRow( *open ) );
    SW_EXPECT_EQUAL( 5, pSubject->findStat( hashed_string( "str" ) ) );
    SW_EXPECT_EQUAL( 0, pSubject->getSlotsLeft() );

    RaisingScreenComponentTestAccess::populateRows( *pScreen, listRow );
    const optional<int32> spent = RowPanelScreen::findNthRow( listRow, hashed_string( "performActivity" ), 0 );
    SW_REQUIRE_TRUE( spent.has_value() );
    SW_EXPECT_FALSE( listRow[static_cast<size_t>( *spent )]._bEnabled );
}

SW_TEST_FILE_END()
