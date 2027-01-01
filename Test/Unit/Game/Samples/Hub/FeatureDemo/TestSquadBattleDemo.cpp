// SquadBattleDemoTest — 분대 전투 시연 디렉터를 다시 열면 앞 판의 감시 값을 버린다(nogpu, 에셋 없음 — 무기 표 경로가 없어 판은 열리지 않고 초기화는 그 앞이다).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Samples/Hub/FeatureDemo/SquadBattleDemoComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSquadBattleDemo )

using namespace sw;

/** @brief [SquadBattleDemoTest] 판을 다시 열면 앞 판 라운드가 낸 장비 피해 보너스 감시 값을 버린다 */
SW_TEST_CASE( SquadBattleDemoTest, RestartClearsTheGearDamageWatch )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    GameObjectManager         manager;
    SquadBattleDemoComponent* pDemo = manager.createGameObject( hashed_string( "SquadBattle" ) )->addComponent<SquadBattleDemoComponent>();
    SW_REQUIRE_NOT_NULL( pDemo );
    test::ReflectedFieldRead::edit<int32>( *pDemo, "_gearDamagePercent" ) = 35;

    manager.beginPlay();

    SW_EXPECT_EQUAL( 0, test::ReflectedFieldRead::readReference<int32>( *pDemo, "_gearDamagePercent" ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
