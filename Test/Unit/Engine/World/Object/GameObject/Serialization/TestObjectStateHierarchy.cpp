// ObjectStateHierarchyTest — 부모의 상태를 다시 읽어도 자식의 로컬 변환은 그대로다(에디터 되돌리기가 부모 스냅샷을 다시 읽는다, nogpu).
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestObjectStateHierarchy )

using namespace sw;

/**
 * @brief [ObjectStateHierarchyTest] 부모를 옮긴 뒤 옮기기 전 상태를 다시 읽으면 부모는 제자리로, 자식은 로컬 그대로 부모를 따라온다
 * @details 에디터 되돌리기 전수(editor.undo_coverage)에서 부모 · 자식이 있는 씬의 정렬 · 바닥 맞추기를 되돌리면 자식 로컬이 0 → +0.5 로 바뀌었다.
 *          자식 로컬이 바뀌면 이 테스트의 마지막 단언이 진다.
 */
SW_TEST_CASE( ObjectStateHierarchyTest, ReloadingTheParentKeepsTheChildLocal )
{
    GameObjectManager manager;
    GameObject*       pParent = manager.createGameObject( hashed_string( "Parent" ) );
    GameObject*       pChild  = manager.createGameObject( hashed_string( "Child" ) );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    SceneComponent* pParentScene = pParent->addComponent<SceneComponent>();
    SceneComponent* pChildScene  = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pParentScene );
    SW_REQUIRE_NOT_NULL( pChildScene );
    pParentScene->setLocalPosition( float3{ 0.0f, 0.5f, 0.0f } );
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    SW_REQUIRE_TRUE( pChildScene->getLocalPosition() == float3( 0.0f, 0.0f, 0.0f ) );

    const expected<string> beforeState = ObjectStateSerializer::save( pParent, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( beforeState.has_value() );
    const string before = *beforeState;
    pParentScene->setWorldPosition( float3{ 0.0f, 2.0f, 0.0f } ); // 옮기기 — 자식은 로컬 그대로 따라간다(월드와 로컬이 달라야 월드 유지 분리를 잡는다)
    SW_REQUIRE_TRUE( pChildScene->getLocalPosition() == float3( 0.0f, 0.0f, 0.0f ) );

    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pParent, before, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    const SceneComponent* pReloadedScene = pParent->getPrimarySceneComponent(); // 다시 읽기가 컴포넌트를 새로 만든다 — 옛 포인터는 지워졌다
    SW_REQUIRE_NOT_NULL( pReloadedScene );
    SW_EXPECT_TRUE( pReloadedScene->getLocalPosition() == float3( 0.0f, 0.5f, 0.0f ) );
    SW_EXPECT_TRUE( pChild->getParent() == pParent );
    SW_EXPECT_TRUE( pChildScene->getLocalPosition() == float3( 0.0f, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( pChildScene->getWorldPosition() == float3( 0.0f, 0.5f, 0.0f ) );
}

/**
 * @brief [ObjectStateHierarchyTest] 그릇 하나에 오브젝트 둘의 정체를 차례로 뜨면 뒤 오브젝트의 것만 남고 용량은 그대로다
 * @details 스냅샷이 오브젝트를 돌며 그릇 하나를 다시 쓴다(`GameStateSnapshot::serializeGameObjects`). 앞 오브젝트의 컴포넌트가 남으면 복원이 남의 컴포넌트 id 를 돌려준다.
 */
SW_TEST_CASE( ObjectStateHierarchyTest, RefilledIdentityHoldsOnlyTheLastObject )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject*       pSecond = manager.createGameObject( hashed_string( "Second" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    const SceneComponent* pFirstScene = pFirst->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pFirstScene );

    ObjectIdentity identity;
    ObjectStateSerializer::captureIdentity( pFirst, identity );
    SW_REQUIRE_EQUAL( size_t{ 1 }, identity._listComponent.size() );
    SW_EXPECT_EQUAL( pFirstScene->getComponentID(), identity._listComponent[0]._componentID );
    const ObjectIdentity returned = ObjectStateSerializer::captureIdentity( pFirst );
    SW_REQUIRE_EQUAL( size_t{ 1 }, returned._listComponent.size() );
    SW_EXPECT_EQUAL( identity._listComponent[0]._stableKey, returned._listComponent[0]._stableKey );
    const size_t capacity = identity._listComponent.capacity();

    ObjectStateSerializer::captureIdentity( pSecond, identity ); // 컴포넌트가 없는 오브젝트 — 앞 오브젝트의 칸이 남으면 진다
    SW_EXPECT_EQUAL( pSecond->getObjectID(), identity._objectID );
    SW_EXPECT_TRUE( identity._listComponent.empty() );
    SW_EXPECT_EQUAL( capacity, identity._listComponent.capacity() );
}

/**
 * @brief [ObjectStateHierarchyTest] 부모 컴포넌트의 지역 id(`_localID`)가 파일에서 바뀌어도 부착 키는 저장에서 사라지지 않고, id 를 되돌리면 다시 붙는다
 * @details 찾지 못한 부착은 `SceneComponent::keepUnresolvedAttach` 가 남긴다. 예전에는 부모가 없을 때만 남긴 것을 적어, 만들 때 primary 아래에 붙는 둘째 씬 컴포넌트는
 *          저장 한 번에 부착 키가 primary 의 것으로 바뀌었다 — 손 · 병합으로 id 하나가 바뀐 파일을 저장하면 id 를 되돌려도 계층이 돌아오지 않았다.
 */
SW_TEST_CASE( ObjectStateHierarchyTest, AttachSurvivesAChangedParentLocalID )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.KeepsParentReferenceId" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Rig" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SceneComponent* pRoot  = pObject->addComponent<SceneComponent>(); // primary
    SceneComponent* pElbow = pObject->addComponent<SceneComponent>();
    SceneComponent* pHand  = pObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_REQUIRE_NOT_NULL( pElbow );
    SW_REQUIRE_NOT_NULL( pHand );
    SW_REQUIRE_TRUE( pHand->attachToComponent( pElbow ) );

    const ObjectSaveParams saveParams{ SerializePurpose::Authoring };
    const expected<string> savedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, saveParams );
    SW_REQUIRE_TRUE( savedState.has_value() );
    const string elbowKey  = ComponentStableKey::makeKey( pElbow );
    const uint64 elbowID   = pElbow->getStoredLocalID();
    const uint64 changedID = elbowID + 1;
    SW_REQUIRE_TRUE( elbowID != 0 );
    SW_REQUIRE_TRUE( changedID != pRoot->getStoredLocalID() && changedID != pHand->getStoredLocalID() );
    SW_REQUIRE_TRUE( savedState->find( elbowKey ) != string::npos ); // 손의 부착 키

    StringBuilder<constant::buffer::kMax128> savedAttribute;
    savedAttribute.appendFormat( "_localID=\"%#\"", elbowID );
    StringBuilder<constant::buffer::kMax128> changedAttribute;
    changedAttribute.appendFormat( "_localID=\"%#\"", changedID );
    SW_REQUIRE_TRUE( savedState->find( savedAttribute.c_str() ) != string::npos );
    const string changed = StringUtil::replace( *savedState, savedAttribute.view(), changedAttribute.view() );

    // 팔꿈치의 id 만 바뀐 글 — 손은 부모를 찾지 못해 primary 아래에 남지만, 부착 키를 들고 있다가 다음 저장에 그대로 쓴다.
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, changed, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    const expected<string> resavedState = ObjectStateSerializer::save( pObject, SerializeFormat::XML, saveParams );
    SW_REQUIRE_TRUE( resavedState.has_value() );
    SW_EXPECT_TRUE( resavedState->find( elbowKey ) != string::npos );

    // id 를 되돌리면 다시 저장한 글이 손을 원래 부모에 붙인다.
    const string restored = StringUtil::replace( *resavedState, changedAttribute.view(), savedAttribute.view() );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pObject, restored, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    const Component* pReloaded = ComponentStableKey::findComponent( pObject, elbowKey );
    SW_REQUIRE_TRUE( pReloaded != nullptr && pReloaded->isSceneComponent() );
    const SceneComponent* pReloadedElbow = static_cast<const SceneComponent*>( pReloaded );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pReloadedElbow->getChildren().size() );
    SW_EXPECT_TRUE( pReloadedElbow->getChildren()[0]->getParent() == pReloadedElbow );
}

SW_TEST_FILE_END()
