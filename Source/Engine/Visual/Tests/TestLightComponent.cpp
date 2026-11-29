// LightComponentTest — 빛 종류마다의 그림자 모양 값(`LightComponent::findShadowSettings`)이 처리 표(LightKindTable)와 맞고, 기반이 GPU 원소의 덧칸에 싣는다(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/Component/PointLightComponent.h"
#include "Engine/Visual/Component/RectLightComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

using namespace sw;

/**
 * @brief [LightComponentTest] 만들 수 있는 빛 종류는 모두, 그림자 모양 값을 가질 때만 처리 표의 ContactShadow 를 받는다
 * @details 종류를 리플렉션에서 모아 돌기 때문에 새 빛 종류가 표 줄과 재정의 중 하나만 더하면 여기서 진다. 면광원은 그림자 구현이 없어 둘 다 없다.
 */
SW_TEST_CASE( LightComponentTest, ShadowSettingsMatchTheContactShadowAbility )
{
    const TypeRegistry& registry = engine::getSubsystem<TypeRegistry>();
    const TypeInfo*     pBase    = registry.findType<LightComponent>();
    SW_REQUIRE_NOT_NULL( pBase );

    GameObjectManager            manager;
    EnumArray<LightKind, uint32> arrSeenCount{};
    registry.forEachType( [&]( const TypeInfo& type )
    {
        if ( type._bAbstract == SW_TRUE || type.isDerivedFrom( pBase ) == false || type._addComponent == nullptr )
            return;
        GameObject* pOwner = manager.createGameObject( type._name );
        SW_REQUIRE_NOT_NULL( pOwner );
        const LightComponent* pLight = static_cast<const LightComponent*>( static_cast<Component*>( type._addComponent( pOwner ) ) );
        SW_REQUIRE_NOT_NULL( pLight );
        const LightKind kind = pLight->getLightKind();
        SW_EXPECT_EQUAL( LightKindTable::hasAbility( kind, LightAbility::ContactShadow ), pLight->findShadowSettings() != nullptr );
        ++arrSeenCount[kind];
    } );
    for ( const LightKind kind : EnumRange<LightKind>{} )
        SW_EXPECT_TRUE( arrSeenCount[kind] > 0u ); // 종류마다 컴포넌트가 하나 이상 돌았다(리플렉션이 놓친 종류가 없다)

    const RectLightComponent* pRect = manager.createGameObject( hashed_string( "Rect" ) )->addComponent<RectLightComponent>();
    SW_REQUIRE_NOT_NULL( pRect );
    SW_EXPECT_NULL( pRect->findShadowSettings() );
}

/** @brief [LightComponentTest] 그림자 모양 값은 기반의 `writeGPULight` 가 종류 칸 뒤에 덧칸(x 원천 크기 · y 접촉 길이)으로 싣는다 */
SW_TEST_CASE( LightComponentTest, WriteGPULightCarriesTheShadowSettings )
{
    GameObjectManager    manager;
    PointLightComponent* pPoint = manager.createGameObject( hashed_string( "Point" ) )->addComponent<PointLightComponent>();
    SW_REQUIRE_NOT_NULL( pPoint );
    LightShadowSettings settings  = *pPoint->findShadowSettings();
    settings._sourceSize          = 0.25f;
    settings._contactShadowLength = 0.5f;
    pPoint->setShadowSettings( settings );

    GPULight light{};
    pPoint->writeGPULight( light );
    SW_EXPECT_NEAR( 0.25f, light._extra._x, 0.0f );
    SW_EXPECT_NEAR( 0.5f, light._extra._y, 0.0f );
}
