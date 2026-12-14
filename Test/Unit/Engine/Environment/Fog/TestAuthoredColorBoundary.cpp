// AuthoredColorBoundaryTest — 적은 sRGB 색이 셰이더로 가는 경계에서 한 번 선형으로 풀리는지 본다(nogpu).
// `SRGBColor` 칸은 형식이 변환을 강제한다(`toLinear`). 아직 float4 · float3 로 남은 칸은 형식이 막지 못해 경계마다 여기에 사례를 하나씩 둔다.
// Environment 층이라 아래 층(Visual) 경계도 함께 본다.
#include "pch.h"

#include "Engine/Environment/Fog/LocalFogVolumeComponent.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Visual/2D/SpriteComponent.h"
#include "Engine/Visual/Component/DecalComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAuthoredColorBoundary )

using namespace sw;

namespace
{
    struct AuthoredColorBoundaryTestUtil
    {
        static constexpr float32 kHalfDecoded = 0.21404f; ///< sRGB 0.5 의 선형 값
        static constexpr float32 kTolerance   = 1.0e-4f;

        /** @brief 데이터가 정하는 칸(비공개 PROPERTY)을 씬 파일을 읽은 것처럼 씁니다. */
        template <typename TComponent, typename T>
        static void write( TComponent& component, const utf8* pName, const T& value )
        {
            const PropertyInfo* pProperty = TComponent::StaticType()->findProperty( hashed_string( pName ) );
            SW_REQUIRE_NOT_NULL( pProperty );
            *static_cast<T*>( pProperty->getRawPointer( static_cast<void*>( &component ) ) ) = value;
        }
    };
} // namespace

/** @brief [AuthoredColorBoundaryTest] 스프라이트 틴트는 GPU 인스턴스 색(`InstanceSpriteFrame`)으로 갈 때 RGB 만 풀리고 알파는 그대로다 */
SW_TEST_CASE( AuthoredColorBoundaryTest, SpriteTintIsDecodedIntoTheInstanceFrame )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sprite" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SpriteComponent* pSprite = pObject->addComponent<SpriteComponent>();
    SW_REQUIRE_NOT_NULL( pSprite );
    pSprite->setMaterialPath( "guid:2d6b17dccbd87a37e0f38e354af67a31" ); // 스프라이트 머티리얼은 필수 칸이다(sprite2d.material)
    pSprite->setTint( SRGBColor{ 0.5f, 0.5f, 1.0f, 0.5f } );

    const float4& tint = pSprite->getSpriteFrame()._tint;
    SW_EXPECT_NEAR( AuthoredColorBoundaryTestUtil::kHalfDecoded, tint._x, AuthoredColorBoundaryTestUtil::kTolerance );
    SW_EXPECT_NEAR( 1.0f, tint._z, AuthoredColorBoundaryTestUtil::kTolerance );
    SW_EXPECT_NEAR( 0.5f, tint._w, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, pSprite->getTint()._r, 1.0e-6f ); // 적은 값은 그대로 남는다(편집기 · 페이드가 읽는 값)
}

/** @brief [AuthoredColorBoundaryTest] 리플렉션은 `SRGBColor` 칸을 XML 의 `r,g,b,a` 로 적은 값 그대로 읽고, 선형 값은 `toLinear` 로만 나온다(지형 레이어 색) */
SW_TEST_CASE( AuthoredColorBoundaryTest, SrgbColorPropertyReadsFromXML )
{
    TerrainLayer layer;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDescFromDetachedText( "<TerrainLayer _name=\"Grass\" _color=\"0.5,0.25,1,0.75\" />", "srgbcolor", layer ) );
    SW_EXPECT_TRUE( layer._color == SRGBColor( 0.5f, 0.25f, 1.0f, 0.75f ) );
    SW_EXPECT_NEAR( AuthoredColorBoundaryTestUtil::kHalfDecoded, layer._color.toLinear()._x, AuthoredColorBoundaryTestUtil::kTolerance );
    SW_EXPECT_NEAR( 0.75f, layer._color.toLinear()._w, 1.0e-6f );
}

/** @brief [AuthoredColorBoundaryTest] 데칼 색 · 국소 안개 색은 그리기 자료로 갈 때 풀린다 */
SW_TEST_CASE( AuthoredColorBoundaryTest, DecalAndLocalFogDrawDataAreDecoded )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Decal" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    DecalComponent* pDecal = pObject->addComponent<DecalComponent>();
    SW_REQUIRE_NOT_NULL( pDecal );
    AuthoredColorBoundaryTestUtil::write( *pDecal, "_color", SRGBColor{ 0.5f, 0.5f, 0.5f, 0.75f } );
    DecalDrawData decal;
    pDecal->writeDrawData( decal );
    SW_EXPECT_NEAR( AuthoredColorBoundaryTestUtil::kHalfDecoded, decal._color._y, AuthoredColorBoundaryTestUtil::kTolerance );
    SW_EXPECT_NEAR( 0.75f, decal._color._w, 1.0e-6f );

    GameObject* pFogObject = manager.createGameObject( hashed_string( "Fog" ) );
    SW_REQUIRE_NOT_NULL( pFogObject );
    LocalFogVolumeComponent* pFog = pFogObject->addComponent<LocalFogVolumeComponent>();
    SW_REQUIRE_NOT_NULL( pFog );
    AuthoredColorBoundaryTestUtil::write( *pFog, "_color", SRGBColor{ 0.5f, 0.5f, 0.5f } );
    LocalFogVolumeDrawData fog;
    pFog->writeDrawData( fog );
    SW_EXPECT_NEAR( AuthoredColorBoundaryTestUtil::kHalfDecoded, fog._color._x, AuthoredColorBoundaryTestUtil::kTolerance );
}

SW_TEST_FILE_END()
