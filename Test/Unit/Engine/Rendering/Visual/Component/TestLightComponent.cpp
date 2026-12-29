// LightComponentTest — 빛 종류마다의 그림자 모양 값(`LightComponent::findShadowSettings`)이 처리 표(LightTypeTable)와 맞고, 기반이 GPU 원소의 덧칸에 싣는다(nogpu).
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/RectLightComponent.h"
#include "Engine/Rendering/Visual/LightShadowSettings.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"

SW_TEST_FILE_BEGIN( TestLightComponent )

using namespace sw;

/**
 * @brief [LightComponentTest] 만들 수 있는 빛 종류는 모두, 그림자 모양 값을 가질 때만 처리 표의 ContactShadow 를 받는다
 * @details 종류를 리플렉션에서 모아 돌기 때문에 새 빛 종류가 표 줄과 재정의 중 하나만 더하면 여기서 진다. 면광원은 그림자 구현이 없어 둘 다 없다.
 */
SW_TEST_CASE( LightComponentTest, ShadowSettingsMatchTheContactShadowAbility )
{
    const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    const TypeInfo*     pBase    = TypeRegistryTestAccess::findType<LightComponent>( registry );
    SW_REQUIRE_NOT_NULL( pBase );

    GameObjectManager            manager;
    EnumArray<LightType, uint32> arrSeenCount{};
    registry.forEachType( [&]( const TypeInfo& type )
    {
        const bool bAddableLight = type.hasFlag( TypeDescFlag::Abstract ) == false && type.isDerivedFrom( pBase ) && type._addComponent != nullptr;
        if ( bAddableLight == false )
            return;
        GameObject* pOwner = manager.createGameObject( type._name );
        SW_REQUIRE_NOT_NULL( pOwner );
        const LightComponent* pLight = static_cast<const LightComponent*>( static_cast<Component*>( type._addComponent( pOwner ) ) );
        SW_REQUIRE_NOT_NULL( pLight );
        const LightType lightType = pLight->getLightType();
        SW_EXPECT_EQUAL( LightTypeTable::hasFeature( lightType, LightFeatureFlags::ContactShadow ), pLight->findShadowSettings() != nullptr );
        ++arrSeenCount[lightType];
    } );
    for ( const LightType lightType : EnumRange<LightType>{} )
    {
        SW_EXPECT_TRUE( arrSeenCount[lightType] > 0u ); // 종류마다 컴포넌트가 하나 이상 돌았다(리플렉션이 놓친 종류가 없다)
    }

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

/**
 * @brief [LightComponentTest] 조명 채널은 디퍼드 G버퍼가 싣는 레이어 0..3 안에서만 받는다. 설정은 밖 비트를 거절하고, 로드는 오류를 남기고 밖 비트를 뗀다
 * @details 빛이 레이어 4 이상을 가지면 포워드(인스턴스 24 레이어)만 그 물체를 비추고 디퍼드(G버퍼 4 비트)는 비추지 않는다.
 *          변이: 설정이 밖 비트를 받으면, 또는 로드 검사(`onPostLoad`)가 값을 그대로 두면 진다. 채널 수가 G버퍼의 남은 비트와 다르면 첫 줄이 진다.
 */
SW_TEST_CASE( LightComponentTest, LightingChannelsStayWithinTheDeferredBits )
{
    SW_EXPECT_EQUAL( 8u, SW_SHADING_MODEL_ID_BITS + GPULightExtension::kLightingChannelCount ); // 알베도 알파 8 비트 = 번호 + 받는 쪽 채널
    SW_EXPECT_EQUAL( 0xFu, shaderslot::kLightingChannelAllMask );

    GameObjectManager    manager;
    PointLightComponent* pPoint = manager.createGameObject( hashed_string( "Point" ) )->addComponent<PointLightComponent>();
    SW_REQUIRE_NOT_NULL( pPoint );
    SW_EXPECT_TRUE( pPoint->setLightingChannels( shaderslot::kLightingChannelAllMask ) );
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelAllMask, pPoint->getLightingChannels() );

    SW_EXPECT_LOG( "LightComponent.LightingChannelOutOfRange" );
    SW_EXPECT_FALSE( pPoint->setLightingChannels( 1u << GPULightExtension::kLightingChannelCount ) );
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelAllMask, pPoint->getLightingChannels() ); // 거절한 값은 쓰지 않는다

    // 씬 파일을 읽은 것처럼 칸에 채널 0 + 레이어 4 를 바로 쓰면, 로드 검사가 오류를 남기고 채널 0 만 남긴다(그림자 거르기와 GPU 원소가 같은 값을 읽는다).
    const PropertyInfo* pChannels = LightComponent::StaticType()->findProperty( hashed_string( "_lightingChannels" ) );
    SW_REQUIRE_NOT_NULL( pChannels );
    LightComponent* pBase                                                            = pPoint;
    *static_cast<uint32*>( pChannels->getRawPointer( static_cast<void*>( pBase ) ) ) = 17u;
    SW_EXPECT_EQUAL( 17u, pPoint->getLightingChannels() );
    pPoint->onPostLoad();
    SW_EXPECT_EQUAL( 1u, pPoint->getLightingChannels() );
}

SW_TEST_FILE_END()
