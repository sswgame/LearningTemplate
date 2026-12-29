#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSpriteMaterial )

// SpriteMaterialTest — 스프라이트 머티리얼은 데이터에 적어야 한다(기본 머티리얼 없음). 디바이스 없음(nogpu).

/**
 * @brief [SpriteMaterialTest] 머티리얼 칸이 빈 스프라이트는 읽기 검사가 오류를 적고, 적으면 지나간다
 * @details 칸은 `MeshComponent` 와 같이 쓰므로 `PROPERTY( Required )` 대신 `REFLECT( ReadValidate )` 가 막는다. 변이: 검사를 빼거나 빈 값을 엔진 기본으로 메우면 첫 기대가 진다.
 */
SW_TEST_CASE( SpriteMaterialTest, EmptyMaterialIsAReadError )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Sprite" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::SpriteComponent* pSprite = pObject->addComponent<sw::SpriteComponent>();
    SW_REQUIRE_NOT_NULL( pSprite );
    const sw::TypeInfo& type = *sw::SpriteComponent::StaticType();
    SW_REQUIRE_TRUE( type.hasReadValidator() );

    SW_EXPECT_TRUE( sw::ReflectionValidation::validateRead( type, pSprite, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ).hasError() );

    pSprite->setMaterialPath( "guid:2d6b17dccbd87a37e0f38e354af67a31" ); // sprite_2d.material
    SW_EXPECT_FALSE( sw::ReflectionValidation::validateRead( type, pSprite, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ).hasError() );
}

SW_TEST_FILE_END()
