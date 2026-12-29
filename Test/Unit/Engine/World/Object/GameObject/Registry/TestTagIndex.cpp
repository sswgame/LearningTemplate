#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"

#include "Engine/World/Object/Component/TagComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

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

// 칸은 오브젝트마다 그 칸에 넣은 태그 컴포넌트 수를 센다 — 한 컴포넌트를 빼도 다른 컴포넌트가 넣은 줄은 남고, 질의는 오브젝트를 한 번만 돌려준다.
// 많은 오브젝트가 한 칸을 나눠도 하나를 빼면 그것만 빠진다. 변이: 수를 세지 않고 오브젝트를 지우면 첫 `remove` 뒤 질의가 비어 진다.
SW_TEST_CASE( TagIndexTest, BucketCountsEachTagComponentOfAnOwner )
{
    GameObjectManager manager;
    GameObject*       pShared = manager.createGameObject( hashed_string( "Shared" ) );
    GameObject*       pOther  = manager.createGameObject( hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pShared );
    SW_REQUIRE_NOT_NULL( pOther );
    const TagContainer tags{ test::TestRunner::declareTestTag( "Count.Shared" ) };
    GameObject firstOwner;
    const TagComponent first{ firstOwner };
    GameObject secondOwner;
    const TagComponent second{ secondOwner };
    GameObject thirdOwner;
    const TagComponent third{ thirdOwner };
    TagIndex           index;
    index.update( first, pShared, tags );
    index.update( second, pShared, tags );
    index.update( third, pOther, tags );

    vector<GameObject*> listObject;
    index.findObjectsWithTags( tags, listObject );
    SW_EXPECT_TRUE( sorted( listObject ) == sorted( { pShared, pOther } ) );

    index.remove( first );
    index.findObjectsWithTags( tags, listObject );
    SW_EXPECT_TRUE( sorted( listObject ) == sorted( { pShared, pOther } ) );

    index.remove( third );
    index.findObjectsWithTags( tags, listObject );
    SW_EXPECT_TRUE( listObject == vector<GameObject*>{ pShared } );

    index.remove( second );
    index.findObjectsWithTags( tags, listObject );
    SW_EXPECT_TRUE( listObject.empty() );
}

// 풀 반환은 실행 중에 쓴 태그(쓰러짐 · 숨음)를 걷고 저작한 태그는 남긴다 — 실행 중에 붙은 태그 컴포넌트가 풀을 거절하게 하지 않는다.
SW_TEST_CASE( TagIndexTest, SpawnResetDropsRuntimeTags )
{
    GameObjectManager manager;
    GameObject*       pEnemy = manager.createGameObject( hashed_string( "Enemy" ) );
    pEnemy->addTag( "State.Test"_tag );
    TagComponent* pTags = pEnemy->getComponent<TagComponent>();
    SW_REQUIRE_NOT_NULL( pTags );
    SW_EXPECT_TRUE( pTags->resetToSpawnState() == SpawnStateReset::Reset );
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
                                                             R"(<GameObject _schemaVersion="0" _name="Loaded" _bActive="true"><_listComponent>)"
                                                                    R"(<TagComponent><_tags><_listTag><item>Load.First</item><item>Load.Second</item><item>Load.First</item></_listTag></_tags></TagComponent>)"
                                                                    R"(</_listComponent></GameObject>)",
                                                             SerializeFormat::XML,
                                                             ObjectLoadContext{ SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( bLoaded );
    const TagComponent* pTags = pObject->getComponent<TagComponent>();
    SW_REQUIRE_NOT_NULL( pTags );
    const vector<TagID>& listTag = pTags->getTags().getTags();
    SW_EXPECT_EQUAL( size_t{ 2 }, listTag.size() );
    SW_EXPECT_TRUE( std::is_sorted( listTag.begin(), listTag.end() ) );
    SW_EXPECT_TRUE( pTags->getTags().hasTag( first, TagMatch::Exact ) );
    SW_EXPECT_TRUE( pTags->getTags().hasTag( second, TagMatch::Exact ) );

    const TagContainer withInvalid{ TagID{}, first };
    SW_EXPECT_EQUAL( 1u, withInvalid.getTagCount() );
}

// 결함: 정렬은 TagComponent 의 onPostLoad 만 해서, 다른 칸(TurretComponent `_targetTags` 등)의 태그 목록은 적힌 차례로 남았다.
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
