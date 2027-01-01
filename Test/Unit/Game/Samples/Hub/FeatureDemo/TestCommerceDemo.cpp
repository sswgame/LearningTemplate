// CommerceDemoTest — 상거래 시연 디렉터를 다시 열면 앞 판의 배달 · 결과 글을 버린다(nogpu, 에셋 없음 — 가게 표 경로가 없어 판은 열리지 않고 초기화는 그 앞이다).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ParcelTracker.h"
#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCommerceDemo )

using namespace sw;

/** @brief [CommerceDemoTest] 판을 다시 열면 앞 판의 배달 의뢰와 결과 글을 버린다 — 은행 · 지갑 · 금고는 새로 여는데 의뢰가 남으면 지난 배달이 이어진다 */
SW_TEST_CASE( CommerceDemoTest, RestartDropsTheDeliveryAndTheLastResult )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    GameObjectManager      manager;
    CommerceDemoComponent* pDemo = manager.createGameObject( hashed_string( "Commerce" ) )->addComponent<CommerceDemoComponent>();
    SW_REQUIRE_NOT_NULL( pDemo );
    DeliveryContract::JobDef job;
    job._destination = hashed_string( "dock" );
    job._distance    = 10.0f;
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::edit<DeliveryContract>( *pDemo, "_contract" ).accept( job ) == DeliveryResult::Ok );
    test::ReflectedFieldRead::edit<hashed_string>( *pDemo, "_lastResult" ) = hashed_string( "Delivered" );

    manager.beginPlay();

    SW_EXPECT_FALSE( test::ReflectedFieldRead::readReference<DeliveryContract>( *pDemo, "_contract" ).isActive() );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::readReference<hashed_string>( *pDemo, "_lastResult" ).empty() );
    manager.endPlay();
}

SW_TEST_FILE_END()
