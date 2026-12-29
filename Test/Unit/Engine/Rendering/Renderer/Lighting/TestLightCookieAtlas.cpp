// LightCookieAtlasTest — 쿠키 아틀라스 렌더 타깃을 못 만든 장치에서는 프레임마다 다시 만들지 않는다.
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/LightCookieAtlas.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"

SW_TEST_FILE_BEGIN( TestLightCookieAtlas )

using namespace sw;
using sw::test::FakeBindlessFactory;

/**
 * @brief [LightCookieAtlasTest] 아틀라스를 못 만들면 같은 장치에서는 다시 시도하지 않는다(장치가 나아져도 `release` 전까지 그대로)
 * @details 변이: 실패를 기억하지 않으면 둘째 프레임에 아틀라스를 다시 만들어 `findAtlas` 가 null 이 아니다.
 */
SW_TEST_CASE( LightCookieAtlasTest, FailedAtlasIsNotRecreatedEveryFrame )
{
    SW_EXPECT_LOG( "Texture.UploadIncomplete" );
    SW_EXPECT_LOG( "LightCookieAtlas.AtlasNotCreated" );
    FakeBindlessFactory    device;
    LightCookieAtlas       atlas;
    vector<GPULightCookie> listCookie;
    listCookie.push_back( GPULightCookie{ 0, hashed_string( "textures/cookie/test.dds" ) } );
    vector<GPULight> listLight( 1 );

    device._finalStatus = AsyncLoadState::Failed;
    atlas.assignCells( &device, listCookie, listLight );
    SW_EXPECT_TRUE( atlas.findAtlas() == nullptr );

    device._finalStatus = AsyncLoadState::Ready;
    atlas.assignCells( &device, listCookie, listLight );
    SW_EXPECT_TRUE( atlas.findAtlas() == nullptr );
    atlas.release( &device );
}

SW_TEST_FILE_END()
