/**
 * @file TestRenderShowFlags.cpp
 * @brief 표시 플래그가 변수 하나로 켜고 꺼지고, 끈 항목의 값만 패킷 · 패스 고르기에서 빠지는지 렌더러의 개발 창구(`DevCallTable::_renderFrame`)로 확인하는 테스트입니다(GPU 없음).
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Client/Render/RenderShowFlags.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/GPUTestLight.h"

SW_TEST_FILE_BEGIN( TestRenderShowFlags )

using namespace sw;

namespace
{
    struct RenderShowFlagsTestInternal
    {
        static constexpr uint32 kSun             = 0;
        static constexpr uint32 kPoint           = 1;
        static constexpr uint32 kReflectionProbe = 2;

        static GlobalVariableInfo* findVariable() { return engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_hiddenShowFlags" ); }

        /** @brief 일곱 항목이 끄는 값을 모두 가진 패킷입니다(해 · 점광의 그림자와 접촉 그림자, 반사 프로브, 스카이 라이트, 안개, 추가 뷰 하나). */
        static void populatePacket( RenderFramePacket& outPacket )
        {
            GPULight sun         = test::GPUTestLight::makeDirectional( float3{ 0.0f, -1.0f, 0.0f } );
            GPULight point       = test::GPUTestLight::makePoint( float3{ 0.0f, 1.0f, 0.0f }, 4.0f );
            sun._params._x       = 1.0f;
            sun._extra._y        = 0.5f;
            point._params._x     = 1.0f;
            point._extra._y      = 0.3f;
            GPULight probe       = point;
            probe._directionType = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightTypeReflectionProbe ) };
            probe._params._x     = 16.0f;
            outPacket._listLight = { sun, point, probe };

            outPacket._shadow._layout                = FrameShadowData::AtlasLayout::make( 2048u, 4u );
            outPacket._shadow._mainView._cascadeCount = 4;
            outPacket._shadow._listLocalTile.resize( 1 );
            FrameShadowData::populateContactShadows( outPacket._listLight, outPacket._shadow );

            outPacket._skyLight._location      = float4{ 32.0f, 6.0f, 100.0f, 0.0f };
            outPacket._skyLight._arrAmbient[0] = float4{ 1.0f, 1.0f, 1.0f, 1.0f };
            outPacket._lightColorAmbient       = float4{ 1.0f, 1.0f, 1.0f, 0.2f };
            outPacket._bHasFog                 = SW_TRUE;
            outPacket._listLocalFogVolume.resize( 1 );
            outPacket._listView.resize( 1 );
            outPacket._mainView._postProcess._screenSpaceReflectionIntensity              = 1.0f;
            outPacket._listView[0]._settings._postProcess._screenSpaceReflectionIntensity = 1.0f;
            outPacket._listView[0]._shadow._cascadeCount                                  = 4;
        }
    };
} // namespace

/** @brief [RenderShowFlagsTest] 항목마다 켜고 끄면 변수의 글에 그 이름이 들고 빠지며, 다른 항목의 비트는 그대로다. 변이: `setShown` 이 앞에 끈 항목을 버리면 진다 */
SW_TEST_CASE( RenderShowFlagsTest, EveryFlagTogglesThroughOneVariable )
{
    GlobalVariableInfo* const pVariable = RenderShowFlagsTestInternal::findVariable();
    SW_REQUIRE_NOT_NULL( pVariable );
    const test::ScopedGlobalVariableValue hidden{ *pVariable, "" };
    SW_REQUIRE_TRUE( hidden.isApplied() );
    SW_EXPECT_EQUAL( 0u, RenderShowFlags::parseHiddenMask() );

    uint32 expectedMask = 0u;
    string expectedText;
    for ( uint32 index = 0; index < RenderShowFlags::getCount(); ++index )
    {
        RenderShowFlags::setShown( index, false );
        expectedMask |= 1u << index;
        if ( expectedText.empty() == false )
            expectedText += ',';
        expectedText += RenderShowFlags::getName( index );
        SW_EXPECT_EQUAL( expectedMask, RenderShowFlags::parseHiddenMask() );
    }
    SW_EXPECT_TRUE( pVariable->getValueAsString() == expectedText ); // 표의 이름이 곧 실행 인자 · 콘솔 · 시나리오에 적는 이름이다
    for ( uint32 index = 0; index < RenderShowFlags::getCount(); ++index )
    {
        RenderShowFlags::setShown( index, true );
        expectedMask &= ~( 1u << index );
        SW_EXPECT_EQUAL( expectedMask, RenderShowFlags::parseHiddenMask() );
    }
    SW_EXPECT_TRUE( pVariable->getValueAsString().empty() );
}

/** @brief [RenderShowFlagsTest] 패킷으로 끄는 항목은 제 값만 뺀다. 변이: `onPacketBuilt` 가 표를 부르지 않거나, 방향광 · 점광 구분이 뒤집히면 진다 */
SW_TEST_CASE( RenderShowFlagsTest, HiddenFlagRemovesOnlyItsOwnPacketValues )
{
    using Internal                      = RenderShowFlagsTestInternal;
    GlobalVariableInfo* const pVariable = Internal::findVariable();
    SW_REQUIRE_NOT_NULL( pVariable );
    test::ScopedGlobalVariableValue hidden{ *pVariable, "" };

    for ( const utf8* const pName : { "", "DirectionalShadows", "LocalShadows", "SkyAmbient", "Reflections", "AmbientOcclusion", "Fog", "PostProcess" } )
    {
        SW_REQUIRE_TRUE( hidden.set( pName ) );
        const string_view name{ pName };
        RenderFramePacket packet;
        Internal::populatePacket( packet );
        SW_DEV_CALL( _renderFrame, onPacketBuilt( packet ) );

        const bool bSunShadow = name != "DirectionalShadows";
        SW_EXPECT_EQUAL( bSunShadow, packet._listLight[Internal::kSun]._params._x > 0.0f );
        SW_EXPECT_EQUAL( bSunShadow, packet._listLight[Internal::kSun]._extra._z > 0.0f );
        SW_EXPECT_EQUAL( bSunShadow ? 4u : 1u, packet._shadow._mainView._cascadeCount );
        SW_EXPECT_EQUAL( bSunShadow ? 4u : 1u, packet._listView[0]._shadow._cascadeCount );

        const bool bPointShadow = name != "LocalShadows";
        SW_EXPECT_EQUAL( bPointShadow, packet._listLight[Internal::kPoint]._params._x > 0.0f );
        SW_EXPECT_EQUAL( bPointShadow, packet._listLight[Internal::kPoint]._extra._z > 0.0f );
        SW_EXPECT_EQUAL( bPointShadow, packet._shadow._listLocalTile.empty() == false );
        SW_EXPECT_TRUE( packet._shadow.hasContactShadows() ); // 한쪽을 꺼도 남은 빛이 첫 채널을 받는다

        const bool bAmbient = name != "SkyAmbient";
        SW_EXPECT_EQUAL( bAmbient, packet._skyLight._arrAmbient[0]._x > 0.0f );
        SW_EXPECT_EQUAL( bAmbient, packet._lightColorAmbient._w > 0.0f );

        const bool bReflection = name != "Reflections";
        SW_EXPECT_EQUAL( bReflection, packet._listLight[Internal::kReflectionProbe]._params._x > 0.0f );
        SW_EXPECT_EQUAL( bReflection, packet._skyLight._location._z < 1000.0f );
        SW_EXPECT_TRUE( packet._skyLight._location._y > 1.0f ); // 스카이 라이트의 확산은 남는다
        SW_EXPECT_EQUAL( bReflection, packet._mainView._postProcess._screenSpaceReflectionIntensity > 0.0f );
        SW_EXPECT_EQUAL( bReflection, packet._listView[0]._settings._postProcess._screenSpaceReflectionIntensity > 0.0f );

        const bool bFog = name != "Fog";
        SW_EXPECT_EQUAL( bFog, packet._bHasFog != SW_FALSE );
        SW_EXPECT_EQUAL( bFog, packet._listLocalFogVolume.empty() == false );

        const bool bPostProcess = name != "PostProcess";
        SW_EXPECT_EQUAL( bPostProcess, packet._mainView.usesPostProcess() );
        SW_EXPECT_EQUAL( bPostProcess, packet._listView[0]._settings.usesPostProcess() );
    }
}

/** @brief [RenderShowFlagsTest] AmbientOcclusion 은 화면 공간 가림 패스만 끄고, 이미 꺼진 패스를 켜지 않는다. 변이: `onPassSelected` 가 앞 판정을 덮어쓰면 진다 */
SW_TEST_CASE( RenderShowFlagsTest, AmbientOcclusionDropsOnlyItsPass )
{
    GlobalVariableInfo* const pVariable = RenderShowFlagsTestInternal::findVariable();
    SW_REQUIRE_NOT_NULL( pVariable );
    test::ScopedGlobalVariableValue hidden{ *pVariable, "" };
    const auto                      isEffectOff = []( const RenderPassTypeInfo& type, bool bEffectOff )
    {
        SW_DEV_CALL( _renderFrame, onPassSelected( type, bEffectOff ) );
        return bEffectOff;
    };
    const RenderPassTypeInfo& ambientOcclusion = RenderPassTypeInfo::find( "SSAO" );
    const RenderPassTypeInfo& fog              = RenderPassTypeInfo::find( "Fog" );
    SW_EXPECT_FALSE( isEffectOff( ambientOcclusion, false ) );
    SW_REQUIRE_TRUE( hidden.set( "AmbientOcclusion" ) );
    SW_EXPECT_TRUE( isEffectOff( ambientOcclusion, false ) );
    SW_EXPECT_FALSE( isEffectOff( fog, false ) );
    SW_EXPECT_TRUE( isEffectOff( fog, true ) );
}

SW_TEST_FILE_END()
