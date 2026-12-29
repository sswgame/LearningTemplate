// TagGateTest — 태그 문: 요구 태그를 가진 켜진 오브젝트가 가까이 있을 때만 열린다
#include "pch.h"

#include "Core/String/Name/TagID.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/TagGateComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTagGate )

using namespace sw;

namespace
{
    /** @struct TagGateComponentTestAccess @brief `TagGateComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TagGateComponentTestAccess
    {
        static constexpr const utf8* kStepOnce = "stepOnce";

        static void stepOnce( TagGateComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
    };
} // namespace

/** @brief [TagGateTest] 꺼진 것(주운 열쇠 · 풀에 돌아간 것)은 태그 색인에 남아도 문을 열지 않고, 켜면 연다 */
SW_TEST_CASE( TagGateTest, InactiveObjectDoesNotOpenTheGate )
{
    GameObjectManager manager;
    GameObject* const pGateObject = manager.createGameObject( hashed_string( "Gate" ) );
    GameObject* const pKey        = manager.createGameObject( hashed_string( "Key" ) );
    (void)pGateObject->addComponent<SceneComponent>();
    (void)pKey->addComponent<SceneComponent>();
    pKey->addTag( "Test.Key"_tag );
    TagGateComponent* const pGate = pGateObject->addComponent<TagGateComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pGate, "_requiredTags" ).addTag( "Test.Key"_tag );
    manager.beginPlay();

    pKey->setActive( false );
    TagGateComponentTestAccess::stepOnce( *pGate );
    SW_EXPECT_FALSE( pGate->isOpen() );
    pKey->setActive( true );
    TagGateComponentTestAccess::stepOnce( *pGate );
    SW_EXPECT_TRUE( pGate->isOpen() );
}

SW_TEST_FILE_END()
