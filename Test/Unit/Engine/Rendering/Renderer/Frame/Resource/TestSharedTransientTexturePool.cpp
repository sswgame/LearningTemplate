/**
 * @file TestSharedTransientTexturePool.cpp
 * @brief 뷰들이 나눠 쓰는 트랜지언트 텍스처 풀입니다 — 다른 뷰는 같은 텍스처를, 같은 뷰는 다른 텍스처를 받고, 마지막 뷰가 돌려줄 때 놓는다(가짜 디바이스).
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Frame/Resource/SharedTransientTexturePool.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

SW_TEST_FILE_BEGIN( TestSharedTransientTexturePool )

using namespace sw;

namespace
{
    /** @struct SharedTransientTexturePoolTestAccess @brief `SharedTransientTexturePool` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SharedTransientTexturePoolTestAccess
    {
        static constexpr const utf8* kListEntryField = "_listEntry";

        static uint32 getLiveCount( const SharedTransientTexturePool& self )
        {
            uint32 count{ 0 };
            for ( const SharedTransientTexturePool::Entry& entry : test::ReflectedFieldRead::readReference<vector<SharedTransientTexturePool::Entry>>( self, kListEntryField ) )
            {
                count += entry._listHolder.empty() ? 0u : 1u;
            }
            return count;
        }
    };
} // namespace

/**
 * @brief [TransientTextureLeasesTest] 다른 뷰는 같은 서술의 텍스처를 나눠 쓰고, 같은 뷰의 두 첨부는 나누지 않으며, 서술이 다르면 새로 만든다
 * @details 변이: 빌린 쪽을 보지 않으면 한 뷰의 두 첨부가 같은 텍스처를 받고, 마지막 뷰를 세지 않으면 첫 반납에서 텍스처가 사라진다.
 */
SW_TEST_CASE( TransientTextureLeasesTest, ViewsShareButOneViewDoesNotAlias )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    SharedTransientTexturePool sharedPool;
    const RHITextureDesc   desc = RHITextureDesc::makeColorTarget( 64, 32, RHIFormat::R16G16B16A16_FLOAT );
    const uint32 viewA{ 0 };
    const uint32 viewB{ 0 };

    const uint32 first  = sharedPool.allocate( device, desc, &viewA, "A0" );
    const uint32 second = sharedPool.allocate( device, desc, &viewA, "A1" );
    SW_EXPECT_TRUE( first != second );
    SW_EXPECT_EQUAL( first, sharedPool.allocate( device, desc, &viewB, "B0" ) );
    RHITextureDesc other = desc;
    other._height        = 64;
    SW_EXPECT_TRUE( sharedPool.allocate( device, other, &viewB, "B1" ) != second );
    SW_EXPECT_EQUAL( 3u, SharedTransientTexturePoolTestAccess::getLiveCount( sharedPool ) );

    sharedPool.release( &device, first, &viewA );
    SW_EXPECT_TRUE( sharedPool.get( first ).isValid() ); // 뷰 B 가 아직 쓴다
    sharedPool.release( &device, first, &viewB );
    SW_EXPECT_FALSE( sharedPool.get( first ).isValid() );
    SW_EXPECT_EQUAL( 2u, SharedTransientTexturePoolTestAccess::getLiveCount( sharedPool ) );
}

/**
 * @brief [TransientTextureLeasesTest] 지난 프레임 내용을 잇는 첨부(`Load`)는 빌려도 된다고 받아도 뷰끼리 나누지 않는다
 * @details 앨리어싱 계획 · 쉰 첨부 놓기와 같은 판정(`RHIAttachmentOps::usesPreviousFrameContent`)을 본다. 나누면 같은 크기의 추가 뷰 둘(CCTV · 분할 화면)이
 *          서로의 그림을 다음 프레임에 이어 그린다.
 */
SW_TEST_CASE( TransientTextureLeasesTest, LoadAttachmentsAreNotSharedBetweenViews )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    SharedTransientTexturePool  sharedPool;
    TransientAttachmentPool viewA;
    TransientAttachmentPool viewB;
    viewA.setSharedPool( &sharedPool );
    viewB.setSharedPool( &sharedPool );
    viewA.setSize( 64, 32, 64, 32 );
    viewB.setSize( 64, 32, 64, 32 );

    RHIAttachmentOps clear{};
    RHIAttachmentOps load{};
    load._loadOp = RHIRenderPassLoadOp::Load;
    const hashed_string bloom( "Bloom" );
    const hashed_string trail( "TrailColor" );
    for ( TransientAttachmentPool* pPool : { &viewA, &viewB } )
    {
        SW_REQUIRE_TRUE( pPool->allocate( &device, bloom, RHIFormat::R16G16B16A16_FLOAT, false, clear, RenderResolutionSpace::Render, 1, false, true ) );
        SW_REQUIRE_TRUE( pPool->allocate( &device, trail, RHIFormat::R16G16B16A16_FLOAT, false, load, RenderResolutionSpace::Render, 1, false, true ) );
    }
    SW_EXPECT_TRUE( viewA.findTexture( bloom ) == viewB.findTexture( bloom ) ); // 그래프 안에서만 사는 첨부는 나눈다
    SW_EXPECT_TRUE( viewA.findTexture( trail ) != viewB.findTexture( trail ) );

    viewA.release( &device );
    viewB.release( &device );
}

/**
 * @brief [TransientTextureLeasesTest] 멀티샘플 첨부는 SRV 없이 서고, 단일 샘플 첨부와 텍스처를 나누지 않는다
 * @details 변이: 나눠 쓰기 비교(`isSameDesc`)가 샘플 수를 보지 않으면 다른 뷰의 단일 샘플 첨부가 멀티샘플 텍스처를 받아 첫 단언이, SRV 를 걸면 등록 거절 로그가 나 진다.
 */
SW_TEST_CASE( TransientTextureLeasesTest, MultisampleAttachmentHasNoShaderViewAndIsNotShared )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    SharedTransientTexturePool sharedPool;
    RHITextureDesc             single = RHITextureDesc::makeColorTarget( 64, 32, RHIFormat::R16G16B16A16_FLOAT );
    single._bIsShaderResource         = SW_FALSE;
    RHITextureDesc multisample        = single;
    multisample._sampleCount          = kMultisampleCount;
    const uint32 viewA{ 0 };
    const uint32 viewB{ 0 };
    const uint32 singleIndex = sharedPool.allocate( device, single, &viewA, "Single" );
    SW_EXPECT_TRUE( singleIndex != sharedPool.allocate( device, multisample, &viewB, "Multisample" ) );

    TransientAttachmentPool pool;
    pool.setSize( 64, 32, 64, 32 );
    RHIAttachmentOps ops{};
    ops._sampleCount = kMultisampleCount;
    const hashed_string color( "SceneColorMultisample" );
    SW_REQUIRE_TRUE( pool.allocate( &device, color, RHIFormat::R16G16B16A16_FLOAT, false, ops, RenderResolutionSpace::Render, 1, false, false ) );
    const TransientAttachmentPool::Attachment attachment = pool.find( color );
    SW_EXPECT_TRUE( attachment._texture != nullptr );
    SW_EXPECT_TRUE( attachment._srv == kInvalidDescriptorIndex );
    SW_EXPECT_FALSE( attachment.isShaderReadable() );
    pool.release( &device );
}

/**
 * @brief [TransientTextureLeasesTest] 한 렌더 패스 묶음 안에서만 쓰는 첨부는 SRV 없는 메모리 없는 텍스처로 선다
 * @details 변이: SRV 를 걸면(Vulkan 에서 SAMPLED 없는 이미지를 디스크립터에 쓴다) 진다.
 */
SW_TEST_CASE( TransientTextureLeasesTest, MemorylessAttachmentHasNoShaderView )
{
    test::FakeRHIDevice device;
    device._nextTexture = 1;
    TransientAttachmentPool pool;
    pool.setSize( 64, 32, 64, 32 );
    const hashed_string local( "OutlineMask" );
    SW_REQUIRE_TRUE( pool.allocateMemoryless( &device, local, RHIFormat::R8G8B8A8_UNORM, false, RHIAttachmentOps{}, RenderResolutionSpace::Render, 2 ) );
    const TransientAttachmentPool::Attachment attachment = pool.find( local );
    SW_EXPECT_TRUE( attachment._texture != nullptr );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( attachment._bMemoryless ) );
    SW_EXPECT_TRUE( attachment._srv == kInvalidDescriptorIndex );
    SW_EXPECT_EQUAL( 32u, attachment._width ); // 크기는 보통 첨부와 같은 규칙(나눗수)이다
    pool.release( &device );
    for ( const utf8* pStep : device._listReleaseStep )
    {
        SW_EXPECT_TRUE( string_view( pStep ) != "srv" ); // 놓을 SRV 가 없다
    }
}

SW_TEST_FILE_END()
