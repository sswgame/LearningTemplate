/**
 * @file TestGPUInstanceFlags.cpp
 * @brief 인스턴스 플래그(`GPUInstance::Flag` · 조명 채널 · 레이어 비트)의 배치와 컬링 행 판정입니다. 판정 식은 gpu_cull.hlsl 과 같다(`GPUInstance::isVisibleInView`).
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Visual/2D/SpriteInstanceBatch.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestGPUInstanceFlags )

using namespace sw;

namespace
{
    /** @struct SpriteInstanceBatchTestAccess @brief `SpriteInstanceBatch` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SpriteInstanceBatchTestAccess
    {
        static constexpr const utf8* kBatchField = "_batch";

        static const MeshInstanceBatch* getBatch( const SpriteInstanceBatch& self ) { return test::ReflectedFieldRead::readReference<unique_ptr<MeshInstanceBatch>>( self, kBatchField ).get(); }
    };

    struct GPUInstanceFlagsTestUtil
    {
        static constexpr uint32 kAllLayerBits = GPUInstance::makeViewLayerBits( 0xFFFFFFFFu );
    };
    using Util = GPUInstanceFlagsTestUtil;
} // namespace

/**
 * @brief [GPUInstanceFlagsTest] 빈 칸 · 패스 비트, 조명 채널 비트, 레이어 비트는 서로 겹치지 않고, 기본값은 모든 패스 + 채널 0 + 레이어 0 이다
 * @details 변이: 패스 비트 하나를 채널 · 레이어 자리(4 이상)로 옮기면 마스크가 그 패스를 켜고 끈다. 기본값에서 그림자 비트를 빼면 기존 장면의 그림자가 모두 사라진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, BitLayoutKeepsPassesBelowLayers )
{
    const uint32 empty       = static_cast<uint32>( GPUInstance::Flag::Empty );
    const uint32 main        = static_cast<uint32>( GPUInstance::Flag::MainPass );
    const uint32 shadow      = static_cast<uint32>( GPUInstance::Flag::Shadow );
    const uint32 capture     = static_cast<uint32>( GPUInstance::Flag::Capture );
    const uint32 channelBits = GPUInstance::makeLightingChannelBits( 0xFFFFFFFFu );
    SW_EXPECT_EQUAL( 0u, empty & main );
    SW_EXPECT_EQUAL( 0u, ( empty | main ) & ( shadow | capture ) );
    SW_EXPECT_EQUAL( 0u, shadow & capture );
    SW_EXPECT_EQUAL( 0u, ( empty | GPUInstance::kPassMask ) & Util::kAllLayerBits );
    SW_EXPECT_EQUAL( 0u, ( empty | GPUInstance::kPassMask ) & channelBits );
    SW_EXPECT_EQUAL( 0u, channelBits & Util::kAllLayerBits );
    SW_EXPECT_TRUE( ( empty | GPUInstance::kPassMask ) < ( 1u << GPUInstance::kChannelShift ) );
    SW_EXPECT_EQUAL( 32u, GPUInstance::kLayerShift + GPUInstance::kLayerCount );              // 레이어가 단어의 남은 비트를 다 쓴다
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags, GPUInstance::makeFlags( true, true, true, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask ) );
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags, GPUInstance{}._instanceFlags );
    // 레이어 수 밖의 비트는 버린다 — 패스 비트 자리로 넘치지 않는다(민 뒤 32 비트를 넘는 비트는 사라진다).
    SW_EXPECT_EQUAL( GPUInstance::makeFlags( false, false, false, GPUInstance::kAllLayers, shaderslot::kLightingChannelDefaultMask ), GPUInstance::makeFlags( false, false, false, 0xFFFFFFFFu, shaderslot::kLightingChannelDefaultMask ) );
    SW_EXPECT_EQUAL( 0u, GPUInstance::makeFlags( false, false, false, 0xFFFFFFFFu, shaderslot::kLightingChannelDefaultMask ) & ( empty | GPUInstance::kPassMask ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 패스 · 레이어 값의 기본은 인스턴스 기본 플래그와 같고, 칸마다 제 비트 하나만 끈다
 * @details 변이: 기본 레이어를 0 으로 두면 모든 메시 · 배치가 어느 뷰에도 보이지 않는다. 그림자 칸을 캡처 비트로 옮기면 그림자를 끈 지형이 CCTV 에서 사라진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, RenderFlagsMapToInstanceBits )
{
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags, GPUSceneBuilder::makeInstanceFlags( PrimitiveRenderFlags{} ) );
    PrimitiveRenderFlags noShadow{};
    noShadow._bCastShadow = false;
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags & ~static_cast<uint32>( GPUInstance::Flag::Shadow ), GPUSceneBuilder::makeInstanceFlags( noShadow ) );
    PrimitiveRenderFlags shadowOnly{};
    shadowOnly._bRenderInMainPass = false;
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags & ~static_cast<uint32>( GPUInstance::Flag::MainPass ), GPUSceneBuilder::makeInstanceFlags( shadowOnly ) );
    PrimitiveRenderFlags noCapture{};
    noCapture._bRenderInCapture = false;
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags & ~static_cast<uint32>( GPUInstance::Flag::Capture ), GPUSceneBuilder::makeInstanceFlags( noCapture ) );
    PrimitiveRenderFlags layer5{};
    layer5._renderLayerMask = 1u << 5;
    SW_EXPECT_EQUAL( GPUInstance::makeFlags( true, true, true, 1u << 5, shaderslot::kLightingChannelDefaultMask ), GPUSceneBuilder::makeInstanceFlags( layer5 ) );
    PrimitiveRenderFlags channel2{};
    channel2._lightingChannels = 1u << 2;
    SW_EXPECT_EQUAL( GPUInstance::makeFlags( true, true, true, GPUInstance::kDefaultLayerMask, 1u << 2 ), GPUSceneBuilder::makeInstanceFlags( channel2 ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 렌더 레이어와 조명 채널은 다른 칸이다 — 카메라 레이어 5 에만 든 메시도 채널 0 의 빛을 받고 그 빛의 그림자 행에 남는다
 * @details 언리얼 LightingChannels · 유니티 HDRP Light Layers 처럼 카메라 거르기와 빛 거르기를 나눈다. 변이: 받는 쪽 채널을 레이어 비트에서 읽으면(예전 모양) 레이어 4 이상의 메시가
 *          빛 · 그림자를 모두 잃는다. 그림자 행을 레이어 비트로 밀면 채널로 가른 빛의 그림자가 카메라 레이어를 따라간다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, RenderLayersAndLightingChannelsAreSeparateBits )
{
    PrimitiveRenderFlags cameraLayer5{};
    cameraLayer5._renderLayerMask   = 1u << 5;
    const uint32 cameraLayer5Flags  = GPUSceneBuilder::makeInstanceFlags( cameraLayer5 );
    const uint32 channel0ShadowBits = GPUCullSlotVisibility::makeShadow( shaderslot::kLightingChannelDefaultMask ).getViewBits();
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( cameraLayer5Flags, GPUInstance::Flag::Shadow, channel0ShadowBits ) );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( cameraLayer5Flags, GPUInstance::Flag::MainPass, GPUInstance::makeViewLayerBits( 1u ) ) );
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelDefaultMask, ( cameraLayer5Flags >> GPUInstance::kChannelShift ) & shaderslot::kLightingChannelAllMask ); // 셰이더 InstanceData::getLightingChannels

    PrimitiveRenderFlags channel1{};
    channel1._lightingChannels = 1u << 1;
    const uint32 channel1Flags = GPUSceneBuilder::makeInstanceFlags( channel1 );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( channel1Flags, GPUInstance::Flag::MainPass, GPUInstance::makeViewLayerBits( 1u ) ) ); // 카메라 레이어는 그대로
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( channel1Flags, GPUInstance::Flag::Shadow, channel0ShadowBits ) );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( channel1Flags, GPUInstance::Flag::Shadow, GPUCullSlotVisibility::makeShadow( 1u << 1 ).getViewBits() ) );

    // 카메라 행 · 그림자 행은 같은 마스크 값이어도 다른 비트를 본다.
    SW_EXPECT_TRUE( GPUCullSlotVisibility::makeView( GPUInstance::Flag::Shadow, 1u ) != GPUCullSlotVisibility::makeShadow( 1u ) );

    // 채널 밖 비트는 오류를 남기고 버린다. 레이어 · 패스 비트로 넘치지 않는다.
    SW_EXPECT_LOG( "PrimitiveRenderFlags.LightingChannelOutOfRange" );
    PrimitiveRenderFlags outOfRange{};
    outOfRange._lightingChannels = 0x30u;
    SW_EXPECT_EQUAL( GPUInstance::makeFlags( true, true, true, GPUInstance::kDefaultLayerMask, 0u ), GPUSceneBuilder::makeInstanceFlags( outOfRange ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 인스턴스 배치(지형 · 식생 · 물 · 인스턴스 메시)는 주인을 정할 때 받은 패스 · 레이어 값을 들고, 주인이 없으면 기본값이다
 * @details 변이: `setOwnerComponent` 가 값을 버리면 배치 항목이 기본 플래그로 굳어 레이어로 가린 뷰에도 지형이 그려진다(빌더는 `getRenderFlags` 하나로 읽는다).
 */
SW_TEST_CASE( GPUInstanceFlagsTest, InstanceBatchCarriesOwnerRenderFlags )
{
    MeshInstanceBatch batch{ nullptr, nullptr, nullptr, 2u, ProcessorType::CPU };
    SW_EXPECT_TRUE( batch.getRenderFlags() == PrimitiveRenderFlags{} );
    PrimitiveRenderFlags hidden{};
    hidden._bCastShadow     = false;
    hidden._renderLayerMask = 1u << 3;
    batch.setOwnerComponent( nullptr, hidden );
    SW_EXPECT_TRUE( batch.getRenderFlags() == hidden );
    SW_EXPECT_EQUAL( GPUInstance::makeFlags( true, false, true, 1u << 3, shaderslot::kLightingChannelDefaultMask ), GPUSceneBuilder::makeInstanceFlags( batch.getRenderFlags() ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 스프라이트 배치(타일맵 · 레터박스 띠)는 만들기 전에 받은 주인의 값을 만든 배치에 싣고, 뒤에 바꾼 값도 지금 배치에 싣는다
 * @details 변이: `initialize` 가 기본값을 넘기면 레이어를 고른 타일맵이 모든 뷰에 그려진다. 세터가 값을 들고만 있으면 인스펙터에서 바꾼 값이 다음 다시 짓기까지 늦는다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, SpriteBatchCarriesOwnerRenderFlags )
{
    SW_EXPECT_LOG( "MaterialCache.MaterialMissing" ); // 가짜 guid 라 머티리얼을 못 찾는다
    GameObjectManager    manager;
    PrimitiveRenderFlags layer2{};
    layer2._bCastShadow     = false;
    layer2._renderLayerMask = 1u << 2;
    SpriteInstanceBatch sprites;
    sprites.setOwnerComponent( nullptr, layer2 );
    SW_REQUIRE_TRUE( sprites.initialize( manager, {}, 2u, "guid:2d6b17dccbd87a37e0f38e354af67a31" ) ); // 에셋 매니저가 없어 잡지 않는다 — 빈 값만 아니면 된다
    SW_REQUIRE_NOT_NULL( SpriteInstanceBatchTestAccess::getBatch( sprites ) );
    SW_EXPECT_TRUE( SpriteInstanceBatchTestAccess::getBatch( sprites )->getRenderFlags() == layer2 );

    PrimitiveRenderFlags noCapture{};
    noCapture._bRenderInCapture = false;
    sprites.setOwnerComponent( nullptr, noCapture );
    SW_EXPECT_TRUE( SpriteInstanceBatchTestAccess::getBatch( sprites )->getRenderFlags() == noCapture );
    sprites.shutdown();
}

/**
 * @brief [GPUInstanceFlagsTest] 입자 그리기는 메시 인스턴스와 같은 플래그 꼴을 들고, 뷰 컬링 슬롯의 판정으로 캡처 · 레이어에서 빠진다
 * @details 입자 패스(`VFXParticleRenderer::drawBatches`)가 이 판정으로 방출기를 건너뛴다. 변이: 기본값이 인스턴스 기본과 다르면 손대지 않은 효과가 사라지고,
 *          판정이 패스 비트를 보지 않으면 캡처를 끈 효과가 CCTV 에 그려진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, ParticleBatchFlagsFollowTheViewSlot )
{
    SW_EXPECT_EQUAL( GPUInstance::kDefaultFlags, GPUParticleBatch{}._instanceFlags );
    PrimitiveRenderFlags hidden{};
    hidden._bRenderInCapture = false;
    hidden._renderLayerMask  = 1u << 3;
    GPUParticleBatch batch{};
    batch._instanceFlags = GPUSceneBuilder::makeInstanceFlags( hidden );
    SW_EXPECT_TRUE( GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, GPUInstance::kAllLayers ).isVisible( batch._instanceFlags ) );
    SW_EXPECT_FALSE( GPUCullSlotVisibility::makeView( GPUInstance::Flag::Capture, GPUInstance::kAllLayers ).isVisible( batch._instanceFlags ) );
    SW_EXPECT_FALSE( GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, 1u ).isVisible( batch._instanceFlags ) );
    SW_EXPECT_TRUE( GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, 1u ).isVisible( GPUParticleBatch{}._instanceFlags ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 그림자를 끈 인스턴스는 그림자 행에서, 메인 패스를 끈 인스턴스(그림자만)는 장면 행에서 빠진다
 * @details 변이: 판정이 패스 비트를 보지 않으면 그림자 끈 물체가 그림자를 드리운다. 빈 칸 비트를 보지 않으면 죽은 입자 칸이 세어진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, PassBitSelectsRows )
{
    const uint32 noShadow   = GPUInstance::makeFlags( true, false, true, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask );
    const uint32 shadowOnly = GPUInstance::makeFlags( false, true, false, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( noShadow, GPUInstance::Flag::MainPass, Util::kAllLayerBits ) );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( noShadow, GPUInstance::Flag::Shadow, Util::kAllLayerBits ) );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( noShadow, GPUInstance::Flag::Capture, Util::kAllLayerBits ) );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( shadowOnly, GPUInstance::Flag::MainPass, Util::kAllLayerBits ) );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( shadowOnly, GPUInstance::Flag::Shadow, Util::kAllLayerBits ) );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( shadowOnly, GPUInstance::Flag::Capture, Util::kAllLayerBits ) );
    const uint32 emptySlot = GPUInstance::kDefaultFlags | static_cast<uint32>( GPUInstance::Flag::Empty );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( emptySlot, GPUInstance::Flag::MainPass, Util::kAllLayerBits ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 카메라 레이어와 겹치지 않는 인스턴스는 그 행에서 빠지고, 하나라도 겹치면 남는다
 * @details 변이: 레이어 비트를 민 자리가 셰이더와 다르면(민 값이 아니라 마스크 그대로) 레이어 0 의 물체가 빈 칸 비트와 견주어져 모든 행에서 빠진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, LayerMaskHidesFromCamera )
{
    const uint32 layer3    = GPUInstance::makeFlags( true, true, true, 1u << 3, shaderslot::kLightingChannelDefaultMask );
    const uint32 layer0or3 = GPUInstance::makeFlags( true, true, true, 1u | ( 1u << 3 ), shaderslot::kLightingChannelDefaultMask );
    const uint32 camera0   = GPUInstance::makeViewLayerBits( 1u );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( layer3, GPUInstance::Flag::MainPass, camera0 ) );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( layer0or3, GPUInstance::Flag::MainPass, camera0 ) );
    SW_EXPECT_TRUE( GPUInstance::isVisibleInView( layer3, GPUInstance::Flag::MainPass, GPUInstance::makeViewLayerBits( 1u << 3 ) ) );
    SW_EXPECT_FALSE( GPUInstance::isVisibleInView( GPUInstance::makeFlags( true, true, true, 0u, shaderslot::kLightingChannelDefaultMask ), GPUInstance::Flag::MainPass, Util::kAllLayerBits ) );
}

/**
 * @brief [GPUInstanceFlagsTest] 셰이더 상수는 binding_slots.hlsli 를 읽고, 컬링은 빈 칸 판정 바로 뒤 · 절두체 앞에서 패스 · 레이어를 본다
 * @details CPU 판정(`isVisibleInView`)과 셰이더 식이 갈라지면 이 테스트가 진다. 변이: 판정을 절두체 뒤로 옮기면 빠질 인스턴스가 절두체 계산을 한다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, CullShaderChecksMaskBeforeFrustum )
{
    const string instanceText = test::EngineShaderText::read( "shared/instance/instance_data.hlsli" );
    const string cullText     = test::EngineShaderText::read( "gpu/gpu_cull.hlsl" );
    SW_REQUIRE_FALSE( instanceText.empty() || cullText.empty() );
    SW_EXPECT_TRUE( instanceText.find( "kInstanceFlagShadow   = SW_INSTANCE_FLAG_SHADOW;" ) != string::npos );
    SW_EXPECT_TRUE( instanceText.find( "kInstanceFlagDefault  = SW_INSTANCE_FLAG_DEFAULT;" ) != string::npos );
    const size_t emptyAt   = cullText.find( "( instance._instanceFlags & kInstanceFlagEmpty ) != 0u" );
    const size_t maskAt    = cullText.find( "( instance._instanceFlags & g_Cull._views[viewIndex]._visibility.x ) == 0u || ( instance._instanceFlags & g_Cull._views[viewIndex]._visibility.y ) == 0u" );
    const size_t frustumAt = cullText.find( "isVisible( viewIndex, instance._boundsCenter, instance._boundsRadius )" );
    SW_REQUIRE_TRUE( emptyAt != string::npos && maskAt != string::npos && frustumAt != string::npos );
    SW_EXPECT_TRUE( emptyAt < maskAt );
    SW_EXPECT_TRUE( maskAt < frustumAt );
}

/**
 * @brief [GPUInstanceFlagsTest] 화면 크기 문턱은 눈까지의 거리로 잰다(직교만 클립 w)
 * @details 변이: LOD 의 깊이(`computeViewDepth`, 카메라 앞은 클립 w)를 쓰면 카메라를 돌리기만 해도 화면 밖 캐스터의 판정이 바뀌어 그림자가 켜졌다 꺼진다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, CullShaderMeasuresScreenSizeByDistance )
{
    const string cullText = test::EngineShaderText::read( "gpu/gpu_cull.hlsl" );
    const size_t beginAt  = cullText.find( "bool isTooSmallOnScreen(" );
    SW_REQUIRE_TRUE( beginAt != string::npos );
    const size_t endAt = cullText.find( "\n}", beginAt );
    SW_REQUIRE_TRUE( endAt != string::npos );
    const string body = cullText.substr( beginAt, endAt - beginAt );
    SW_EXPECT_TRUE( body.find( "sqrt( distanceSquared ) : depthRow.w" ) != string::npos );
    SW_EXPECT_TRUE( body.find( "computeViewDepth" ) == string::npos );
}

/**
 * @brief [GPUInstanceFlagsTest] 빛의 조명 채널은 인스턴스의 채널 비트와 견주고, 조명 고리는 받는 쪽 채널로 빛을 거른다(포워드 인스턴스 플래그 · 디퍼드 G버퍼)
 * @details 변이: 커서가 채널을 보지 않으면 채널 1 의 빛이 채널 0 물체를 비춘다. 받는 쪽 채널을 레이어 자리에서 읽으면 카메라 레이어를 바꾼 물체가 빛을 잃는다.
 *          기본값이 갈라지면(빛 채널 0 · 메시 채널 1) 기존 장면의 모든 물체가 빛을 잃는다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, LightingChannelsMatchTheInstanceChannelBits )
{
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelDefaultMask, GPULightExtension{}._lightingChannels );
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelDefaultMask, PrimitiveRenderFlags{}._lightingChannels );
    SW_EXPECT_TRUE( GPULightExtension{}.isDefault() );
    SW_EXPECT_EQUAL( GPUInstance::kAllLayers, shaderslot::kInstanceLayerAllMask );
    SW_EXPECT_EQUAL( GPUInstance::kLayerCount, shaderslot::kInstanceLayerCount );

    const string instanceText = test::EngineShaderText::read( "binding/binding.hlsli" ); // InstanceData 의 칸 풀기 정의
    const string lightingText = test::EngineShaderText::read( "lighting/lighting.hlsli" );
    const string deferredText = test::EngineShaderText::read( "lighting/deferred_lighting.hlsl" );
    const string materialText = test::EngineShaderText::read( "material/material_shader_main.hlsli" );
    SW_REQUIRE_FALSE( instanceText.empty() || lightingText.empty() || deferredText.empty() || materialText.empty() );
    SW_EXPECT_TRUE( instanceText.find( "return ( _instanceFlags >> SW_INSTANCE_CHANNEL_SHIFT ) & SW_LIGHTING_CHANNEL_ALL_MASK;" ) != string::npos );
    SW_EXPECT_TRUE( lightingText.find( "static LightCursor begin( float3 worldPosition, uint receiverChannels );" ) != string::npos );
    SW_EXPECT_TRUE( lightingText.find( "if ( light.affectsReceiver( _receiverChannels ) )" ) != string::npos );
    SW_EXPECT_TRUE( deferredText.find( "SurfaceOutput::decodeLightingChannels( albedoSample.a )" ) != string::npos );
    SW_EXPECT_TRUE( materialText.find( "context._instance.getLightingChannels()" ) != string::npos );
}

/**
 * @brief [GPUInstanceFlagsTest] 컬링이 없는 길의 슬롯 목록은 GPU 컬링과 같은 판정(`isVisibleInView`)으로 거른 칸을 차례대로 담는다
 * @details 칸 순 인스턴스 다섯, 차례 → 칸 목록(뒤섞음), 배치 둘. 슬롯마다 배치 구간의 칸이 그 슬롯의 패스 · 레이어로 판정한 칸과 같아야 한다.
 *          변이: 목록이 판정을 보지 않으면 그림자 끈 칸이 그림자 슬롯에 남고, 열쇠를 나눠 쓰지 않으면 같은 값의 두 슬롯이 다른 구간을 받는다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, CPUFilteredSlotListsMatchTheCullPredicate )
{
    vector<GPUInstance> listInstance( 5 );
    listInstance[0]._instanceFlags = GPUInstance::kDefaultFlags;
    listInstance[1]._instanceFlags = GPUInstance::makeFlags( true, false, true, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask );  // 그림자 끔
    listInstance[2]._instanceFlags = GPUInstance::makeFlags( false, true, false, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask ); // 그림자만
    listInstance[3]._instanceFlags = GPUInstance::makeFlags( true, true, true, 1u << 3, shaderslot::kLightingChannelDefaultMask );                          // 레이어 3
    listInstance[4]._instanceFlags = GPUInstance::kDefaultFlags;
    const vector<uint32> listOrder{ 4u, 1u, 3u, 0u, 2u }; // 차례 → 칸
    vector<GPUMeshBatch> listBatch( 2 );
    listBatch[0]._instanceBase  = 0;
    listBatch[0]._instanceCount = 2;
    listBatch[1]._instanceBase  = 2;
    listBatch[1]._instanceCount = 3;
    const vector<GPUCullSlotVisibility> listSlot{
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, GPUInstance::kAllLayers ),
        GPUCullSlotVisibility::makeShadow( 1u ),
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, 1u << 3 ),
        GPUCullSlotVisibility::makeShadow( 1u ) };
    CPUFilteredSlotLists lists;
    GPUSceneTestAccess::collectCPUFilteredSlotLists( listInstance, &listOrder, static_cast<uint32>( listOrder.size() ), listBatch, listSlot, lists );
    SW_REQUIRE_EQUAL( listSlot.size(), lists._listSlotKey.size() );
    SW_REQUIRE_FALSE( lists._listEntry.empty() );
    SW_EXPECT_EQUAL( lists._listSlotKey[1], lists._listSlotKey[3] ); // 같은 (패스, 레이어) 는 목록 하나
    for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( listSlot.size() ); ++slotIndex )
    {
        const uint32 key = lists._listSlotKey[slotIndex];
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            const GPUMeshBatch& batch = listBatch[batchIndex];
            vector<uint32>      listExpected;
            for ( uint32 order = batch._instanceBase; order < batch._instanceBase + batch._instanceCount; ++order )
            {
                const uint32 slot = listOrder[order];
                if ( GPUInstance::isVisibleInView( listInstance[slot]._instanceFlags, listSlot[slotIndex].getPass(), listSlot[slotIndex].getViewBits() ) )
                    listExpected.push_back( slot );
            }
            // 거르지 않는 슬롯은 차례 → 칸 그대로(목록 앞부분)를 배치의 인스턴스 구간으로 읽는다.
            const CPUFilteredSlotLists::Range range = key == CPUFilteredSlotLists::kUnfiltered
                                                        ? CPUFilteredSlotLists::Range{ batch._instanceBase, batch._instanceCount }
                                                        : lists._listKeyBatch[key * lists._batchCount + batchIndex];
            SW_REQUIRE_TRUE( range._start + range._count <= lists._listEntry.size() );
            SW_REQUIRE_EQUAL( listExpected.size(), static_cast<size_t>( range._count ) );
            for ( uint32 entryIndex = 0; entryIndex < range._count; ++entryIndex )
            {
                SW_EXPECT_EQUAL( listExpected[entryIndex], lists._listEntry[range._start + entryIndex] );
            }
        }
    }
}

/**
 * @brief [GPUInstanceFlagsTest] 모든 인스턴스가 통과하는 슬롯만 있으면 목록을 만들지 않는다 — 기본 장면은 차례 → 칸 목록을 그대로 건다
 * @details 변이: 함께 가진 비트로 먼저 보지 않으면 기본 장면도 매 업로드에 슬롯 목록을 짓고 올린다(성능 하락).
 */
SW_TEST_CASE( GPUInstanceFlagsTest, DefaultSceneBuildsNoCPUFilteredList )
{
    const vector<GPUInstance> listInstance( 3 );
    vector<GPUMeshBatch>      listBatch( 1 );
    listBatch[0]._instanceCount = 3;
    const vector<GPUCullSlotVisibility> listSlot{
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, GPUInstance::kAllLayers ),
        GPUCullSlotVisibility::makeShadow( ShadowTileDraw{}._lightingChannels ),
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::Capture, GPUInstance::kAllLayers ) };
    CPUFilteredSlotLists lists;
    GPUSceneTestAccess::collectCPUFilteredSlotLists( listInstance, nullptr, 3u, listBatch, listSlot, lists );
    SW_EXPECT_TRUE( lists._listEntry.empty() );
    for ( const uint32 key : lists._listSlotKey )
    {
        SW_EXPECT_EQUAL( CPUFilteredSlotLists::kUnfiltered, key );
    }
    // 그림자 타일 · 빛의 기본 채널은 메시의 기본 채널과 같다. 채널을 정하지 않은 빛은 기본 메시의 그림자를 받는다.
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelDefaultMask, ShadowTileDraw{}._lightingChannels );
    SW_EXPECT_EQUAL( shaderslot::kLightingChannelDefaultMask, LocalShadowLight{}._lightingChannels );
}

/**
 * @brief [GPUInstanceFlagsTest] 컬링 슬롯 수와 슬롯 값은 한 목록(`GPUScene::setCullSlots`)으로 정해지고, 주 시점 두 칸보다 짧은 목록은 오류로 거절된다
 * @details 변이: 수와 값을 따로 받으면 값을 정하지 않은 슬롯이 "모든 패스 · 레이어" 로 그려지고, 짧은 목록을 기본값으로 채우면 필터가 꺼진 슬롯이 오류 없이 남는다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, CullSlotPlanSetsCountAndVisibilityTogether )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    GPUScene                            scene;
    const vector<GPUCullSlotVisibility> listSlot{
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, 1u << 2 ),
        GPUCullSlotVisibility::makeShadow( 1u ),
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::Capture, 1u << 5 ) };
    scene.setCullSlots( listSlot );
    SW_REQUIRE_EQUAL( 3u, scene.getCullLayout()._slotCount );
    for ( uint32 slot = 0; slot < 3u; ++slot )
    {
        SW_EXPECT_TRUE( scene.getCullSlotVisibility( slot ) == listSlot[slot] );
    }

    const test::ScopedAssertCapture assertCapture;
    scene.setCullSlots( vector<GPUCullSlotVisibility>( 1 ) );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    SW_EXPECT_EQUAL( 3u, scene.getCullLayout()._slotCount );
    SW_EXPECT_TRUE( scene.getCullSlotVisibility( 2u ) == listSlot[2] );
}

/**
 * @brief [GPUInstanceFlagsTest] 슬롯 목록을 올리지 못하면 거르는 슬롯은 아무것도 그리지 않는다(`CPUFilteredSlotLists::skipFilteredSlots`)
 * @details 변이: 예전 폴백처럼 목록을 통째로 비우면 거르는 슬롯이 거르지 않는 슬롯으로 바뀌어 그림자를 끈 칸과 숨긴 레이어를 그린다.
 */
SW_TEST_CASE( GPUInstanceFlagsTest, FailedCPUFilteredUploadDrawsNothingInFilteredSlots )
{
    vector<GPUInstance> listInstance( 2 );
    listInstance[0]._instanceFlags = GPUInstance::kDefaultFlags;
    listInstance[1]._instanceFlags = GPUInstance::makeFlags( true, false, true, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask ); // 그림자 끔
    vector<GPUMeshBatch> listBatch( 1 );
    listBatch[0]._instanceCount = 2;
    const vector<GPUCullSlotVisibility> listSlot{
        GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, GPUInstance::kAllLayers ),
        GPUCullSlotVisibility::makeShadow( 1u ) };
    CPUFilteredSlotLists lists;
    GPUSceneTestAccess::collectCPUFilteredSlotLists( listInstance, nullptr, 2u, listBatch, listSlot, lists );
    SW_REQUIRE_FALSE( lists._listEntry.empty() );
    SW_REQUIRE_TRUE( lists._listSlotKey[1] != CPUFilteredSlotLists::kUnfiltered );

    lists.skipFilteredSlots();
    SW_EXPECT_TRUE( lists._listEntry.empty() );
    SW_EXPECT_EQUAL( CPUFilteredSlotLists::kUnfiltered, lists._listSlotKey[0] );
    SW_REQUIRE_TRUE( lists._listSlotKey[1] != CPUFilteredSlotLists::kUnfiltered );
    for ( const CPUFilteredSlotLists::Range& range : lists._listKeyBatch )
    {
        SW_EXPECT_EQUAL( 0u, range._count );
    }
}

SW_TEST_FILE_END()
