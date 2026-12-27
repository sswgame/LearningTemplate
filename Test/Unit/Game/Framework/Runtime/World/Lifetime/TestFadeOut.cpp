// FadeOutTest — 흐려지다 사라지는 이펙트: 스프라이트의 처음 알파를 기준으로 흐려지고, 다시 읽은 상태는 이어 가며, 길이가 0 이면 남는다(nogpu).
#include "pch.h"

#include "Core/Base/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"

#include "Game/Framework/Runtime/World/Lifetime/FadeOutComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"

SW_TEST_FILE_BEGIN( TestFadeOut )

using namespace sw;

namespace
{
    struct FadeOutTestFixture
    {
        GameObjectManager _manager{};
        GameObject*       _pObject{ nullptr };
        SpriteComponent*  _pSprite{ nullptr };
        FadeOutComponent* _pFade{ nullptr };

        explicit FadeOutTestFixture( Duration duration )
            : _pObject( _manager.createGameObject( hashed_string( "Effect" ) ) )
        {
            _pSprite = _pObject->addComponent<SpriteComponent>();
            _pSprite->setMaterialPath( "guid:2d6b17dccbd87a37e0f38e354af67a31" ); // 스프라이트 머티리얼은 필수 칸이다(sprite_2d.material)
            _pSprite->setTint( SRGBColor{ 1.0f, 1.0f, 1.0f, 0.5f } );
            _pFade = _pObject->addComponent<FadeOutComponent>();
            SW_REQUIRE_TRUE( PropertyTestUtil::write( *_pFade, "_duration", duration ) );
        }

        void tick( float32 deltaTime ) const
        {
            TickContext context{ *_pObject, GameSeconds{ deltaTime } };
            _pFade->onTick( context );
        }
    };
} // namespace

/** @brief [FadeOutTest] 반투명 스프라이트는 그 알파에서 0 으로 흐려지고, 길이에 닿는 걸음에 오브젝트가 사라진다 */
SW_TEST_CASE( FadeOutTest, FadesFromTheAuthoredAlphaThenDestroys )
{
    FadeOutTestFixture         rig( Duration::fromSeconds( 1 ) );
    const GameObjectHandle handle = rig._pObject->getHandle();
    rig._pFade->onBeginPlay();
    SW_EXPECT_NEAR( 0.5f, rig._pSprite->getTint()._a, 1.0e-5f );
    rig.tick( 0.5f );
    SW_EXPECT_NEAR( 0.25f, rig._pSprite->getTint()._a, 1.0e-5f );
    SW_EXPECT_TRUE( rig._manager.resolveGameObject( handle ) != nullptr );
    rig.tick( 0.5f );
    SW_EXPECT_TRUE( rig._manager.resolveGameObject( handle ) == nullptr );
}

/** @brief [FadeOutTest] 흐려지던 상태를 다시 읽으면 흐른 시간 · 기준 알파를 잇는다 — 이미 흐려진 알파를 기준으로 다시 잡지 않는다 */
SW_TEST_CASE( FadeOutTest, ResumedFadeKeepsItsBase )
{
    FadeOutTestFixture rig( Duration::fromSeconds( 1 ) );
    rig._pSprite->setTint( SRGBColor{ 1.0f, 1.0f, 1.0f, 0.25f } ); // 저장할 때 이미 흐려진 알파
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *rig._pFade, "_currentTimer", 0.5f ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *rig._pFade, "_currentAlpha", 0.5f ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *rig._pFade, "_listBaseAlpha", vector<float32>{ 0.5f } ) );
    rig._pFade->onBeginPlay();
    SW_EXPECT_NEAR( 0.25f, rig._pSprite->getTint()._a, 1.0e-5f );
    rig.tick( 0.25f );
    SW_EXPECT_NEAR( 0.125f, rig._pSprite->getTint()._a, 1.0e-5f );
}

/** @brief [FadeOutTest] 길이 0 은 사라지지 않는다. 흐림을 바깥에서 정하면 바로 스프라이트에 닿고 0..1 로 자른다 */
SW_TEST_CASE( FadeOutTest, ZeroDurationStays )
{
    FadeOutTestFixture         rig( Duration::zero() );
    const GameObjectHandle handle = rig._pObject->getHandle();
    rig._pFade->onBeginPlay();
    rig.tick( 100.0f );
    SW_EXPECT_TRUE( rig._manager.resolveGameObject( handle ) != nullptr );
    SW_EXPECT_NEAR( 0.5f, rig._pSprite->getTint()._a, 1.0e-5f );
    rig._pFade->setCurrentAlpha( 4.0f );
    SW_EXPECT_NEAR( 0.5f, rig._pSprite->getTint()._a, 1.0e-5f );
    rig._pFade->setCurrentAlpha( 0.5f );
    SW_EXPECT_NEAR( 0.25f, rig._pSprite->getTint()._a, 1.0e-5f );
}

SW_TEST_FILE_END()
