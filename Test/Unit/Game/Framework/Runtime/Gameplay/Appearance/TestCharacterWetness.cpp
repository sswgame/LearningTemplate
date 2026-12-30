#include "pch.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterWetnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterWetnessSystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCharacterWetness )

using namespace sw;

// CharacterWetnessTest — 표면 노출의 프레임 일이 시스템 한 곳에서 도는지, 눈 녹음 · 털림과 홍조가 표면 채널을 바꾸는지(nogpu, 물리 · 메시 없음).

namespace
{
    constexpr const utf8* kDefaultSurfaceChannelsPath = "engine/characters/default.surfacechannels.xml";
    constexpr const utf8* kSurfaceChannelsField       = "_surfaceChannelsPath";
    constexpr const utf8* kWetChannelField            = "_wetChannel";
    constexpr const utf8* kPendingSecondsField        = "_pendingSeconds";

    /** @brief 플레이를 시작하고, 외형을 조립하지 않은 채 표면 채널만 겁니다(영역 하나 · 부품 없음). */
    void startSurface( GameObjectManager& manager, CharacterAppearanceComponent& appearance )
    {
        manager.beginPlay();
        SW_EXPECT_TRUE( test::ReflectedFieldRead::edit<AssetRefBase>( appearance, kSurfaceChannelsField ).assign( kDefaultSurfaceChannelsPath ) );
        appearance.onPropertyChanged( appearance.getTypeInfo()->requireCodeProperty( hashed_string( kSurfaceChannelsField ) ).getPropertyName() );
    }
} // namespace

SW_TEST_CASE( CharacterWetnessTest, SystemRunsRegisteredExposureComponents )
{
    GameObjectManager manager;
    SW_EXPECT_TRUE( manager.findFrameSystem<CharacterWetnessSystem>() == nullptr );
    GameObject*                pBody     = manager.createGameObject( hashed_string( "Body" ) );
    CharacterWetnessComponent* pExposure = pBody->addComponent<CharacterWetnessComponent>();
    SW_REQUIRE_TRUE( pExposure != nullptr );
    CharacterWetnessSystem* pSystem = manager.findFrameSystem<CharacterWetnessSystem>();
    SW_REQUIRE_TRUE( pSystem != nullptr ); // 첫 노출 컴포넌트가 등록될 때 붙는다
    pSystem->runFramePass( manager );      // 틱이 쌓은 시간이 없다 — 외형이 없어도 아무것도 하지 않고 지난다(편집 모드와 같은 길)
    SW_EXPECT_EQUAL( 0.0f, pExposure->getSubmersion() );
    SW_EXPECT_EQUAL( 0.0f, pExposure->getRainExposure() );
}

/** @brief [CharacterWetnessTest] 쌓인 눈은 체온에 녹아 젖음이 되고, 빠르게 움직이면 더 털린다 */
SW_TEST_CASE( CharacterWetnessTest, SnowMeltsIntoWetAndShakesOffWhenRunning )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Snowy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SceneComponent*               pScene      = pObject->addComponent<SceneComponent>();
    CharacterWetnessComponent*    pExposure   = pObject->addComponent<CharacterWetnessComponent>();
    CharacterAppearanceComponent* pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_REQUIRE_NOT_NULL( pExposure );
    SW_REQUIRE_NOT_NULL( pAppearance );
    // 필수 칸은 플레이를 시작하기 전에 채운다(비면 시작이 오류를 낸다)
    test::ReflectedFieldRead::write( *pExposure, kWetChannelField, hashed_string( "Wet" ) );
    test::ReflectedFieldRead::write( *pExposure, "_precipitationValue", hashed_string( "wetness" ) );
    startSurface( manager, *pAppearance );
    CharacterSurfaceState& surface = pAppearance->surface().getState();
    SW_REQUIRE_TRUE( surface.addAllRegionsValue( hashed_string( "Snow" ), 0.5f ) );

    test::ReflectedFieldRead::write( *pExposure, kPendingSecondsField, 1.0f );
    pExposure->applyExposure( manager );
    const float32 meltedSnow = surface.computeMaxValue( hashed_string( "Snow" ) );
    SW_EXPECT_TRUE( meltedSnow < 0.5f && meltedSnow > 0.4f );
    SW_EXPECT_TRUE( surface.computeMaxValue( hashed_string( "Wet" ) ) > 0.0f );

    pScene->setWorldPosition( float3{ 5.0f, 0.0f, 0.0f } ); // 1 초에 5 m — 털림 속력보다 빠르다
    test::ReflectedFieldRead::write( *pExposure, kPendingSecondsField, 1.0f );
    pExposure->applyExposure( manager );
    SW_EXPECT_TRUE( meltedSnow - surface.computeMaxValue( hashed_string( "Snow" ) ) > 0.1f );
}

/** @brief [CharacterWetnessTest] 홍조는 방아쇠를 향해 서서히 오르고, 방아쇠 없이도 눈이 쌓였으면 오른다 */
SW_TEST_CASE( CharacterWetnessTest, FlushRisesGraduallyWithTriggerAndCold )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Flushed" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    CharacterBodyDynamicsComponent* pDynamics   = pObject->addComponent<CharacterBodyDynamicsComponent>();
    CharacterAppearanceComponent*   pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pDynamics );
    SW_REQUIRE_NOT_NULL( pAppearance );
    test::ReflectedFieldRead::write( *pDynamics, "_wipeEvent", hashed_string( "WipeFace" ) );
    startSurface( manager, *pAppearance );
    CharacterSurfaceState& surface = pAppearance->surface().getState();

    pDynamics->triggerFluid( hashed_string( "Flush" ), 10.0f, 1.0f );
    test::ReflectedFieldRead::write( *pDynamics, kPendingSecondsField, 1.0f );
    pDynamics->update( manager );
    const float32 afterOneSecond = surface.computeMaxValue( hashed_string( "Flush" ) );
    SW_EXPECT_TRUE( 0.0f < afterOneSecond && afterOneSecond < 1.0f );// 한 번에 다 오르지 않는다

    SW_REQUIRE_TRUE( surface.addAllRegionsValue( hashed_string( "Flush" ), -1.0f ) );
    SW_REQUIRE_TRUE( surface.addAllRegionsValue( hashed_string( "Snow" ), 0.5f ) );
    pDynamics->triggerFluid( hashed_string( "Flush" ), 10.0f, 0.0f );
    test::ReflectedFieldRead::write( *pDynamics, kPendingSecondsField, 1.0f );
    pDynamics->update( manager );
    SW_EXPECT_TRUE( surface.computeMaxValue( hashed_string( "Flush" ) ) > 0.0f );
}

/** @brief [CharacterWetnessTest] 추위로 읽는 채널과 홍조를 올리는 채널은 컴포넌트의 칸이 정한다 */
SW_TEST_CASE( CharacterWetnessTest, FlushReadsAndRaisesTheNamedChannels )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Renamed" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    CharacterBodyDynamicsComponent* pDynamics   = pObject->addComponent<CharacterBodyDynamicsComponent>();
    CharacterAppearanceComponent*   pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pDynamics );
    SW_REQUIRE_NOT_NULL( pAppearance );
    const hashed_string cold( "Wet" );
    const hashed_string flush( "Blood" );
    test::ReflectedFieldRead::write( *pDynamics, "_wipeEvent", hashed_string( "WipeFace" ) );
    test::ReflectedFieldRead::write( *pDynamics, "_snowChannel", cold );
    test::ReflectedFieldRead::write( *pDynamics, "_flushChannel", flush );
    startSurface( manager, *pAppearance );
    CharacterSurfaceState& surface = pAppearance->surface().getState();
    SW_REQUIRE_TRUE( surface.addAllRegionsValue( cold, 0.5f ) );

    test::ReflectedFieldRead::write( *pDynamics, kPendingSecondsField, 1.0f );
    pDynamics->update( manager );
    SW_EXPECT_TRUE( surface.computeMaxValue( flush ) > 0.0f );
    SW_EXPECT_EQUAL( 0.0f, surface.computeMaxValue( hashed_string( "Flush" ) ) );
}

/** @brief [CharacterWetnessTest] 몸 프로필이 없어도 수동 방아쇠는 끝나고, 게임 태그는 달려 있는 동안 홍조를 올린다 */
SW_TEST_CASE( CharacterWetnessTest, FlushTriggerExpiresAndTagRaisesFlush )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Tagged" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    CharacterBodyDynamicsComponent* pDynamics   = pObject->addComponent<CharacterBodyDynamicsComponent>();
    CharacterAppearanceComponent*   pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pDynamics );
    SW_REQUIRE_NOT_NULL( pAppearance );
    test::ReflectedFieldRead::write( *pDynamics, "_wipeEvent", hashed_string( "WipeFace" ) );
    startSurface( manager, *pAppearance );
    CharacterSurfaceState& surface = pAppearance->surface().getState();

    pDynamics->triggerFluid( hashed_string( "Flush" ), 0.5f, 1.0f );
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        test::ReflectedFieldRead::write( *pDynamics, kPendingSecondsField, 1.0f );
        pDynamics->update( manager );
    }
    SW_EXPECT_TRUE( surface.computeMaxValue( hashed_string( "Flush" ) ) <= 0.0f ); // 방아쇠가 끝나 다시 내려왔다

    const TagID tag = test::TestRunner::declareTestTag( "Surface.Flushing" );
    test::ReflectedFieldRead::write( *pDynamics, "_flushTag", tag );
    pObject->addTag( tag );
    test::ReflectedFieldRead::write( *pDynamics, kPendingSecondsField, 1.0f );
    pDynamics->update( manager );
    SW_EXPECT_TRUE( surface.computeMaxValue( hashed_string( "Flush" ) ) > 0.0f );
}

/** @brief [CharacterWetnessTest] 탄착의 살 · 옷 가름은 머티리얼이 한다 — 옷 부품에 딸린 팔 살은 살이고, 스타킹 · 눈은 살이 아니다 */
SW_TEST_CASE( CharacterWetnessTest, SkinIsClassifiedByMaterial )
{
    static constexpr const utf8* kArrSkin[]    = { "common/materials/appearance/ubc_male_skin.material", "common/materials/appearance/ubc_regular_female_skin.material" };
    static constexpr const utf8* kArrNotSkin[] = { "common/materials/appearance/ubc_peasant.material", "engine/materials/library/substance/stocking/fishnet_over_skin.material",
                                                   "engine/materials/library/substance/eye/eye_human_brown.material" };
    for ( const utf8* pPath : kArrSkin )
    {
        const shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE_MSG( material->loadFromAsset( AssetID{ pPath } ), pPath );
        SW_EXPECT_TRUE_MSG( CharacterAppearanceComponentTestAccess::isSkinMaterial( *material ), pPath );
    }
    for ( const utf8* pPath : kArrNotSkin )
    {
        const shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE_MSG( material->loadFromAsset( AssetID{ pPath } ), pPath );
        SW_EXPECT_FALSE_MSG( CharacterAppearanceComponentTestAccess::isSkinMaterial( *material ), pPath );
    }
}

/** @brief [CharacterWetnessTest] 옷 탄착은 찢김 칸이 있는 머티리얼만 받는다 — 머리카락 머티리얼은 칸이 없다 */
SW_TEST_CASE( CharacterWetnessTest, HairHasNoTearSurface )
{
    const shared_ptr<Material> cloth = Material::create();
    const shared_ptr<Material> hair  = Material::create();
    SW_REQUIRE_TRUE( cloth->loadFromAsset( AssetID{ "common/materials/appearance/ubc_peasant.material" } ) );
    SW_REQUIRE_TRUE( hair->loadFromAsset( AssetID{ "engine/materials/effects/hair.material" } ) );
    SW_EXPECT_TRUE( cloth->findProperty( hashed_string( "_surfaceTear" ) ) != nullptr );
    SW_EXPECT_TRUE( hair->findProperty( hashed_string( "_surfaceTear" ) ) == nullptr );
}

SW_TEST_FILE_END()
