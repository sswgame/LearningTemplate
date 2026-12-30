#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Samples/Hub/HarborRunner/HarborGunnerComponent.h"
#include "Game/Framework/Runtime/Character/Combat/CombatAnimationParameter.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestHarborGunner )

/** @struct HarborGunnerTestWorld @brief 권총 표 · 효과 프리팹을 올린 씬에 사수(원점, +Z 를 본다)와 +X 5 m 의 대상을 세운 세계입니다. */
struct HarborGunnerTestWorld
{
    static constexpr float32 kFrameSeconds = 1.0f / 30.0f;
    static constexpr int32   kLoadedAmmo   = 6 + 48; ///< 탄창 6 + 컴포넌트의 기본 예비탄

    HarborGunnerTestWorld()
        : _domain{}
        , _weapons{}
        , _projectiles{}
        , _scope{}
        , _gameScope{ _scope }
        , _pManager{ nullptr }
        , _pGunner{ nullptr }
        , _pAnimator{ nullptr }
    {
        const TagID enemy = "Team.Enemy"_tag;
        SW_REQUIRE_TRUE( _projectiles.loadFromDetachedText(
            R"(<ProjectileCatalog><Projectile id="round" tags="Ammo.Rifle" damage="10" speed="0" range="60" tracerColor="3,2,1,1" tracerWidth="0.025"/></ProjectileCatalog>)", "HarborGunnerTest" ) );
        SW_REQUIRE_TRUE( _weapons.loadFromDetachedText(
            R"xml(<WeaponCatalog><Weapon id="pistol" projectile="round" accepts="tag(Ammo.Rifle)" fireInterval="10" magazineSize="6" minSpread="0" maxSpread="0" spreadPerShot="0"/></WeaponCatalog>)xml",
            "HarborGunnerTest" ) );
        SW_REQUIRE_TRUE( _scope.registerBorrowed<const WeaponCatalog>( &_weapons ) && _scope.registerBorrowed<const ProjectileCatalog>( &_projectiles ) );
        const string effect( "<Prefab formatVersion=\"0\" name=\"Effect\"><GameObject _schemaVersion=\"0\" _name=\"Effect\" _bActive=\"true\"><_listComponent>"
                             "<MeshComponent _localID=\"1\" _bVisible=\"false\" /><TimedEffectComponent _localID=\"2\" /><PoolableComponent _localID=\"3\" />"
                             "</_listComponent></GameObject></Prefab>" );
        SW_REQUIRE_TRUE( FileUtil::writeFile( _domain.makeDiskPath( "effect.prefab.xml" ), effect ).has_value() );

        SceneSubsystem& sceneManager = _scope.emplaceSubsystem<SceneSubsystem>();
        SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
        Scene* const pScene = sceneManager.createEmptyActiveScene( "scenes/harborgunner.scene" );
        SW_REQUIRE_NOT_NULL( pScene );
        _pManager = pScene->getObjectManager();

        GameObject* pTarget = _pManager->createGameObject( hashed_string( "Target" ) );
        pTarget->addComponent<SceneComponent>()->setWorldPosition( float3{ 5.0f, 0.0f, 0.0f } );
        pTarget->addTag( enemy );

        GameObject* pGunner = _pManager->createGameObject( hashed_string( "Gunner" ) );
        (void)pGunner->addComponent<SceneComponent>();
        _pAnimator = pGunner->addComponent<SkeletalAnimatorComponent>();
        SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pAnimator, *SkeletalAnimatorComponent::StaticType(), "<SkeletalAnimatorComponent _bPlayOnBegin=\"false\" />" ).isRead() );
        _pGunner              = pGunner->addComponent<HarborGunnerComponent>();
        const string prefabID = test::ScopedScratchDomain::makeID( "effect.prefab.xml" ).str();
        StringBuilder<constant::buffer::kMax1024> gunnerXML;
        gunnerXML.appendFormat( "<HarborGunnerComponent _weaponID=\"pistol\" _flashPrefab=\"%#\" _tracerPrefab=\"%#\">", prefabID, prefabID );
        gunnerXML.append( "<_targetTags><_listTag><item>Team.Enemy</item></_listTag></_targetTags></HarborGunnerComponent>" );
        SW_REQUIRE_TRUE( XMLSerializer::deserialize( _pGunner, *HarborGunnerComponent::StaticType(), gunnerXML.c_str() ).isRead() );

        _pManager->beginPlay();
        // 그래프 파일 없이 주민 그래프의 `Dead` 선언만 세운다.
        AnimationParameterEntry dead;
        dead._name = hashed_string( "Dead" );
        dead._type = AnimationParameterType::Bool;
        SW_REQUIRE_TRUE( _pAnimator->getParameters().declare( vector<AnimationParameterEntry>{ dead } ) );
    }

    void update() { _pManager->update( GameSeconds{ kFrameSeconds } ); }

    MeshComponent* findEffectMesh( const utf8* pName ) const
    {
        GameObject* pObject = _pManager->findGameObjectByName( hashed_string( pName ) );
        return pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
    }

    test::ScopedScratchDomain  _domain;
    WeaponCatalog              _weapons;
    ProjectileCatalog          _projectiles;
    SubsystemCollection        _scope;
    game::ScopedGameScope      _gameScope;
    GameObjectManager*         _pManager;
    HarborGunnerComponent*     _pGunner;
    SkeletalAnimatorComponent* _pAnimator;
};

/** @brief [HarborGunnerTest] 버튼 없는 사수는 태그가 맞는 대상으로 돌아 한 발 쏘고, 총구 섬광과 총구에서 대상까지의 탄도선을 잠깐 보인다 */
SW_TEST_CASE( HarborGunnerTest, FiresAtTheTaggedTargetAndShowsTheShot )
{
    HarborGunnerTestWorld world;
    world.update();

    SW_EXPECT_EQUAL( HarborGunnerTestWorld::kLoadedAmmo - 1, world._pGunner->getAmmo() );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, world._pGunner->getOwner().getPrimarySceneComponent()->getLocalRotation()._y, 0.001f );
    const MeshComponent* pFlash  = world.findEffectMesh( "HarborMuzzleFlash" );
    const MeshComponent* pTracer = world.findEffectMesh( "HarborTracer" );
    SW_REQUIRE_TRUE( pFlash != nullptr && pTracer != nullptr );
    SW_EXPECT_TRUE( pFlash->isVisible() );
    SW_EXPECT_TRUE( pTracer->isVisible() );
    SW_EXPECT_NEAR( 0.5f, pFlash->getLocalPosition()._x, 0.001f ); // 눈에서 겨눈 쪽으로 총구 거리만큼
    SW_EXPECT_NEAR( 4.5f, pTracer->getLocalScale()._z, 0.001f );   // 총구(0.5) → 대상(5)
    SW_EXPECT_NEAR( 2.75f, pTracer->getLocalPosition()._x, 0.001f );

    for ( int32 frame = 0; frame < 4; ++frame )
    {
        world.update();
    }
    SW_EXPECT_FALSE( pFlash->isVisible() ); // 보이는 시간이 지났다
    SW_EXPECT_FALSE( pTracer->isVisible() );
}

/** @brief [HarborGunnerTest] 쓰러짐 태그가 선 동안은 쏘지 않고 애니메이터의 `Dead` 를 켠다. 태그가 걷히면 `Dead` 를 끄고 다시 쏜다 */
SW_TEST_CASE( HarborGunnerTest, DownedGunnerPlaysDeadAndHoldsFire )
{
    HarborGunnerTestWorld world;
    GameObject&           gunner = world._pGunner->getOwner();
    gunner.addTag( TargetFilter::getDeadTag() );
    world.update();

    SW_EXPECT_TRUE( world._pAnimator->getParameters().get( CombatAnimationParameter::kDead ) );
    SW_EXPECT_EQUAL( HarborGunnerTestWorld::kLoadedAmmo, world._pGunner->getAmmo() );
    SW_EXPECT_TRUE( world.findEffectMesh( "HarborTracer" ) == nullptr );

    gunner.removeTag( TargetFilter::getDeadTag() );
    world.update();
    SW_EXPECT_FALSE( world._pAnimator->getParameters().get( CombatAnimationParameter::kDead ) );
    SW_EXPECT_EQUAL( HarborGunnerTestWorld::kLoadedAmmo - 1, world._pGunner->getAmmo() );
}

SW_TEST_FILE_END()
