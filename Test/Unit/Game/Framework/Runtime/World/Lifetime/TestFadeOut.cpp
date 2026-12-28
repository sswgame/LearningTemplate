// FadeOutTest — 흐려지다 사라지는 이펙트: 스프라이트의 처음 알파를 기준으로 흐려지고, 다시 읽은 상태는 이어 가며, 길이가 0 이면 남는다(nogpu).
#include "pch.h"

#include "Core/Base/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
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

        /** @brief 씬을 한 프레임 돌립니다. 삭제는 틱 뒤 작업이라 `onTick` 만 불러서는 서지 않는다. */
        void tick( float32 deltaTime ) { _manager.update( GameSeconds{ deltaTime } ); }
    };
} // namespace

/** @brief [FadeOutTest] 반투명 스프라이트는 그 알파에서 0 으로 흐려지고, 길이에 닿는 걸음에 오브젝트가 사라진다 */
SW_TEST_CASE( FadeOutTest, FadesFromTheAuthoredAlphaThenDestroys )
{
    FadeOutTestFixture         fixture( Duration::fromSeconds( 1 ) );
    const GameObjectHandle handle = fixture._pObject->getHandle();
    fixture._manager.beginPlay();
    SW_EXPECT_NEAR( 0.5f, fixture._pSprite->getTint()._a, 1.0e-5f );
    fixture.tick( 0.5f );
    SW_EXPECT_NEAR( 0.25f, fixture._pSprite->getTint()._a, 1.0e-5f );
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( handle ) != nullptr );
    fixture.tick( 0.5f );
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( handle ) == nullptr );
}

/** @brief [FadeOutTest] 흐려지던 상태를 다시 읽으면 흐른 시간 · 기준 알파를 잇는다 — 이미 흐려진 알파를 기준으로 다시 잡지 않는다 */
SW_TEST_CASE( FadeOutTest, ResumedFadeKeepsItsBase )
{
    FadeOutTestFixture fixture( Duration::fromSeconds( 1 ) );
    fixture._pSprite->setTint( SRGBColor{ 1.0f, 1.0f, 1.0f, 0.25f } ); // 저장할 때 이미 흐려진 알파
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *fixture._pFade, "_currentTimer", 0.5f ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *fixture._pFade, "_currentAlpha", 0.5f ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *fixture._pFade, "_baseAlphaList", vector<float32>{ 0.5f } ) );
    fixture._manager.beginPlay();
    SW_EXPECT_NEAR( 0.25f, fixture._pSprite->getTint()._a, 1.0e-5f );
    fixture.tick( 0.25f );
    SW_EXPECT_NEAR( 0.125f, fixture._pSprite->getTint()._a, 1.0e-5f );
}

/** @brief [FadeOutTest] 길이 0 은 사라지지 않는다. 흐림을 바깥에서 정하면 바로 스프라이트에 닿고 0..1 로 자른다 */
SW_TEST_CASE( FadeOutTest, ZeroDurationStays )
{
    FadeOutTestFixture         fixture( Duration::zero() );
    const GameObjectHandle handle = fixture._pObject->getHandle();
    fixture._manager.beginPlay();
    fixture.tick( 100.0f );
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( handle ) != nullptr );
    SW_EXPECT_NEAR( 0.5f, fixture._pSprite->getTint()._a, 1.0e-5f );
    fixture._pFade->setCurrentAlpha( 4.0f );
    SW_EXPECT_NEAR( 0.5f, fixture._pSprite->getTint()._a, 1.0e-5f );
    fixture._pFade->setCurrentAlpha( 0.5f );
    SW_EXPECT_NEAR( 0.25f, fixture._pSprite->getTint()._a, 1.0e-5f );
}

SW_TEST_FILE_END()
