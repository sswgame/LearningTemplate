// CullSlotsTest — 컬링 슬롯 번호: 더한 차례대로 이어지고 값이 번호와 함께 적힌다, 빛이 나가도 슬롯 수가 줄지 않는다, 상수 버퍼를 만들지 못하면 합친 칸으로 돌아간다. 가짜 디바이스로 돈다.
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Renderer/Frame/View/CullSlots.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestCullSlots )

using namespace sw;

namespace
{
    constexpr uint32 kSharedSlot = 1u; // 주 시점의 합친 그림자 칸

    struct CullSlotsTestUtil
    {
        static ShadowTileDraw makeTile( uint32 lightingChannels )
        {
            ShadowTileDraw tile;
            tile._lightingChannels = lightingChannels;
            return tile;
        }
        static ViewShadowData makeTwoCascades()
        {
            ViewShadowData shadow;
            shadow._arrCascadeTile[0] = makeTile( 1u );
            shadow._arrCascadeTile[1] = makeTile( 2u );
            shadow._cascadeCount      = 2;
            shadow._bValid            = SW_TRUE;
            return shadow;
        }
        /** @brief 새 프레임을 열고 주 시점의 두 슬롯(0 · 1)을 더합니다. */
        static void beginFrameWithMainView( CullSlots& inoutSlots )
        {
            inoutSlots.beginFrame();
            inoutSlots.add( GPUCullSlotVisibility{} );
            inoutSlots.add( GPUCullSlotVisibility::makeShadow( 7u ) );
        }
    };
    using Util = CullSlotsTestUtil;
} // namespace

/**
 * @brief [CullSlotsTest] 번호는 더한 차례(뷰 → 캐스케이드 → 점광 · 스폿 → 그 뒤)로 이어지고, 상한을 넘은 타일은 합친 칸을 쓴다
 * @details 변이: 구간의 시작을 더한 뒤에 재면 캐스케이드 슬롯이 다음 타일의 값을 읽는다.
 */
SW_TEST_CASE( CullSlotsTest, NumbersFollowTheOrderSlotsWereAdded )
{
    test::FakeRHIDevice          device;
    const vector<ShadowTileDraw> listTile = { Util::makeTile( 4u ), Util::makeTile( 8u ), Util::makeTile( 16u ) };
    CullSlots                    slots;
    Util::beginFrameWithMainView( slots );
    slots.addCascades( device, Util::makeTwoCascades() );
    slots.addLocalShadows( device, listTile, 2u );
    const uint32 lastSlot = slots.add( GPUCullSlotVisibility{} );

    SW_EXPECT_EQUAL( 2u, slots.getCascades().select( 0u, kSharedSlot ) );
    SW_EXPECT_EQUAL( 3u, slots.getCascades().select( 1u, kSharedSlot ) );
    SW_EXPECT_EQUAL( 4u, slots.getLocalShadows().select( 0u, kSharedSlot ) );
    SW_EXPECT_EQUAL( 5u, slots.getLocalShadows().select( 1u, kSharedSlot ) );
    SW_EXPECT_EQUAL( kSharedSlot, slots.getLocalShadows().select( 2u, kSharedSlot ) );
    SW_EXPECT_TRUE( slots.hasSharedLocalTile() );
    SW_EXPECT_EQUAL( 6u, lastSlot );

    SW_REQUIRE_TRUE( slots.getVisibility().size() == 7u );
    SW_EXPECT_TRUE( slots.getVisibility()[3] == GPUCullSlotVisibility::makeShadow( 2u ) );
    SW_EXPECT_TRUE( slots.getVisibility()[4] == GPUCullSlotVisibility::makeShadow( 4u ) );
    SW_EXPECT_TRUE( slots.getVisibility()[5] == GPUCullSlotVisibility::makeShadow( 8u ) );
    slots.release( &device );
}

/** @brief [CullSlotsTest] 점광 · 스폿이 나가도 잡아 둔 슬롯 수를 지킨다(바뀌면 GPU 장면을 통째로 다시 올린다). 상한이 줄면 줄인다 */
SW_TEST_CASE( CullSlotsTest, LocalShadowSlotsStayReservedWhenLightsLeave )
{
    test::FakeRHIDevice device;
    CullSlots           slots;
    Util::beginFrameWithMainView( slots );
    slots.addLocalShadows( device, vector<ShadowTileDraw>{ Util::makeTile( 4u ), Util::makeTile( 8u ) }, 4u );
    SW_EXPECT_FALSE( slots.hasSharedLocalTile() );
    SW_EXPECT_TRUE( slots.getVisibility().size() == 4u );

    Util::beginFrameWithMainView( slots );
    slots.addLocalShadows( device, vector<ShadowTileDraw>{ Util::makeTile( 4u ) }, 4u );
    SW_REQUIRE_TRUE( slots.getVisibility().size() == 4u );
    SW_EXPECT_EQUAL( 1u, slots.getLocalShadows()._count );
    SW_EXPECT_TRUE( slots.getVisibility()[3] == GPUCullSlotVisibility{} ); // 타일이 없는 칸은 지난 타일의 채널을 남기지 않는다
    SW_EXPECT_EQUAL( 0u, slots.getCascades()._count );

    Util::beginFrameWithMainView( slots );
    slots.addLocalShadows( device, vector<ShadowTileDraw>{ Util::makeTile( 4u ) }, 1u );
    SW_EXPECT_TRUE( slots.getVisibility().size() == 3u );
    slots.release( &device );
    SW_EXPECT_TRUE( device._listLiveConstantBuffer.empty() );
}

/** @brief [CullSlotsTest] 컬링 상수 버퍼를 만들지 못한 프레임은 캐스케이드도 점광 · 스폿 타일도 합친 칸이다 */
SW_TEST_CASE( CullSlotsTest, FailedConstantsFallBackToTheSharedSlot )
{
    SW_EXPECT_LOG( "RHI.BufferOverDeviceLimit" );
    SW_EXPECT_LOG( "FrameRenderer.FailedCreateCullConstant" );
    SW_EXPECT_LOG( "FrameRenderer.FailedCreateLocalShadowCullConstant" );
    test::FakeRHIDevice device;
    RHICapabilities     capabilities{};
    capabilities._limits._maxConstantBufferBytes = 16; // 컬링 상수보다 작다
    device.bindResourceFront( RHIBackend{}, capabilities );
    CullSlots slots;
    Util::beginFrameWithMainView( slots );
    slots.addCascades( device, Util::makeTwoCascades() );
    slots.addLocalShadows( device, vector<ShadowTileDraw>{ Util::makeTile( 4u ) }, 4u );
    SW_EXPECT_EQUAL( kSharedSlot, slots.getCascades().select( 0u, kSharedSlot ) );
    SW_EXPECT_EQUAL( kSharedSlot, slots.getLocalShadows().select( 0u, kSharedSlot ) );
    SW_EXPECT_TRUE( slots.hasSharedLocalTile() );
    slots.release( &device );
}

SW_TEST_FILE_END()
