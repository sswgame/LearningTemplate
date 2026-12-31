#include "pch.h"

#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderTargetRegistrySubsystem )

using namespace sw;

/**
 * @brief [RenderTargetRegistryTest] 공개한 핸들만 `isPublished` 이고, 목록을 비우거나 갈아 끼우면 옛 핸들은 아니다
 * @details 창 크기가 바뀌면 트랜지언트를 놓기 전에 목록을 먼저 비운다. 렌더 스레드는 이것으로 UI 가 요청한 죽은 핸들을 읽기 전에 걸러,
 *          Vulkan 에서 `submitTextureReadback: texture … or the device is not usable` 오류가 나지 않게 한다.
 */
SW_TEST_CASE( RenderTargetRegistryTest, OnlyPublishedHandlesAreReadable )
{
    RenderTargetRegistrySubsystem registry;
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 7 } ) );

    vector<RenderTargetInfo> listTarget;
    RenderTargetInfo&        color = listTarget.emplace_back();
    color._name                    = "SceneColor";
    color._texture                 = RHITextureHandle{ 7 };
    RenderTargetInfo& depth        = listTarget.emplace_back();
    depth._name                    = "SceneDepth";
    depth._texture                 = RHITextureHandle{ 9 };
    registry.publish( listTarget );
    SW_EXPECT_TRUE( registry.isPublished( RHITextureHandle{ 7 } ) );
    SW_EXPECT_TRUE( registry.isPublished( RHITextureHandle{ 9 } ) );
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 8 } ) );

    // 크기가 바뀐 뒤 새 핸들로 다시 공개하면 옛 핸들은 죽은 것이다.
    listTarget[0]._texture = RHITextureHandle{ 11 };
    registry.publish( listTarget );
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 7 } ) );
    SW_EXPECT_TRUE( registry.isPublished( RHITextureHandle{ 11 } ) );

    registry.clear();
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 11 } ) );
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 9 } ) );
}

/**
 * @brief [RenderTargetRegistryTest] 읽기 요청은 요청 뒤에 프레임이 시작해야 나오고, 보는 첨부의 이름은 알리기를 멈추면 풀린다
 * @details 톤맵이 주 출력에 바로 그리는 프레임은 목록의 첨부를 쓰지 않는다. 창이 알린 이름을 받은 프레임이 그 첨부를 쓴 뒤에만 읽어야 쓰인 적 없는 메모리를 복사하지 않는다.
 */
SW_TEST_CASE( RenderTargetRegistryTest, ReadbackWaitsForAFrameThatKeepsTheExtractedTarget )
{
    RenderTargetRegistrySubsystem registry;
    SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string{} );

    registry.setExtractedTarget( "TonemapColor" );
    const uint32     serial = registry.requestReadback( RHITextureHandle{ 7 }, 0 );
    RHITextureHandle texture;
    uint32           mip         = 0;
    uint32           takenSerial = 0;
    SW_EXPECT_FALSE( registry.takeReadbackRequest( texture, mip, takenSerial ) );

    SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string( "TonemapColor" ) );
    SW_REQUIRE_TRUE( registry.takeReadbackRequest( texture, mip, takenSerial ) );
    SW_EXPECT_EQUAL( serial, takenSerial );

    for ( uint32 frame = 1; frame < RenderTargetRegistrySubsystem::kExtractedTargetFrames; ++frame )
    {
        SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string( "TonemapColor" ) );
    }
    SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string{} );
}

/**
 * @brief [RenderTargetRegistryTest] 창 둘이 낸 읽기 요청은 온 차례대로 처리되고 저마다 제 번호의 결과를 받으며, 찾아가지 않은 결과는 버려진다
 * @details 렌더 타깃 창과 씬 뷰의 픽셀 값이 함께 읽는다. 요청 · 결과가 한 칸이면 뒤 요청이 앞 요청을 덮어 앞 창이 끝없이 기다린다.
 */
SW_TEST_CASE( RenderTargetRegistryTest, EveryReaderGetsItsOwnReadback )
{
    RenderTargetRegistrySubsystem registry;
    const uint32                  firstSerial  = registry.requestReadback( RHITextureHandle{ 7 }, 0 );
    const uint32                  secondSerial = registry.requestReadback( RHITextureHandle{ 9 }, 1 );
    SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string{} );

    RenderTargetReadback received;
    for ( const uint32 expectedSerial : { firstSerial, secondSerial } )
    {
        RenderTargetReadback readback;
        SW_REQUIRE_TRUE( registry.takeReadbackRequest( readback._texture, readback._mip, readback._serial ) );
        SW_EXPECT_EQUAL( expectedSerial, readback._serial );
        SW_EXPECT_TRUE( registry.takeReadback( expectedSerial, received ) == AsyncLoadState::Pending );
        registry.publishReadback( std::move( readback ) );
    }

    SW_REQUIRE_TRUE( registry.takeReadback( firstSerial, received ) == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( received._texture == RHITextureHandle{ 7 } );
    SW_EXPECT_TRUE( registry.takeReadback( firstSerial, received ) == AsyncLoadState::Failed );

    for ( uint32 frame = 0; frame < RenderTargetRegistrySubsystem::kExtractedTargetFrames; ++frame )
    {
        SW_EXPECT_TRUE( registry.beginFrame()._extractedTarget == hashed_string{} );
    }
    SW_EXPECT_TRUE( registry.takeReadback( secondSerial, received ) == AsyncLoadState::Failed );
}

/** @brief [RenderTargetRegistryTest] 패스 사본은 첨부 목록 뒤에 이어지고 첨부를 놓아도 남으며, 이름에서 첨부와 패스를 되찾는다 */
SW_TEST_CASE( RenderTargetRegistryTest, PassCapturesFollowTheAttachments )
{
    RenderTargetRegistrySubsystem registry;
    vector<RenderTargetInfo>      listTarget( 1 );
    listTarget[0]._name    = "GBufferNormal";
    listTarget[0]._texture = RHITextureHandle{ 7 };
    vector<RenderTargetInfo> listCapture( 1 );
    listCapture[0]._name    = RenderTargetRegistrySubsystem::CaptureName{ "GBufferNormal", "GBuffer" }.makeText();
    listCapture[0]._texture = RHITextureHandle{ 9 };
    registry.publish( listTarget, { "GBuffer" } );
    registry.publishCaptures( listCapture );

    vector<RenderTargetInfo> listShown;
    registry.snapshot( listShown );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listShown.size() ) );
    const RenderTargetRegistrySubsystem::CaptureName name = RenderTargetRegistrySubsystem::CaptureName::parse( listShown[1]._name );
    SW_EXPECT_TRUE( name._attachment == "GBufferNormal" );
    SW_EXPECT_TRUE( name._pass == "GBuffer" );
    SW_EXPECT_TRUE( RenderTargetRegistrySubsystem::CaptureName::parse( listShown[0]._name )._pass.empty() );

    registry.clear();
    SW_EXPECT_FALSE( registry.isPublished( RHITextureHandle{ 7 } ) );
    SW_EXPECT_TRUE( registry.isPublished( RHITextureHandle{ 9 } ) );

    registry.setCapturedPass( "GBuffer" );
    SW_EXPECT_TRUE( registry.getCapturedPass() == "GBuffer" );
    SW_EXPECT_TRUE( registry.beginFrame()._capturedPass == hashed_string( "GBuffer" ) );
}

SW_TEST_FILE_END()
