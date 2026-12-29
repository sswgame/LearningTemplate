// RTSPlayerColorTest — 전장 뷰의 유닛 색: 플레이어마다 색 목록의 제 차례 색이고(셋째부터도 중립 색이 아니다) 주인 없는 유닛만 중립 색이다. 키트 Game_Client_RealTimeStrategy(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/Color.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSBattlefieldViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRTSPlayerColor )

using namespace sw;

namespace
{
    /** @struct RTSBattlefieldViewComponentTestAccess @brief `RTSBattlefieldViewComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSBattlefieldViewComponentTestAccess
    {
        static constexpr const utf8* kHasColorForEveryPlayer = "hasColorForEveryPlayer";

        static bool hasColorForEveryPlayer( const RTSBattlefieldViewComponent& self, int32 playerCount ) { return test::ReflectedMethod<bool( int32 )>::call( self, kHasColorForEveryPlayer, playerCount ); }
    };

    // 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kPlayerColorField  = "_listPlayerColor";
    constexpr const utf8* kNeutralColorField = "_neutralColor";
} // namespace

/** @brief [RTSPlayerColorTest] 셋째 플레이어의 유닛은 셋째 색이고, 주인 없는 유닛은 중립 색이다 */
SW_TEST_CASE( RTSPlayerColorTest, EveryPlayerHasItsOwnTint )
{
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkirmishGameModeComponent>() );
    RTSBattlefieldViewComponent* const pView = pObject->addComponent<RTSBattlefieldViewComponent>();
    SW_REQUIRE_NOT_NULL( pView );

    const SRGBColor arrPlayerColor[] = { SRGBColor{ 0.0f, 0.0f, 1.0f, 1.0f }, SRGBColor{ 1.0f, 0.0f, 0.0f, 1.0f }, SRGBColor{ 0.0f, 1.0f, 0.0f, 1.0f } };
    const SRGBColor neutral{ 0.5f, 0.5f, 0.5f, 1.0f };
    vector<SRGBColor>& listPlayerColor = test::ReflectedFieldRead::edit<vector<SRGBColor>>( *pView, kPlayerColorField );
    for ( const SRGBColor& color : arrPlayerColor )
    {
        listPlayerColor.push_back( color );
    }
    test::ReflectedFieldRead::write( *pView, kNeutralColorField, neutral );

    RTSUnit unit;
    for ( int32 player = 0; player < static_cast<int32>( SW_COUNT_OF( arrPlayerColor ) ); ++player )
    {
        unit._owner = player;
        SW_EXPECT_TRUE( pView->computeUnitTint( unit, false ) == arrPlayerColor[player] );
    }
    unit._owner = RTSSimulation::kNoOwner;
    SW_EXPECT_TRUE( pView->computeUnitTint( unit, false ) == neutral );
}

/** @brief [RTSPlayerColorTest] 플레이어 수보다 색이 적으면 뷰는 오류를 남기고 그리지 않는다 */
SW_TEST_CASE( RTSPlayerColorTest, FewerColorsThanPlayersIsRefused )
{
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkirmishGameModeComponent>() );
    RTSBattlefieldViewComponent* const pView = pObject->addComponent<RTSBattlefieldViewComponent>();
    SW_REQUIRE_NOT_NULL( pView );
    test::ReflectedFieldRead::edit<vector<SRGBColor>>( *pView, kPlayerColorField ).push_back( SRGBColor{ 0.0f, 0.0f, 1.0f, 1.0f } );

    SW_EXPECT_TRUE( RTSBattlefieldViewComponentTestAccess::hasColorForEveryPlayer( *pView, 1 ) );
    SW_EXPECT_LOG( "RTSBattlefieldView.PlayerColorMissing" );
    SW_EXPECT_FALSE( RTSBattlefieldViewComponentTestAccess::hasColorForEveryPlayer( *pView, 2 ) );
}

SW_TEST_FILE_END()
