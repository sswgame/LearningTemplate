#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Core/Container/EnumArray.h"

SW_TEST_FILE_BEGIN( TestLightTypeTable )

// LightTypeTableTest — 빛 종류마다의 처리 표(LightTypeTable)가 종류 수와 맞고, 표로 옮기기 전 손으로 적었던 거르기(`<= SPOT` · 점광 · 스폿 목록)와 같은 답을 낸다.
// 셰이더는 같은 표에서 나온 마스크(SW_LIGHT_TYPE_*_MASK)를 읽는다(ShaderCompiler::appendEngineDefines). nogpu.

using namespace sw;

namespace
{
    /** @struct LightTypeTableTestAccess @brief `LightTypeTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightTypeTableTestAccess
    {
        static constexpr const utf8* kMakeFeatureBit = "makeFeatureBit";

        static constexpr uint32 makeFeatureBit( LightFeatureFlags ability ) { return test::ReflectedMethod<uint32( LightFeatureFlags )>::callStatic<LightTypeTable>( kMakeFeatureBit, ability ); }
    };

    struct LightTypeTableTestUtil
    {
        static constexpr uint32 kDirectional = 1u << shaderslot::kLightTypeDirectional;
        static constexpr uint32 kPoint       = 1u << shaderslot::kLightTypePoint;
        static constexpr uint32 kSpot        = 1u << shaderslot::kLightTypeSpot;
        static constexpr uint32 kRect        = 1u << shaderslot::kLightTypeRect;
    };
    using Util = LightTypeTableTestUtil;

    static_assert( LightTypeTable::kArrFeatureBits.size() == shaderslot::kLightTypeCount, "처리 표의 줄 수가 셰이더의 빛 종류 수와 같아야 한다" );
    static_assert( LightTypeTable::computeTypeMask( LightFeatureFlags::Lit ) == ( LightTypeTableTestUtil::kDirectional | LightTypeTableTestUtil::kPoint | LightTypeTableTestUtil::kSpot | LightTypeTableTestUtil::kRect ),
                   "표는 상수식으로 읽힌다 — 셰이더 마스크와 같은 값을 컴파일 때 맞춘다" );
} // namespace

/** @brief [LightTypeTableTest] 표의 줄은 종류마다 하나이고, 2D 빛은 3D 처리를 하나도 받지 않는다 */
SW_TEST_CASE( LightTypeTableTest, RowsMatchTheTypesAnd2DLightsHaveNoAbility )
{
    SW_EXPECT_EQUAL( kEnumCount<LightType>, LightTypeTable::kArrFeatureBits.size() );
    SW_EXPECT_EQUAL( 0u, LightTypeTable::kArrFeatureBits[LightType::Point2D] );
    SW_EXPECT_EQUAL( 0u, LightTypeTable::kArrFeatureBits[LightType::Global2D] );
    SW_EXPECT_EQUAL( 0u, LightTypeTable::kArrFeatureBits[LightType::Freeform2D] );
}

/**
 * @brief [LightTypeTableTest] 기존 종류(방향광 · 점광 · 스폿)의 처리는 표로 옮기기 전 각 자리의 손 거르기와 같다
 * @details 점 근사(computeIncidence)와 프로브 베이크는 `<= SPOT`, 실시간 프로브 · 접촉 그림자 · 렌즈 플레어는 세 종류 목록, 안개 · 아틀라스 그림자는 점광 · 스폿이었다.
 */
SW_TEST_CASE( LightTypeTableTest, ExistingTypesKeepTheirFormerFilters )
{
    const uint32 threeD = Util::kDirectional | Util::kPoint | Util::kSpot;
    SW_EXPECT_EQUAL( threeD | Util::kRect, LightTypeTable::computeTypeMask( LightFeatureFlags::Lit ) );
    SW_EXPECT_EQUAL( threeD, LightTypeTable::computeTypeMask( LightFeatureFlags::Punctual ) );
    SW_EXPECT_EQUAL( threeD, LightTypeTable::computeTypeMask( LightFeatureFlags::ProbeBake ) );
    SW_EXPECT_EQUAL( threeD, LightTypeTable::computeTypeMask( LightFeatureFlags::RealtimeProbe ) );
    SW_EXPECT_EQUAL( Util::kPoint | Util::kSpot, LightTypeTable::computeTypeMask( LightFeatureFlags::VolumetricFog ) );
    SW_EXPECT_EQUAL( Util::kPoint | Util::kSpot, LightTypeTable::computeTypeMask( LightFeatureFlags::LocalShadow ) );
    SW_EXPECT_EQUAL( threeD, LightTypeTable::computeTypeMask( LightFeatureFlags::ContactShadow ) );
    SW_EXPECT_EQUAL( threeD, LightTypeTable::computeTypeMask( LightFeatureFlags::LensFlare ) );
    SW_EXPECT_EQUAL( Util::kRect, LightTypeTable::computeTypeMask( LightFeatureFlags::AreaLTC ) ); // 손 거르기는 `== RECT` 였다(collectSceneLights 의 LTC 표 자리)
}

/**
 * @brief [LightTypeTableTest] 확장 원소는 3D 빛 넷이 받고, 원소 배치(`makeElement`)는 셰이더 LightExtension::load 가 읽는 칸과 같다
 * @details 2D 빛은 `_extra.w` 가 쿠키 칸이라 확장을 받지 않는다. 기본값 옵션은 원소를 붙이지 않는다(`isDefault`).
 */
SW_TEST_CASE( LightTypeTableTest, ExtensionElementLayoutAndTypes )
{
    SW_EXPECT_EQUAL( LightTypeTable::computeTypeMask( LightFeatureFlags::Lit ), LightTypeTable::computeTypeMask( LightFeatureFlags::Extension ) );
    SW_EXPECT_TRUE( GPULightExtension{}.isDefault() );

    GPULightExtension extension{};
    extension._lightingChannels = 0b110u | ( 1u << 30u ); // 실수 칸 밖의 비트는 버린다
    extension._profileBase      = 42;
    extension._cookieAxis       = float3{ 0.0f, 1.0f, 0.0f };
    extension._forwardAxis      = float3{ 0.0f, 0.0f, -1.0f };
    SW_EXPECT_FALSE( extension.isDefault() );
    const GPULight element = extension.makeElement();
    SW_EXPECT_NEAR( 6.0f, element._positionRadius._x, 0.0f );
    SW_EXPECT_NEAR( 42.0f, element._positionRadius._y, 0.0f );
    SW_EXPECT_NEAR( 1.0f, element._directionType._y, 0.0f );
    SW_EXPECT_NEAR( -1.0f, element._colorIntensity._z, 0.0f ); // 빛 축은 colorIntensity.xyz(binding_slots.hlsli 8 절)
    SW_EXPECT_NEAR( static_cast<float32>( shaderslot::kLightTypeExtension ), element._directionType._w, 0.0f );
    SW_EXPECT_NEAR( static_cast<float32>( shaderslot::kLightNoCookieCell ), element._extra._w, 0.0f );

    GPULight spot{};
    spot._directionType._w = static_cast<float32>( shaderslot::kLightTypeSpot );
    SW_EXPECT_FALSE( GPULightExtension::hasLink( spot ) );
    GPULightExtension::linkHead( spot, 7u );
    SW_EXPECT_TRUE( GPULightExtension::hasLink( spot ) );
    SW_EXPECT_NEAR( 7.0f, spot._extra._w, 0.0f );

    GPULight light2D{};
    light2D._directionType._w = static_cast<float32>( shaderslot::kLightTypePoint2D );
    light2D._extra._w         = 3.0f; // 쿠키 칸
    SW_EXPECT_FALSE( GPULightExtension::hasLink( light2D ) );
}

/**
 * @brief [LightTypeTableTest] 면광원은 지금 PBR 조명 고리와 그 LTC 표만 받는다 — 그림자 · 베이크 · 안개 · 툰(점 근사) · 플레어는 구현이 없어 비트가 없다
 * @details 점광 · 스폿은 LTC 표를 받지 않는다. 그 빛의 `_params.w` 는 그림자 타일 번호라 표 자리로 덮으면 그림자가 엉뚱한 타일을 읽는다.
 */
SW_TEST_CASE( LightTypeTableTest, RectLightIsLitWithItsLTCTableOnly )
{
    SW_EXPECT_EQUAL( LightTypeTableTestAccess::makeFeatureBit( LightFeatureFlags::Lit ) | LightTypeTableTestAccess::makeFeatureBit( LightFeatureFlags::AreaLTC ) | LightTypeTableTestAccess::makeFeatureBit( LightFeatureFlags::Extension ), LightTypeTable::kArrFeatureBits[LightType::Rect] );
    SW_EXPECT_FALSE( LightTypeTable::hasFeature( shaderslot::kLightTypePoint, LightFeatureFlags::AreaLTC ) );
    SW_EXPECT_FALSE( LightTypeTable::hasFeature( shaderslot::kLightTypeSpot, LightFeatureFlags::AreaLTC ) );
    SW_EXPECT_FALSE( LightTypeTable::hasFeature( LightType::Rect, LightFeatureFlags::Punctual ) );
    SW_EXPECT_FALSE( LightTypeTable::hasFeature( shaderslot::kLightTypeRect, LightFeatureFlags::LocalShadow ) );
}

/** @brief [LightTypeTableTest] IES 프로필과 3D 쿠키는 점광 · 스폿만 받는다(방향광 · 면광원은 곱할 자리가 없다) */
SW_TEST_CASE( LightTypeTableTest, LightProfileIsPointAndSpotOnly )
{
    SW_EXPECT_EQUAL( EnumUtil::bit<uint32>( LightType::Point ) | EnumUtil::bit<uint32>( LightType::Spot ), LightTypeTable::computeTypeMask( LightFeatureFlags::LightProfile ) );
}

/** @brief [LightTypeTableTest] 빛 종류가 아닌 원소(프로브 · 2D 그림자 토막 · 자유 모양의 변)는 GPU 종류 값으로 물어도 어느 처리도 받지 않는다 */
SW_TEST_CASE( LightTypeTableTest, NonLightElementsHaveNoAbility )
{
    for ( const uint32 elementType :
          { shaderslot::kLightTypeShadow2D, shaderslot::kLightTypeProbeVolume, shaderslot::kLightTypeReflectionProbe, shaderslot::kLightTypeFreeform2DEdge, shaderslot::kLightTypeExtension } )
    {
        for ( const LightFeatureFlags ability : EnumRange<LightFeatureFlags>{} )
        {
            SW_EXPECT_FALSE( LightTypeTable::hasFeature( elementType, ability ) );
        }
    }
}

SW_TEST_FILE_END()
