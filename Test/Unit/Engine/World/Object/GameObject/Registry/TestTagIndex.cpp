#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Framework/TestWait.h"

SW_TEST_FILE_BEGIN( TestTagIndex )

using namespace sw;

namespace
{
    /** @brief @p tag 하나를 가진 오브젝트를 정렬해 돌려줍니다(색인은 순서를 약속하지 않는다). */
    vector<GameObject*> findSorted( const GameObjectManager& manager, const utf8* pTag )
    {
        vector<GameObject*> listObject;
        manager.getTagIndex().findObjectsWithTags( TagContainer{ test::TestRunner::declareTestTag( pTag ) }, listObject );
        VectorUtil::sort( listObject );
        return listObject;
    }

    vector<GameObject*> sorted( vector<GameObject*> listObject )
    {
        VectorUtil::sort( listObject );
        return listObject;
    }
} // namespace

// 스냅샷은 바뀐 칸만 새로 복사하고 나머지는 지난 스냅샷의 칸을 나눠 받는다 — 바꾼 칸과 바꾸지 않은 칸이 모두 지금 상태와 같아야 한다.
SW_TEST_CASE( TagIndexTest, SnapshotSharesUntouchedBucketsAndRefreshesChangedOnes )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject*       pSecond = manager.createGameObject( hashed_string( "Second" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    pFirst->addTag( "Enemy"_tag );
    pSecond->addTag( "Ally"_tag );

    SW_EXPECT_TRUE( findSorted( manager, "Enemy" ) == vector<GameObject*>{ pFirst } );
    SW_EXPECT_TRUE( findSorted( manager, "Ally" ) == vector<GameObject*>{ pSecond } );

    // Enemy 칸만 바꾼다 — Ally 칸은 지난 스냅샷의 것을 그대로 받는다.
    pSecond->addTag( "Enemy"_tag );
    SW_EXPECT_TRUE( findSorted( manager, "Enemy" ) == sorted( { pFirst, pSecond } ) );
    SW_EXPECT_TRUE( findSorted( manager, "Ally" ) == vector<GameObject*>{ pSecond } );

    // 칸을 비우면 스냅샷에서도 빠진다.
    pFirst->removeTag( "Enemy"_tag );
    pSecond->removeTag( "Enemy"_tag );
    SW_EXPECT_TRUE( findSorted( manager, "Enemy" ).empty() );
    SW_EXPECT_TRUE( findSorted( manager, "Ally" ) == vector<GameObject*>{ pSecond } );

    // 옛 스냅샷을 놓은 뒤에도 나눠 가진 칸은 지금 스냅샷이 쥐고 있다.
    manager.getTagIndex().releaseRetiredSnapshots();
    SW_EXPECT_TRUE( findSorted( manager, "Ally" ) == vector<GameObject*>{ pSecond } );
    pFirst->addTag( "Enemy"_tag );
    SW_EXPECT_TRUE( findSorted( manager, "Enemy" ) == vector<GameObject*>{ pFirst } );
}

// 계층 태그 — 조상 칸도 바뀐 칸으로 센다.
SW_TEST_CASE( TagIndexTest, AncestorBucketsRefreshWithTheChild )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    pObject->addTag( "Faction.Player"_tag );
    SW_EXPECT_TRUE( findSorted( manager, "Faction" ) == vector<GameObject*>{ pObject } );
    pObject->removeTag( "Faction.Player"_tag );
    SW_EXPECT_TRUE( findSorted( manager, "Faction" ).empty() );
}

// 많은 오브젝트가 한 칸을 나눠도 하나를 빼면(태그 쓰기 · 파괴) 그것만 빠진다. 지운 오브젝트가 칸에 남으면 질의가 해제된 메모리를 돌려준다.
SW_TEST_CASE( TagIndexTest, SharedBucketDropsOnlyTheRemovedObject )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject*       pSecond = manager.createGameObject( hashed_string( "Second" ) );
    GameObject*       pThird  = manager.createGameObject( hashed_string( "Third" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr && pThird != nullptr );
    const TagID tag = test::TestRunner::declareTestTag( "Count.Shared" );
    pFirst->addTag( tag );
    pSecond->addTag( tag );
    pThird->addTag( tag );
    SW_EXPECT_TRUE( findSorted( manager, "Count.Shared" ) == sorted( { pFirst, pSecond, pThird } ) );

    pThird->removeTag( tag );
    SW_EXPECT_TRUE( findSorted( manager, "Count.Shared" ) == sorted( { pFirst, pSecond } ) );

    manager.destroyGameObject( pFirst );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 미룬 파괴가 돈다
    SW_EXPECT_TRUE( findSorted( manager, "Count.Shared" ) == vector<GameObject*>{ pSecond } );
}

// 등록을 미루는 동안(씬 짓기 · 워커 로드) 쓴 태그는 컴포넌트 등록과 같은 줄에 서고, 바깥 짝이 끝날 때 색인에 든다. 그 전에 지운 오브젝트는 들지 않는다.
SW_TEST_CASE( TagIndexTest, DeferredTagsEnterTheIndexWhenTheDeferralEnds )
{
    GameObjectManager manager;
    const TagID       tag = test::TestRunner::declareTestTag( "Deferred.Unit" );
    manager.beginDeferredRegistration();
    GameObject* pObject = manager.createGameObject( hashed_string( "Unit" ) );
    GameObject* pGone   = manager.createGameObject( hashed_string( "Gone" ) );
    SW_REQUIRE_TRUE( pObject != nullptr && pGone != nullptr );
    pObject->addTag( tag );
    pGone->addTag( tag );
    SW_EXPECT_TRUE( pObject->getTags().hasTag( tag ) );
    SW_EXPECT_TRUE( findSorted( manager, "Deferred.Unit" ).empty() );
    manager.destroyGameObject( pGone );
    manager.endDeferredRegistration();
    SW_EXPECT_TRUE( findSorted( manager, "Deferred.Unit" ) == vector<GameObject*>{ pObject } );
}

// 워커가 세운 임시 씬(셀 나누기)은 미룬 줄을 그 워커에서 끝낸다. 태그만 스레드 단언에 걸려 스트리밍 씬 로드가 죽었다.
SW_TEST_CASE( TagIndexTest, DeferredTagsEnterTheIndexOnTheWorkerThatBuiltTheManager )
{
    const TagID    tag = test::TestRunner::declareTestTag( "Deferred.Worker" );
    atomic<uint32> foundCount{ 0 };
    atomic<bool>   bOnWorker{ false };
    atomic<bool>   bDone{ false };
    const auto     body = [&foundCount, &bOnWorker, &bDone, tag]()
    {
        GameObjectManager manager;
        manager.beginDeferredRegistration();
        GameObject* const pObject = manager.createGameObject( hashed_string( "Unit" ) );
        if ( pObject != nullptr )
            pObject->addTag( tag );
        manager.endDeferredRegistration();
        vector<GameObject*> listObject;
        manager.getTagIndex().findObjectsWithTags( TagContainer{ tag }, listObject );
        foundCount.store( static_cast<uint32>( listObject.size() ) );
        bOnWorker.store( TaskSubsystem::isOnPoolWorkerThread() );
        bDone.store( true );
    };
    FrameJob job{ "TestTagIndex" };
    job.launch( SW_DELEGATE_LAMBDA( Delegate<void()>, body ) );
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&bDone]()
    { return bDone.load(); } ) ); // `job.wait` 를 먼저 부르면 이 스레드가 대신 돌 수 있다
    job.wait();
    SW_EXPECT_TRUE( bOnWorker.load() );
    SW_EXPECT_EQUAL( 1u, foundCount.load() );
}

// 풀 반환은 실행 중에 쓴 태그(쓰러짐 · 숨음)를 걷고 처음 쓰기 전의 태그는 남긴다.
SW_TEST_CASE( TagIndexTest, SpawnResetDropsRuntimeTags )
{
    GameObjectManager manager;
    GameObject*       pEnemy = manager.createGameObject( hashed_string( "Enemy" ) );
    SW_REQUIRE_NOT_NULL( pEnemy );
    pEnemy->addTag( "State.Test"_tag );
    pEnemy->resetTagsToSpawnState();
    SW_EXPECT_FALSE( pEnemy->getTags().hasTag( "State.Test"_tag ) );
    SW_EXPECT_TRUE( findSorted( manager, "State.Test" ).empty() ); // 색인도 맞췄다
    pEnemy->addTag( "State.Test"_tag );
    SW_EXPECT_TRUE( pEnemy->getTags().hasTag( "State.Test"_tag ) );
}

// 결함: 직렬화기는 태그 목록을 적힌 차례대로 채워, 정렬 · 유일을 믿는 이분 탐색(`hasTag( Exact )` · `removeTag`)이 조용히 틀렸다.
// 읽은 뒤 목록이 정렬 · 유일이고, 잘못된 태그는 초기화 리스트에서도 `addTag` 처럼 버린다.
SW_TEST_CASE( TagIndexTest, LoadedTagListIsSortedAndUnique )
{
    const TagID       first  = test::TestRunner::declareTestTag( "Load.First" );
    const TagID       second = test::TestRunner::declareTestTag( "Load.Second" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Loaded" ) );
    const bool        bLoaded = ObjectStateSerializer::load( pObject,
                                                             R"(<GameObject _schemaVersion="0" _name="Loaded" _bActive="true">)"
                                                                    R"(<_tags><_listTag><item>Load.First</item><item>Load.Second</item><item>Load.First</item></_listTag></_tags>)"
                                                                    R"(<_listComponent /></GameObject>)",
                                                             SerializeFormat::XML,
                                                             ObjectLoadContext{ SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( bLoaded );
    const TagContainer&  tags    = pObject->getTags();
    const vector<TagID>& listTag = tags.getTags();
    SW_EXPECT_EQUAL( size_t{ 2 }, listTag.size() );
    SW_EXPECT_TRUE( std::is_sorted( listTag.begin(), listTag.end() ) );
    SW_EXPECT_TRUE( tags.hasTag( first, TagMatch::Exact ) );
    SW_EXPECT_TRUE( tags.hasTag( second, TagMatch::Exact ) );
    SW_EXPECT_TRUE( findSorted( manager, "Load.First" ) == vector<GameObject*>{ pObject } ); // 읽기 끝이 색인에 넣었다

    const TagContainer withInvalid{ TagID{}, first };
    SW_EXPECT_EQUAL( 1u, withInvalid.getTagCount() );
}

// 결함: 정렬은 오브젝트 태그의 로드 뒤 처리만 해서, 다른 칸(TurretComponent `_targetTags` 등)의 태그 목록은 적힌 차례로 남았다.
// 이제 TagContainer 의 읽은 뒤 처리기가 어느 칸이든 읽기 끝에서 세운다.
SW_TEST_CASE( TagIndexTest, AnyReadTagContainerIsSortedAndUnique )
{
    const TagID  first  = test::TestRunner::declareTestTag( "Load.First" );
    const TagID  second = test::TestRunner::declareTestTag( "Load.Second" );
    TagContainer tags;
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( &tags, *TagContainer::StaticType(),
                                                 R"(<TagContainer><_listTag><item>Load.Second</item><item>Load.First</item><item>Load.Second</item></_listTag></TagContainer>)" )
                         .isRead() );
    const vector<TagID>& listTag = tags.getTags();
    SW_EXPECT_EQUAL( size_t{ 2 }, listTag.size() );
    SW_EXPECT_TRUE( std::is_sorted( listTag.begin(), listTag.end() ) );
    SW_EXPECT_TRUE( tags.hasTag( first, TagMatch::Exact ) );
    SW_EXPECT_TRUE( tags.hasTag( second, TagMatch::Exact ) );
}

// 트리거 맞추기는 hasTag 와 방향이 반대다 — 집합의 "Trigger.Hit" 가 들어온 "Trigger.Hit.Fire" 를 받고, 집합의 하위 태그는 상위 태그를 받지 않는다.
SW_TEST_CASE( TagIndexTest, HasTagOrAncestorMatchesTheTagAndItsChildren )
{
    const TagID        parent = test::TestRunner::declareTestTag( "Trigger.Hit" );
    const TagID        child  = test::TestRunner::declareTestTag( "Trigger.Hit.Fire" );
    const TagID        other  = test::TestRunner::declareTestTag( "Trigger.Heal" );
    const TagContainer triggers{ parent };
    SW_EXPECT_TRUE( triggers.hasTagOrAncestor( parent ) );
    SW_EXPECT_TRUE( triggers.hasTagOrAncestor( child ) );
    SW_EXPECT_FALSE( triggers.hasTagOrAncestor( other ) );
    SW_EXPECT_FALSE( TagContainer{ child }.hasTagOrAncestor( parent ) );
}

SW_TEST_FILE_END()
