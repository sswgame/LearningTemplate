// ExternalObjectPoolRegistryTest — 매니저가 모르는 풀의 사용량을 드는 개발 구현이 런타임의 표(`EngineDevTable::_objectPool`)에 걸려 있는지(nogpu). 프리팹 풀이 알리는 쪽은 PrefabPoolTest 가 본다.
#include "pch.h"

#include "Dev/Engine/World/Object/GameObject/ExternalObjectPoolRegistry.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/IObjectPoolListener.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestExternalObjectPoolRegistry )

using namespace sw;

namespace
{
    /** @brief @p manager 의 바깥 풀 사용량입니다. */
    vector<ObjectPoolUsage> collectExternal( const GameObjectManager& manager )
    {
        vector<ObjectPoolUsage> listUsage;
        ExternalObjectPoolRegistry::appendPoolUsage( manager, listUsage );
        return listUsage;
    }
} // namespace

/** @brief [ExternalObjectPoolRegistryTest] 풀마다 한 줄이 최신 수로 바뀌고, 빈 풀과 다른 매니저의 풀은 없다. 검사가 꺼진 구성에서는 구현이 걸리지 않는다 */
SW_TEST_CASE( ExternalObjectPoolRegistryTest, EachPoolHasOneLatestRow )
{
    SW_EXPECT_EQUAL( build::kDoChecks, EngineDevTable::s_table._objectPool.get() != nullptr );
    if constexpr ( build::kDoChecks )
    {
        const GameObjectManager manager;
        const GameObjectManager other;
        uint64                  shotKey  = 0;
        uint64                  smokeKey = 0;
        SW_DEV_CALL( _objectPool, onPoolChanged( manager, "Shot", 1, 0, shotKey ) );
        SW_DEV_CALL( _objectPool, onPoolChanged( manager, "Smoke", 0, 3, smokeKey ) );
        SW_EXPECT_TRUE( shotKey != 0 && smokeKey != 0 && shotKey != smokeKey );
        SW_DEV_CALL( _objectPool, onPoolChanged( manager, "Shot", 2, 1, shotKey ) );
        const vector<ObjectPoolUsage> listUsage = collectExternal( manager );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listUsage.size() );
        SW_EXPECT_TRUE( listUsage[0]._name == "Shot" );
        SW_EXPECT_EQUAL( uint64{ 2 }, listUsage[0]._usedCount );
        SW_EXPECT_EQUAL( uint64{ 3 }, listUsage[0]._capacityCount );
        SW_EXPECT_TRUE( collectExternal( other ).empty() );

        const uint64 keptKey = shotKey;
        SW_DEV_CALL( _objectPool, onPoolChanged( manager, "Shot", 0, 0, shotKey ) );
        SW_EXPECT_EQUAL( size_t{ 1 }, collectExternal( manager ).size() );
        SW_EXPECT_EQUAL( keptKey, shotKey );
    }
}

/** @brief [ExternalObjectPoolRegistryTest] 매니저가 사라지면 그 풀의 줄이 사라진다 — 같은 주소에 선 새 매니저가 옛 풀을 보이지 않는다 */
SW_TEST_CASE( ExternalObjectPoolRegistryTest, DestroyedManagerLeavesNoRow )
{
    optional<GameObjectManager> manager;
    manager.emplace();
    uint64 key = 0;
    SW_DEV_CALL( _objectPool, onPoolChanged( *manager, "Shot", 1, 0, key ) );
    SW_EXPECT_EQUAL( build::kDoChecks, collectExternal( *manager ).empty() == false );
    manager.reset();
    manager.emplace();
    SW_EXPECT_TRUE( collectExternal( *manager ).empty() );
}

SW_TEST_FILE_END()
