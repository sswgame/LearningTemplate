// ShooterDataNamesTest — 슈터 감독 · 병동 규칙이 칸의 기본 이름으로 가리키는 데이터 행이 출하 표에 있다(nogpu).
#include "pch.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterWardComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestShooterDataNames )

using namespace sw;

/** @brief [ShooterDataNamesTest] 감독이 올리는 두 통계는 허브 통계 표의 행이다 — 표에서 이름을 바꾸면 여기서 진다 */
SW_TEST_CASE( ShooterDataNamesTest, DirectorStatsAreRowsOfTheHubStatTable )
{
    const shared_ptr<const StatCatalog> pStats = SharedAssetCache<StatCatalog>::acquire( "game/definitions/hub/hub.stats.xml" ).snapshot();
    SW_REQUIRE_TRUE( pStats != nullptr );
    GameObjectManager                     manager;
    const ShooterGameModeComponent* const pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<ShooterGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    for ( const utf8* const pField : { "_enemiesKilledStat", "_bestWaveStat" } )
    {
        SW_EXPECT_TRUE( pStats->findStat( test::ReflectedFieldRead::read<hashed_string>( *pDirector, pField ) ) != nullptr );
    }
}

/** @brief [ShooterDataNamesTest] 병동의 초능력 자극 셋과 반응을 가르는 상태 둘은 기본 원소 표의 행이다 */
SW_TEST_CASE( ShooterDataNamesTest, WardElementsAreRowsOfTheElementTable )
{
    ElementRuleCatalog table;
    SW_REQUIRE_TRUE( table.loadFromAsset( AssetID{ "common/definitions/elements/default.elements.xml" } ) );
    GameObjectManager                 manager;
    const ShooterWardComponent* const pWard = manager.createGameObject( hashed_string( "Player" ) )->addComponent<ShooterWardComponent>();
    SW_REQUIRE_NOT_NULL( pWard );
    for ( const utf8* const pField : { "_electricStimulus", "_fireStimulus", "_iceStimulus" } )
    {
        SW_EXPECT_TRUE( table.findStimulus( test::ReflectedFieldRead::read<hashed_string>( *pWard, pField ) ).has_value() );
    }
    for ( const utf8* const pField : { "_chargedStatus", "_burningStatus" } )
    {
        SW_EXPECT_TRUE( table.findStatus( test::ReflectedFieldRead::read<hashed_string>( *pWard, pField ) ).has_value() );
    }
}

SW_TEST_FILE_END()
