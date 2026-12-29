// ShaderConstantPairsTest — C++ 가 셰이더 정의를 받을 수 없는 짝(Core 의 SH 기저, RHI 가 정한 간접 인자 배치)의 값을 셰이더 글과 견준다.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/SH9Color.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/EngineShaderText.h"
#include "Unit/Core/Math/SH9ColorTestAccess.h"

SW_TEST_FILE_BEGIN( TestShaderConstantPairs )

using namespace sw;

namespace
{
    struct ShaderConstantPairsTestInternal
    {
        static constexpr float32 kTolerance = MathUtil::kEpsilon;

        /** @brief `static const uint <이름> = <값>u;` 이 @p expected 인지 봅니다. */
        static void expectUint( const string& text, const utf8* pDeclaration, size_t expected )
        {
            fixed_string<constant::buffer::kMax32> expectedText;
            formatstring( expectedText, "%#u", static_cast<uint32>( expected ) );
            SW_EXPECT_TRUE_MSG( test::EngineShaderText::findTokenAfter( text, pDeclaration ) == expectedText.view(), pDeclaration );
        }

        /** @brief `static const float <이름> = <값>f;` 이 @p expected 인지 봅니다. */
        static void expectFloat( const string& text, const utf8* pDeclaration, float32 expected )
        {
            string token = test::EngineShaderText::findTokenAfter( text, pDeclaration );
            if ( token.empty() == false )
                token.pop_back(); // 접미 f
            float32    value{ 0.0f };
            const bool bParsed = StringUtil::parseFloat( token, value );
            SW_EXPECT_TRUE_MSG( bParsed, pDeclaration );
            SW_EXPECT_NEAR( expected, value, kTolerance );
        }
    };
} // namespace

/** @brief [ShaderConstantPairsTest] 컴퓨트가 쓰는 간접 인자의 원소 크기 · 칸 자리가 C++ 구조체와 같다 */
SW_TEST_CASE( ShaderConstantPairsTest, IndirectArgumentLayoutsMatch )
{
    using Internal = ShaderConstantPairsTestInternal;

    const string sceneText = test::EngineShaderText::read( "scene/scene_draw_args.hlsli" );
    Internal::expectUint( sceneText, "static const uint kSceneDrawArgsStride", sizeof( RHIDrawIndexedIndirectCommand ) );
    Internal::expectUint( sceneText, "static const uint kSceneDrawArgsIndexCountOffset", SW_OFFSET_OF( RHIDrawIndexedIndirectCommand, _indexCountPerInstance ) );
    Internal::expectUint( sceneText, "static const uint kSceneDrawArgsInstanceCountOffset", SW_OFFSET_OF( RHIDrawIndexedIndirectCommand, _instanceCount ) );

    const string tileText = test::EngineShaderText::read( "lighting/deferred_tile_classify.hlsl" );
    Internal::expectUint( tileText, "static const uint kDeferredTileArgsStride", sizeof( RHIDrawIndirectCommand ) );
    Internal::expectUint( tileText, "static const uint kDeferredTileArgsInstanceCountOffset", SW_OFFSET_OF( RHIDrawIndirectCommand, _instanceCount ) );
}

/** @brief [ShaderConstantPairsTest] probe_update.hlsl 의 SH9 기저 상수와 프로브 원소 곱이 SH9Color 와 같다 */
SW_TEST_CASE( ShaderConstantPairsTest, SphericalHarmonicsConstantsMatch )
{
    using Internal = ShaderConstantPairsTestInternal;

    const string probeText = test::EngineShaderText::read( "lighting/probe_update.hlsl" );
    float32      arrBasis[SH9Color::kBasisCount];
    SH9ColorTestAccess::computeBasis( float3{ 1.0f, 1.0f, 0.0f }, arrBasis ); // 단위 벡터가 아니어도 식은 그대로다 — z 가 0 이라 [6] = -zonal
    Internal::expectFloat( probeText, "static const float kBand0", arrBasis[0] );
    Internal::expectFloat( probeText, "static const float kBand1", arrBasis[1] );
    Internal::expectFloat( probeText, "static const float kCross", arrBasis[4] );
    Internal::expectFloat( probeText, "static const float kZonal", -arrBasis[6] );
    SH9ColorTestAccess::computeBasis( float3::UnitX, arrBasis );
    Internal::expectFloat( probeText, "static const float kSquare", arrBasis[8] );

    // 계수가 모두 1 이면 원소의 칸이 곧 곱이다. L0 칸에는 zonal 이 빠져 있고 zz 칸은 zonal 의 세 배다.
    SH9Color color{};
    for ( float32& coefficient : color._arrCoefficient )
    {
        coefficient = 1.0f;
    }
    float4 arrElement[SH9Color::kGPUFloat4Count];
    color.makeGPUElement( arrElement );
    const float32 zonal = arrElement[3]._z / 3.0f;
    Internal::expectFloat( probeText, "static const float kPackBand0", arrElement[0]._w + zonal );
    Internal::expectFloat( probeText, "static const float kPackBand1", arrElement[0]._x );
    Internal::expectFloat( probeText, "static const float kPackCross", arrElement[3]._x );
    Internal::expectFloat( probeText, "static const float kPackZonal", zonal );
    Internal::expectFloat( probeText, "static const float kPackSquare", arrElement[6]._x );
}

SW_TEST_FILE_END()
