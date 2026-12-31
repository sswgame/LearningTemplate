// RectLightTest — 면광원 LTC 표(LTCTable)의 값 · 프로브 버퍼 자리와 면광원 적분의 극한값을 잰다(nogpu).
// 변 무게 · 지평선 자르기 · 창 함수는 셰이더와 같은 파일(shading_math.hlsli)이고, 네 변을 더하는 고리만 lighting.hlsli RectLight::integrateQuad 를 옮겨 적었다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "shared/surface/shading_math.hlsli"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/LTCTable.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/Rendering/Visual/Component/RectLightComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Lighting/LightProbeElementBuilderTestAccess.h"

namespace sw
{
    /** @struct LTCTableTestAccess @brief `LTCTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LTCTableTestAccess
    {
        static constexpr uint32 computeCellElement( uint32 column, uint32 row ) { return ( row * LTCTable::kSize + column ) * LTCTable::kFloat4PerCell; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRectLight )

using namespace sw;
using shadermath::ShadingMath;

namespace
{
    struct RectLightTestUtil
    {
        /** @brief 셰이더 RectLight::integrateQuad 와 같은 고리 — 꼭짓점 넷(셰이딩 점 기준)의 벡터 폼 팩터입니다. */
        static float3 integrateQuad( const float3 ( &arrCorner )[4] )
        {
            float3 sum{};
            for ( uint32 index = 0; index < 4; ++index )
            {
                const float3 from = arrCorner[index].normalized();
                const float3 to   = arrCorner[( index + 1 ) % 4].normalized();
                sum               = sum + from.cross( to ) * ShadingMath::computeLTCEdgeWeight( from.dot( to ) );
            }
            return sum;
        }

        /**
         * @brief 노멀 +Z 인 원점의 면이 중심 @p center · 노멀 @p lightNormal · 너비 축 @p widthAxis · 반 크기의 한 면 사각형에서 받는 확산(알베도 1, 엔진 단위)입니다.
         * @details 셰이더 LightData::evaluateRectLight 의 확산 몫과 같은 식이다 — 복사 휘도 π · I / 면적 × 폼 팩터, 앞이면 감은 차례를 뒤집는다.
         */
        static float32 computeDiffuse( const float3& center, const float3& lightNormal, const float3& widthAxis, float32 halfWidth, float32 halfHeight, float32 intensity )
        {
            const float3  heightAxis   = lightNormal.cross( widthAxis );
            const float3  width        = widthAxis * halfWidth;
            const float3  height       = heightAxis * halfHeight;
            const float3  arrCorner[4] = { center - width - height, center + width - height, center + width + height, center - width + height };
            const bool    bFront       = ( float3::Zero - center ).dot( lightNormal ) > 0.0f;
            const float3  vector       = integrateQuad( arrCorner ) * ( bFront ? -1.0f : 1.0f );
            const float32 factor       = ShadingMath::computeLTCClippedSphereFormFactor( vector.getLength(), vector._z );
            return factor * MathUtil::kPi * intensity / ( 4.0f * halfWidth * halfHeight );
        }
    };
    using Util = RectLightTestUtil;
} // namespace

/** @brief [RectLightTest] 표의 값은 모두 유한하고 반사율은 0 ≤ f ≤ n ≤ 1 근처이며, 수직 시선의 칸은 노멀 둘레로 대칭(기울임 0, m00 = m11 = 1)이다 */
SW_TEST_CASE( RectLightTest, TableIsFiniteAndSymmetricAtNormalIncidence )
{
    for ( uint32 row = 0; row < LTCTable::kSize; ++row )
    {
        for ( uint32 column = 0; column < LTCTable::kSize; ++column )
        {
            const uint32 element   = LTCTableTestAccess::computeCellElement( column, row );
            const float4 matrix    = LTCTable::getElement( element );
            const float4 amplitude = LTCTable::getElement( element + 1u );
            SW_EXPECT_TRUE( MathUtil::isFinite( matrix._x ) && MathUtil::isFinite( matrix._y ) && MathUtil::isFinite( matrix._z ) && MathUtil::isFinite( matrix._w ) );
            SW_EXPECT_TRUE( 0.0f <= amplitude._y && amplitude._y <= amplitude._x && amplitude._x <= 1.05f );
            SW_EXPECT_TRUE( matrix._x * matrix._w - matrix._y * matrix._z > 0.0f ); // M⁻¹ 이 감은 차례를 뒤집지 않는다
        }
    }
    for ( uint32 column = 0; column < LTCTable::kSize; ++column )
    {
        const float4 matrix = LTCTable::getElement( LTCTableTestAccess::computeCellElement( column, 0 ) );
        SW_EXPECT_NEAR( 1.0f, matrix._x, 0.02f );
        SW_EXPECT_NEAR( 0.0f, matrix._y, 0.02f * MathUtil::abs( matrix._w ) );
        SW_EXPECT_NEAR( 0.0f, matrix._z, 0.02f * MathUtil::abs( matrix._w ) );
    }
    // 가장 매끈한 칸의 반사율은 1 에 가깝고(거울), 가장 거친 칸은 그보다 작다(스미스 가림).
    const float4 smooth = LTCTable::getElement( LTCTableTestAccess::computeCellElement( 0, 0 ) + 1u );
    const float4 rough  = LTCTable::getElement( LTCTableTestAccess::computeCellElement( LTCTable::kSize - 1u, 0 ) + 1u );
    SW_EXPECT_NEAR( 1.0f, smooth._x, 0.02f );
    SW_EXPECT_TRUE( rough._x < smooth._x );
}

/** @brief [RectLightTest] 표는 한 수집에 한 번만 붙고 그 자리는 프로브 원소 수의 배수로 올라 뒤의 볼륨 프로브 번호가 정수로 남는다. 내용은 LTCTable 그대로다 */
SW_TEST_CASE( RectLightTest, BuilderAppendsTheTableOnceAndKeepsProbeUnits )
{
    LightProbeElementBuilder builder;
    builder.begin();
    const uint32            first  = builder.appendLTCTable();
    const uint32            again  = builder.appendLTCTable();
    const LightProbeElementBuilder::RealtimeSlot volume = builder.appendRealtimeVolume( 1 );
    builder.finish();

    SW_EXPECT_EQUAL( 0u, first );
    SW_EXPECT_EQUAL( first, again );
    SW_EXPECT_TRUE( volume._probeBase * shaderslot::kLightProbeFloat4Count >= LTCTable::kFloat4Count );
    const shared_ptr<const LightProbeElements> pListElement = builder.getElements();
    SW_REQUIRE_NOT_NULL( pListElement );
    SW_REQUIRE_EQUAL( static_cast<size_t>( volume._probeBase * shaderslot::kLightProbeFloat4Count + LightProbeElementBuilderTestAccess::computeRealtimeElementCount( 1 ) ), pListElement->_listElement.size() );
    const float4 expected = LTCTable::getElement( LTCTable::kFloat4Count - 1u );
    SW_EXPECT_NEAR( expected._x, pListElement->_listElement[LTCTable::kFloat4Count - 1u]._x, 0.0f );
    SW_EXPECT_NEAR( expected._w, pListElement->_listElement[LTCTable::kFloat4Count - 1u]._w, 0.0f );
}

/** @brief [RectLightTest] 면광원이 있는 씬만 표를 붙이고, 원소는 binding_slots.hlsli 8 절 배치(경계 구 = 반경 + 반 대각선, 반 크기, 양면, 표 자리)다 */
SW_TEST_CASE( RectLightTest, CollectWritesTheRectElementAndTheTable )
{
    Scene              scene( "RectLight" );
    GameObjectManager* pObjects = scene.getObjectManager();
    SW_REQUIRE_NOT_NULL( pObjects );
    vector<GPULight>         listLight;
    LightProbeElementBuilder builder;
    GPULightBuffer::collectSceneLights( &scene, listLight, nullptr, &builder );
    SW_EXPECT_NULL( builder.getElements() ); // 면광원이 없으면 표도 없다(비용 0)

    GameObject* pObject = pObjects->createGameObject( hashed_string( "Panel" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    RectLightComponent* pLight = pObject->addComponent<RectLightComponent>();
    SW_REQUIRE_NOT_NULL( pLight );
    pLight->setSourceWidth( 2.0f );
    pLight->setSourceHeight( 0.0f ); // 하한으로 자른다
    pLight->setRadius( 5.0f );
    pLight->setTwoSided( true );
    pLight->setLocalPosition( float3{ 1.0f, 2.0f, 3.0f } );
    GPULightBuffer::collectSceneLights( &scene, listLight, nullptr, &builder );

    SW_REQUIRE_EQUAL( size_t( 1 ), listLight.size() );
    const GPULight& light      = listLight[0];
    const float32   halfWidth  = 1.0f;
    const float32   halfHeight = RectLightComponent::kMinSourceSize * 0.5f;
    SW_EXPECT_NEAR( static_cast<float32>( shaderslot::kLightTypeRect ), light._directionType._w, 0.0f );
    SW_EXPECT_NEAR( 3.0f, light._positionRadius._z, 1e-5f );
    SW_EXPECT_NEAR( 5.0f + MathUtil::sqrt( halfWidth * halfWidth + halfHeight * halfHeight ), light._positionRadius._w, 1e-5f );
    const float3 widthVector{ light._extra._x, light._extra._y, light._extra._z };
    SW_EXPECT_NEAR( halfWidth, widthVector.getLength(), 1e-6f ); // 반 너비는 축의 길이다
    SW_EXPECT_NEAR( 0.0f, light._extra._w, 0.0f );               // 옵션이 없으면 확장 원소가 없다
    SW_EXPECT_NEAR( halfHeight, light._params._y, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, light._params._z, 0.0f );
    SW_EXPECT_NEAR( 0.0f, light._params._x, 0.0f );                                                                                               // 그림자 없음
    SW_EXPECT_NEAR( 0.0f, light._params._w, 0.0f );                                                                                               // 표가 묶음 첫 자리다
    SW_EXPECT_NEAR( 0.0f, light._extra.dot( float4{ light._directionType._x, light._directionType._y, light._directionType._z, 0.0f } ), 1e-5f ); // 너비 축 ⟂ 노멀
    SW_REQUIRE_NOT_NULL( builder.getElements() );
    SW_EXPECT_TRUE( builder.getElements()->_listElement.size() >= LTCTable::kFloat4Count );
}

/** @brief [RectLightTest] 변 무게는 θ / sin θ / 2π 이고 θ → 0 의 이음(테일러)이 끊기지 않는다. 구 근사는 반구 전체에서 1, 머리 위 작은 광원에서 그 길이다 */
SW_TEST_CASE( RectLightTest, EdgeWeightAndClippedSphereLimits )
{
    const float32 twoPi = 2.0f * MathUtil::kPi;
    SW_EXPECT_NEAR( 1.0f / twoPi, ShadingMath::computeLTCEdgeWeight( 1.0f ), 1e-6f );
    SW_EXPECT_NEAR( MathUtil::kHalfPi / twoPi, ShadingMath::computeLTCEdgeWeight( 0.0f ), 1e-6f );
    SW_EXPECT_NEAR( ShadingMath::computeLTCEdgeWeight( 0.9999990f ), ShadingMath::computeLTCEdgeWeight( 0.9999999f ), 1e-5f );
    SW_EXPECT_TRUE( ShadingMath::computeLTCEdgeWeight( -0.5f ) > ShadingMath::computeLTCEdgeWeight( 0.5f ) );
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeLTCClippedSphereFormFactor( 1.0f, 1.0f ), 1e-6f );
    SW_EXPECT_NEAR( 0.01f, ShadingMath::computeLTCClippedSphereFormFactor( 0.01f, 0.01f ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, ShadingMath::computeLTCClippedSphereFormFactor( 0.5f, -0.6f ), 0.0f ); // 지평선 아래
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeAreaLightWindow( 0.0f, 4.0f ), 0.0f );
    SW_EXPECT_NEAR( 0.0f, ShadingMath::computeAreaLightWindow( 4.0f, 4.0f ), 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computeAreaLightWindow( 1.0f, 4.0f ) > 0.99f ); // 반경 안은 역제곱을 거의 건드리지 않는다
}

/**
 * @brief [RectLightTest] 크기가 0 에 가까운 면광원은 같은 세기의 역제곱 점광과 같은 에너지다 — 확산 = I · cos θ빛 · cos θ면 / d²
 * @details 엔진 점광(PointLightComponent)은 역제곱 대신 (1 - d / r)² 창이라 d = 1 m 에서만 값이 같다. 면광원은 입체각이 감쇠를 하므로 역제곱 점광과 견준다.
 */
SW_TEST_CASE( RectLightTest, TinyRectMatchesAnInverseSquarePointLight )
{
    const float32 intensity = 2.0f;
    const float32 halfSize  = RectLightComponent::kMinSourceSize * 0.5f;
    for ( const float32 distance : { 1.0f, 2.0f, 3.0f } )
    {
        for ( const float32 tilt : { 0.0f, 0.5f } )
        {
            // 빛은 받는 점을 바라본다(cos θ빛 = 1). 받는 면의 노멀(+Z)과는 tilt 만큼 기운다.
            const float3  center{ MathUtil::sin( tilt ) * distance, 0.0f, MathUtil::cos( tilt ) * distance };
            const float3  lightNormal = ( float3::Zero - center ).normalized();
            const float3  widthAxis{ MathUtil::cos( tilt ), 0.0f, -MathUtil::sin( tilt ) };
            const float32 diffuse  = Util::computeDiffuse( center, lightNormal, widthAxis, halfSize, halfSize, intensity );
            const float32 expected = intensity * MathUtil::cos( tilt ) / ( distance * distance );
            SW_EXPECT_NEAR( expected, diffuse, expected * 1e-3f );
        }
    }
    // 빛이 받는 점을 등지면 꼭짓점 차례가 받는 점에서 보아 반대라, 뒤집지 않은 폼 팩터가 그대로 양면 빛의 값이다(앞에서 본 것과 같은 역제곱).
    // 한 면 빛의 뒤가 0 인 것은 셰이더가 적분 전에 거르는 몫이고(LightData::evaluateRectLight 의 bReachable) 이 식에는 그 거르기가 없다.
    const float3  center{ 0.0f, 0.0f, 2.0f };
    const float32 behind         = Util::computeDiffuse( center, float3{ 0.0f, 0.0f, 1.0f }, float3::UnitX, halfSize, halfSize, intensity );
    const float32 expectedBehind = intensity / ( 2.0f * 2.0f );
    SW_EXPECT_NEAR( expectedBehind, behind, expectedBehind * 1e-3f );
}

SW_TEST_FILE_END()
