// OccupantIndexTest — 점유된 것 → 원천 역색인: 같은 쌍은 한 번만 적고 먼저 점유된 순서를 지키며, 관계마다 맵이 갈리고, 마지막 원천이 내려가면 색인이 떨어진다(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOccupantIndex )

using namespace sw;

/** @brief [OccupantIndexTest] 같은 쌍을 두 번 적어도 한 번이고, 한 오브젝트를 점유한 원천은 먼저 점유한 순서다. 다른 관계의 맵에는 보이지 않는다 */
SW_TEST_CASE( OccupantIndexTest, AddKeepsOnePairAndTheOccupiedOrderPerRelation )
{
    GameObjectManager      manager;
    OccupantIndex&         index     = manager.acquireFrameSystem<OccupantIndex>();
    const GameObjectHandle occupant  = manager.createGameObject( hashed_string( "Occupant" ) )->getHandle();
    const GameObjectHandle sourceOne = manager.createGameObject( hashed_string( "SourceOne" ) )->getHandle();
    const GameObjectHandle sourceTwo = manager.createGameObject( hashed_string( "SourceTwo" ) )->getHandle();

    index.add( OccupantRelation::Overlap, occupant, sourceOne );
    index.add( OccupantRelation::Overlap, occupant, sourceTwo );
    index.add( OccupantRelation::Overlap, occupant, sourceOne ); // 두 번째는 무시한다
    const vector<GameObjectHandle>* pListSource = index.findSources( OccupantRelation::Overlap, occupant );
    SW_REQUIRE_NOT_NULL( pListSource );
    SW_REQUIRE_TRUE( pListSource->size() == 2 );
    SW_EXPECT_TRUE( ( *pListSource )[0] == sourceOne );
    SW_EXPECT_TRUE( ( *pListSource )[1] == sourceTwo );

    SW_EXPECT_TRUE( index.findSources( OccupantRelation::Seat, occupant ) == nullptr );
    SW_EXPECT_TRUE( index.findSources( OccupantRelation::Hold, occupant ) == nullptr );
    manager.releaseFrameSystem<OccupantIndex>();
}

/** @brief [OccupantIndexTest] 원천을 하나씩 빼면 남은 원천만 보이고, 마지막이 빠지면 항목이 떨어진다. 없는 쌍을 빼도 아무 일이 없다 */
SW_TEST_CASE( OccupantIndexTest, RemoveDropsTheEntryWithTheLastSource )
{
    GameObjectManager      manager;
    OccupantIndex&         index     = manager.acquireFrameSystem<OccupantIndex>();
    const GameObjectHandle occupant  = manager.createGameObject( hashed_string( "Occupant" ) )->getHandle();
    const GameObjectHandle sourceOne = manager.createGameObject( hashed_string( "SourceOne" ) )->getHandle();
    const GameObjectHandle sourceTwo = manager.createGameObject( hashed_string( "SourceTwo" ) )->getHandle();

    index.remove( OccupantRelation::Seat, occupant, sourceOne ); // 적힌 적 없다
    index.add( OccupantRelation::Seat, occupant, sourceOne );
    index.add( OccupantRelation::Seat, occupant, sourceTwo );
    index.remove( OccupantRelation::Seat, occupant, sourceOne );
    const vector<GameObjectHandle>* pListSource = index.findSources( OccupantRelation::Seat, occupant );
    SW_REQUIRE_NOT_NULL( pListSource );
    SW_REQUIRE_TRUE( pListSource->size() == 1 );
    SW_EXPECT_TRUE( ( *pListSource )[0] == sourceTwo );

    index.remove( OccupantRelation::Seat, occupant, sourceOne ); // 이미 뺐다
    SW_EXPECT_TRUE( index.findSources( OccupantRelation::Seat, occupant ) != nullptr );
    index.remove( OccupantRelation::Seat, occupant, sourceTwo );
    SW_EXPECT_TRUE( index.findSources( OccupantRelation::Seat, occupant ) == nullptr );
    manager.releaseFrameSystem<OccupantIndex>();
}

/** @brief [OccupantIndexTest] 원천이 붙일 때 세고 뗄 때 내린다 — 마지막 원천이 내려가야 색인이 매니저에서 떨어진다 */
SW_TEST_CASE( OccupantIndexTest, LastReleaseDetachesTheIndex )
{
    GameObjectManager manager;
    SW_EXPECT_TRUE( OccupantIndex::find( manager ) == nullptr );
    manager.acquireFrameSystem<OccupantIndex>();
    manager.acquireFrameSystem<OccupantIndex>();
    manager.releaseFrameSystem<OccupantIndex>();
    SW_EXPECT_TRUE( OccupantIndex::find( manager ) != nullptr );
    manager.releaseFrameSystem<OccupantIndex>();
    SW_EXPECT_TRUE( OccupantIndex::find( manager ) == nullptr );
}

SW_TEST_FILE_END()
