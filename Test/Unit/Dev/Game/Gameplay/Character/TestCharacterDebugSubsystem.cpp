// CharacterDebugSubsystemTest — 개발 설정의 무적 캐릭터는 서는 몸의 체력이 닳지 않고, 끄면 선 몸까지 다시 닳는다(nogpu).
#include "pch.h"

#include "Dev/Game/Gameplay/Character/CharacterDebugSubsystem.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/EnergyBladeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestCharacterDebugSubsystem )

using namespace sw;

namespace
{
    constexpr float32 kDamage = 25.0f;
    constexpr float32 kNear   = 1.0e-4f;

    constexpr const utf8* kDebugXML = R"(<CharacterDebugCatalog><CharacterDebug id="immune" invulnerable="true"/><CharacterDebug id="normal"/></CharacterDebugCatalog>)";

    /** @brief 개발 설정이 걸린 게임 범위와 플레이 중인 씬입니다. */
    struct CharacterDebugFixture
    {
        CharacterDebugFixture()
        {
            SceneSubsystem& scenes = _scope.emplaceSubsystem<SceneSubsystem>();
            SW_REQUIRE_TRUE( scenes.initializeSubsystem() == SubsystemInitResult::Succeeded );
            CharacterDebugSubsystem& rules = _scope.emplaceSubsystem<CharacterDebugSubsystem>();
            SW_REQUIRE_TRUE( _scope.publish<ICharacterDebugSubsystem>( rules ) );
            _pRules = &rules;
            _scopedGame.emplace( _scope );
            Scene* const pScene = scenes.createEmptyActiveScene( "scenes/characterdebug.scene" );
            SW_REQUIRE_NOT_NULL( pScene );
            _pManager = pScene->getObjectManager();
            if ( _pManager->hasBegunPlay() == false )
                _pManager->beginPlay();
        }
        ~CharacterDebugFixture()
        {
            if ( _pManager != nullptr )
                _pManager->endPlay();
        }
        CharacterDebugFixture( const CharacterDebugFixture& )            = delete;
        CharacterDebugFixture& operator=( const CharacterDebugFixture& ) = delete;

        /** @brief 캐릭터 @p pCharacterID 의 몸(체력 칸을 든 칼 · 어빌리티 시스템)을 세우고 시작시킵니다. */
        GameObject& spawnBody( const utf8* pCharacterID )
        {
            GameObject* const pBody = _pManager->createGameObject( hashed_string( pCharacterID ) );
            (void)pBody->addComponent<EnergyBladeComponent>();
            (void)pBody->addComponent<AbilitySystemComponent>();
            CharacterIdentity identity;
            identity._characterID = CatalogKey<CharacterDef>{ hashed_string( pCharacterID ) };
            pBody->addComponent<CharacterIdentityComponent>()->initialize( identity, {} );
            _pManager->update( GameSeconds{ 1.0f / 60.0f } );
            return *pBody;
        }

        /** @brief @p body 를 한 번 때리고 줄어든 체력을 반환합니다. */
        [[nodiscard]] static float32 hit( GameObject& body )
        {
            EnergyBladeComponent* const pBlade = body.getComponent<EnergyBladeComponent>();
            const float32               before = pBlade->getHealthReading()._health;
            HitInfo                     info;
            info._damage = kDamage;
            pBlade->receiveHit( info );
            return before - pBlade->getHealthReading()._health;
        }

        CharacterDebugSubsystem& rules() { return *_pRules; }

    private:
        SubsystemCollection             _scope{};
        optional<game::ScopedGameScope> _scopedGame{};
        CharacterDebugSubsystem*        _pRules{ nullptr };
        GameObjectManager*              _pManager{ nullptr };
    };
} // namespace

/** @brief [CharacterDebugSubsystemTest] 설정이 무적인 캐릭터만 서면서 체력이 닳지 않고, 실행 중에 끄고 켠 값이 이미 선 몸에 닿는다 */
SW_TEST_CASE( CharacterDebugSubsystemTest, InvulnerableCharacterKeepsItsHealth )
{
    CharacterDebugFixture fixture;
    CharacterDebugCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kDebugXML, "test" ) );
    fixture.rules().addDefaults( catalog );

    GameObject& immune = fixture.spawnBody( "immune" );
    GameObject& normal = fixture.spawnBody( "normal" );

    SW_EXPECT_TRUE( CharacterDebugSubsystem::isBodyImmune( immune ) );
    SW_EXPECT_TRUE( immune.getComponent<AbilitySystemComponent>()->isInvulnerable() );
    SW_EXPECT_NEAR( 0.0f, CharacterDebugFixture::hit( immune ), kNear );
    SW_EXPECT_FALSE( CharacterDebugSubsystem::isBodyImmune( normal ) );
    SW_EXPECT_NEAR( kDamage, CharacterDebugFixture::hit( normal ), kNear );

    fixture.rules().setInvulnerable( hashed_string( "immune" ), false );
    SW_EXPECT_FALSE( CharacterDebugSubsystem::isBodyImmune( immune ) );
    SW_EXPECT_FALSE( immune.getComponent<AbilitySystemComponent>()->isInvulnerable() );
    SW_EXPECT_NEAR( kDamage, CharacterDebugFixture::hit( immune ), kNear );

    // 두 번 켜도 태그는 하나라, 한 번 끄면 풀린다
    fixture.rules().setInvulnerable( hashed_string( "immune" ), true );
    fixture.rules().setInvulnerable( hashed_string( "immune" ), true );
    SW_EXPECT_NEAR( 0.0f, CharacterDebugFixture::hit( immune ), kNear );
    fixture.rules().setInvulnerable( hashed_string( "immune" ), false );
    SW_EXPECT_FALSE( CharacterDebugSubsystem::isBodyImmune( immune ) );
}

SW_TEST_FILE_END()
