// SinkOffsetTest — 속성만큼 외형을 내리는 반응(`SinkOffsetComponent`)이 갈아입은 메시도 내린다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestSinkOffset )

using namespace sw;

/** @brief [SinkOffsetTest] 메시 하나를 떼고 다른 메시를 달아 수가 같아도 새 메시가 같은 깊이로 내려간다 */
SW_TEST_CASE( SinkOffsetTest, ReplacedMeshSinksToo )
{
    constexpr float32 kFrame = 1.0f / 60.0f;
    GameObjectManager manager;
    GameObject* const pBody = manager.createGameObject( hashed_string( "Body" ) );
    (void)pBody->addComponent<SceneComponent>();
    MeshComponent* const          pFirst   = pBody->addComponent<MeshComponent>();
    AbilitySystemComponent* const pAbility = pBody->addComponent<AbilitySystemComponent>();
    Component* const              pSink    = manager.addComponentByName( pBody, hashed_string( "SinkOffsetComponent" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pAbility != nullptr && pSink != nullptr );
    const PropertyInfo* const pAttribute = pSink->getTypeInfo()->findProperty( hashed_string( "_attribute" ) );
    SW_REQUIRE_NOT_NULL( pAttribute );
    pAttribute->setValue<hashed_string>( pSink, CombatAttributes::health() ); // 어느 속성이든 값을 깊이로 읽는다
    SW_REQUIRE_NOT_NULL( AbilitySystemComponentTestAccess::addAttributeSet( *pAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() ) );
    manager.beginPlay();
    manager.update( GameSeconds{ kFrame } );
    SW_REQUIRE_TRUE( pFirst->getLocalPosition()._y < -1.0f );
    const float32 sunkHeight = pFirst->getLocalPosition()._y;

    SW_REQUIRE_TRUE( pBody->removeComponent( pFirst ) );
    MeshComponent* const pSecond = pBody->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pSecond );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_NEAR( sunkHeight, pSecond->getLocalPosition()._y, 1.0e-3f );
}

SW_TEST_FILE_END()
