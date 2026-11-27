#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

// shaderslot::gl::validateTextureUnits — OpenGLRHIDevice 초기화가 GL 이 보고한 텍스처 유닛 수로 백엔드를 받는지 가르는 판정.
// 결합 유닛은 엔진 칸 끝(머티리얼 t16..t31 위 엔진 t32..)까지, 프래그먼트 유닛은 한 셰이더의 샘플러 예산만큼이다.

using namespace sw;
using shaderslot::gl::validateTextureUnits;
using shaderslot::gl::TextureUnitCheck;

SW_TEST_CASE( GLTextureUnitLimitsTest, CombinedCountCoversEngineSlots )
{
    // 엔진 칸이 머티리얼 칸 위에 있으므로 결합 유닛 요구치는 머티리얼 칸 끝보다 크다 — 예전 검사가 머티리얼 칸 끝(32)만 세던 틈.
    SW_EXPECT_EQUAL( shaderslot::kEngineTexture0 + shaderslot::kEngineTextureCount, shaderslot::gl::kCombinedTextureUnitCount );
    SW_EXPECT_TRUE( shaderslot::gl::kCombinedTextureUnitCount > shaderslot::kMaterialTexture0 + shaderslot::kMaterialTextureCount );
    SW_EXPECT_EQUAL( shaderslot::kMaterialTextureCount + shaderslot::kEngineTextureCount, shaderslot::gl::kFragmentTextureUnitCount );
}

SW_TEST_CASE( GLTextureUnitLimitsTest, DesktopAndMesaLimitsPass )
{
    // NVIDIA · AMD 데스크톱과 Mesa(d3d12 · llvmpipe)는 프래그먼트 32, 결합 96 이상이다.
    SW_EXPECT_EQUAL( TextureUnitCheck::None, validateTextureUnits( 32, 192 ) );
    SW_EXPECT_EQUAL( TextureUnitCheck::None, validateTextureUnits( 32, static_cast<int32>( shaderslot::gl::kCombinedTextureUnitCount ) ) );
}

SW_TEST_CASE( GLTextureUnitLimitsTest, CombinedBelowEngineSlotEndFails )
{
    // 머티리얼 칸 끝(32)까지만 되는 결합 유닛은 엔진 칸(t32..)을 묶지 못한다.
    const int32 materialEnd = static_cast<int32>( shaderslot::kMaterialTexture0 + shaderslot::kMaterialTextureCount );
    SW_EXPECT_EQUAL( TextureUnitCheck::Combined, validateTextureUnits( 32, materialEnd ) );
    SW_EXPECT_EQUAL( TextureUnitCheck::Combined, validateTextureUnits( 32, static_cast<int32>( shaderslot::gl::kCombinedTextureUnitCount ) - 1 ) );
}

/**
 * @brief [GLTextureUnitLimitsTest] 에뮬 엔진 칸 이름은 실행 식으로 찾아도 컴파일 시점 값과 같고, 표에 없는 이름은 찾지 못한다
 * @details 표에 없는 이름의 `getSlot` 은 실행 식이면 멈춘다(`unknownEngineTextureName` — 프로세스 안에서 확인할 수 없어 판정 함수 `tryFindOrdinal` 만 본다).
 *          예전에는 칸 `~0u` 를 조용히 돌려줘 셰이더가 그 입력을 못 읽었다.
 */
SW_TEST_CASE( GLTextureUnitLimitsTest, EmulatedSlotNamesResolveOrRefuse )
{
    constexpr uint32 kSourceColorSlot = shaderslot::emulated::getSlot( "SourceColor" );
    const string     runtimeName{ "SourceColor" }; // 상수 문맥이 아닌 이름 — 부르는 자리(`bindSampledTexture( srv, getSlot( … ) )`)와 같은 길
    SW_EXPECT_EQUAL( kSourceColorSlot, shaderslot::emulated::getSlot( runtimeName.c_str() ) );
    uint32 ordinal = 0;
    SW_EXPECT_FALSE( shaderslot::emulated::tryFindOrdinal( "SourceColour", ordinal ) );
}

SW_TEST_CASE( GLTextureUnitLimitsTest, FragmentBelowBudgetFails )
{
    // GL 스펙 최소(16)인 드라이버는 머티리얼 칸 16 개와 엔진 칸을 한 셰이더에 함께 걸 수 없다.
    SW_EXPECT_EQUAL( TextureUnitCheck::Fragment, validateTextureUnits( 16, 192 ) );
    SW_EXPECT_EQUAL( TextureUnitCheck::Fragment, validateTextureUnits( static_cast<int32>( shaderslot::gl::kFragmentTextureUnitBudget ) - 1, 192 ) );
}
