/**
 * @file TestComputeShaderParameters.cpp
 * @brief 컴퓨트 셰이더 매개변수 구조체 테스트 — PSO 를 만들 때 리플렉션 이름을 레지스터로 풀고, 기록은 풀어 둔 번호로만 건다. 셰이더가 선언한 자원을 표가 모르면 그 PSO 를 쓰지 않는다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"

SW_TEST_FILE_BEGIN( TestComputeShaderParameters )

using namespace sw;

namespace
{
    /** @brief 시험용 셰이더 형식 — 읽기 버퍼 둘 · 쓰기 하나 · 이 변형이 읽지 않는 이름 하나. */
    struct TestComputeShader
    {
        ComputeShaderBuffer _input{ "g_Input" };
        ComputeShaderBuffer _extra{ "g_Extra" };
        ComputeShaderUAV    _output{ "g_OutputRW" };
        ComputeShaderUAV    _unused{ "g_NotInThisVariant" };
    };

    /** @brief `TestComputeShader` 와 칸이 같은 다른 형식 — 선언이 다른 주소에 선다. 다른 DLL 이 같은 헤더에서 얻는 선언과 같다. */
    struct TestComputeShaderInAnotherModule : TestComputeShader
    {
    };

    struct ComputeShaderParametersTestUtil
    {
        static void addResource( ShaderReflectionData& reflection, const utf8* pName, ShaderBindingType type, uint32 bindPoint, uint32 space = 0 )
        {
            test::ShaderTestReflection::addResource( reflection, pName, type, space, bindPoint, 1 );
        }

        /** @brief 셰이더가 g_Input(t3) · g_Extra(t1) · g_OutputRW(u2) 와 bindless 배열(space 1)을 선언한 레이아웃입니다. */
        static ShaderBindingLayout makeLayout( bool bUndeclaredBuffer )
        {
            ShaderReflectionData reflection{};
            addResource( reflection, "g_Input", ShaderBindingType::StructuredBuffer, 3 );
            addResource( reflection, "g_Extra", ShaderBindingType::StructuredBuffer, 1 );
            addResource( reflection, "g_OutputRW", ShaderBindingType::RwStructuredBuffer, 2 );
            addResource( reflection, "g_SwBindlessRWTexture2D", ShaderBindingType::RwTexture, 0, 1 ); // 번호로 고르는 표 — 이름으로 걸지 않는다
            if ( bUndeclaredBuffer )
                addResource( reflection, "g_Forgotten", ShaderBindingType::StructuredBuffer, 0 );
            vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
            listStage.push_back( { ShaderStage::Compute, &reflection } );
            return ShaderBindingLayout::make( listStage );
        }
    };
} // namespace

/**
 * @brief [ComputeShaderParametersTest] 매개변수 구조체의 칸이 선언 순서의 줄(이름 · 종류)로 보이고, 넣은 값이 그 줄에 실린다
 * @details 서수 열거와 이름 표를 따로 두던 때는 표가 줄 수 · 순서를 맞췄다. 지금은 칸 선언이 곧 줄이다. 변이: 줄 수를 구조체 크기에서 세지 않으면 끝 칸이 빠진다.
 */
SW_TEST_CASE( ComputeShaderParametersTest, StructMembersAreTheTableRows )
{
    const ComputeShaderParameterTable declaration = ComputeShaderParameterTable::ofType<TestComputeShader>();
    SW_REQUIRE_EQUAL( 4u, declaration._count );
    SW_EXPECT_EQUAL( string_view( "g_Input" ), string_view( declaration._pParameter[0]._pName ) );
    SW_EXPECT_EQUAL( string_view( "g_Extra" ), string_view( declaration._pParameter[1]._pName ) );
    SW_EXPECT_EQUAL( string_view( "g_OutputRW" ), string_view( declaration._pParameter[2]._pName ) );
    SW_EXPECT_EQUAL( string_view( "g_NotInThisVariant" ), string_view( declaration._pParameter[3]._pName ) );
    SW_EXPECT_TRUE( declaration._pParameter[1]._type == RHIShaderSlotType::ShaderResource );
    SW_EXPECT_TRUE( declaration._pParameter[2]._type == RHIShaderSlotType::UnorderedAccess );
    SW_EXPECT_EQUAL( static_cast<uint32>( kInvalidDescriptorIndex ), declaration._pParameter[2]._value ); // 선언은 값을 채우지 않는다

    ComputeShaderParameters<TestComputeShader> parameters;
    parameters._output                       = RHIUnorderedAccessIndex{ 7 };
    const TestComputeShader&          values = parameters;
    const ComputeShaderParameterTable filled = ComputeShaderParameterTable::of( values );
    SW_EXPECT_EQUAL( 7u, filled._pParameter[2]._value );
    SW_EXPECT_EQUAL( static_cast<uint32>( kInvalidDescriptorIndex ), filled._pParameter[0]._value );
}

/** @brief [ComputeShaderParametersTest] 이름을 리플렉션 레지스터로 풀어 그 번호에 건다 — 표의 순서와 레지스터 순서가 달라도. 변이: 서수를 번호로 쓰면 칸이 어긋난다. */
SW_TEST_CASE( ComputeShaderParametersTest, BindsByReflectedRegister )
{
    using Util                       = ComputeShaderParametersTestUtil;
    const ShaderBindingLayout layout = Util::makeLayout( false );
    ComputePipeline           pipeline{};
    pipeline._pso = RHIPipelineStateHandle{ 40 };
    SW_REQUIRE_TRUE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", pipeline._bindings ) );

    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    ComputeShaderParameters<TestComputeShader> parameters;
    parameters._input  = RHIBufferSRVIndex{ 21 };
    parameters._output = RHIUnorderedAccessIndex{ 22 };
    parameters._unused = RHIUnorderedAccessIndex{ 23 }; // 이 변형의 셰이더가 읽지 않는다 — 걸지 않는다
    SW_REQUIRE_TRUE( parameters.apply( context, pipeline ) );

    const RHIShaderSlots& slots = context.getBindings().getSlots( RHIBindPoint::Compute );
    SW_EXPECT_TRUE( context.getBindings()._computePSO == RHIPipelineStateHandle{ 40 } );
    SW_REQUIRE_TRUE( slots.isBound( RHIShaderSlotType::ShaderResource, 3 ) );
    SW_EXPECT_TRUE( slots.get( RHIShaderSlotType::ShaderResource, 3 ) == RHIDescriptorIndex{ 21 } );
    SW_REQUIRE_TRUE( slots.isBound( RHIShaderSlotType::UnorderedAccess, 2 ) );
    SW_EXPECT_TRUE( slots.get( RHIShaderSlotType::UnorderedAccess, 2 ) == RHIDescriptorIndex{ 22 } );
    for ( uint32 slot = 0; slot < RHIShaderSlots::kUnorderedAccessCount; ++slot )
    {
        SW_EXPECT_TRUE( slots.isBound( RHIShaderSlotType::UnorderedAccess, slot ) == false || slots.get( RHIShaderSlotType::UnorderedAccess, slot ) != RHIDescriptorIndex{ 23 } );
    }
}

/** @brief [ComputeShaderParametersTest] 셰이더가 선언한 버퍼를 표가 모르면 풀지 않는다 — 그 PSO 는 쓰지 않는다. 변이: 모르는 이름을 건너뛰면 걸지 않은 칸을 읽는 디스패치가 생긴다. */
SW_TEST_CASE( ComputeShaderParametersTest, UndeclaredShaderResourceFailsResolve )
{
    using Util                       = ComputeShaderParametersTestUtil;
    const ShaderBindingLayout layout = Util::makeLayout( true );
    ComputeShaderBindings     bindings;
    SW_EXPECT_LOG( "ComputeShaderBindings.UndeclaredParameter" );
    SW_EXPECT_FALSE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", bindings ) );
}

/**
 * @brief [ComputeShaderParametersTest] 공용 도우미가 선언한 에뮬 RW 칸(g_SwRWSlot1 · 2)은 표에 없어도 푼다 — 번호로 고르는 칸이라 패스는 쓰는 칸만 적는다
 * @details vfx_simulate 가 칸 0 만 적었는데 도우미가 셋을 모두 선언해 DX11 · GL 에서 PSO 를 버렸다. 변이: 이름 접두를 보지 않으면 이 케이스가 풀지 못한다.
 */
SW_TEST_CASE( ComputeShaderParametersTest, EmulatedRwSlotsOutsideTheTableResolve )
{
    using Util = ComputeShaderParametersTestUtil;
    ShaderReflectionData reflection{};
    Util::addResource( reflection, "g_Input", ShaderBindingType::StructuredBuffer, 3 );
    Util::addResource( reflection, "g_Extra", ShaderBindingType::StructuredBuffer, 1 );
    Util::addResource( reflection, "g_OutputRW", ShaderBindingType::RwStructuredBuffer, 2 );
    Util::addResource( reflection, "g_SwRWSlot1", ShaderBindingType::RwTexture, 5 );
    Util::addResource( reflection, "g_SwRWSlot2", ShaderBindingType::RwTexture, 6 );
    vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
    listStage.push_back( { ShaderStage::Compute, &reflection } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );
    ComputeShaderBindings     bindings;
    SW_EXPECT_TRUE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", bindings ) );
}

/** @brief [ComputeShaderParametersTest] 셰이더 메시지 링은 표에 없어도 푼다. 링은 컨텍스트가 PSO 를 걸 때 건다. 변이: 링을 모르는 자원으로 보면 메시지를 쓰는 컴퓨트마다 표에 줄이 필요하다. */
SW_TEST_CASE( ComputeShaderParametersTest, MessageRingOutsideTheTableResolves )
{
    using Util = ComputeShaderParametersTestUtil;
    ShaderReflectionData reflection{};
    Util::addResource( reflection, "g_OutputRW", ShaderBindingType::RwStructuredBuffer, 2 );
    Util::addResource( reflection, shaderslot::resname::kGPUMessageRing, ShaderBindingType::RwStructuredBuffer, shaderslot::kGPUMessageUAV );
    vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
    listStage.push_back( { ShaderStage::Compute, &reflection } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );
    ComputeShaderBindings     bindings;
    SW_EXPECT_TRUE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", bindings ) );
}

/** @brief [ComputeShaderParametersTest] 표의 한 서수에 이름이 같은 자원 둘(RW 버퍼 u2, RW 텍스처 u5)이 오면 풀지 않는다. 변이: 검사를 빼면 뒤 레지스터가 앞을 덮고 풀린다. */
SW_TEST_CASE( ComputeShaderParametersTest, SameNameAtTwoRegistersFailsResolve )
{
    using Util = ComputeShaderParametersTestUtil;
    ShaderReflectionData reflection{};
    Util::addResource( reflection, "g_Input", ShaderBindingType::StructuredBuffer, 3 );
    Util::addResource( reflection, "g_Extra", ShaderBindingType::StructuredBuffer, 1 );
    Util::addResource( reflection, "g_OutputRW", ShaderBindingType::RwStructuredBuffer, 2 );
    Util::addResource( reflection, "g_OutputRW", ShaderBindingType::RwTexture, 5 );
    vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
    listStage.push_back( { ShaderStage::Compute, &reflection } );
    const ShaderBindingLayout layout = ShaderBindingLayout::make( listStage );
    ComputeShaderBindings     bindings;
    SW_EXPECT_LOG( "ComputeShaderBindings.DuplicateParameter" );
    SW_EXPECT_FALSE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", bindings ) );
}

/** @brief [ComputeShaderParametersTest] 다른 모듈의 같은 표로 푼 PSO 에도 건다. 결함이면 엔진이 푼 PSO 를 DevTools(GPU NaN 검사)가 걸지 못해 검사가 조용히 멈춘다 */
SW_TEST_CASE( ComputeShaderParametersTest, SameTableAtAnotherAddressIsApplied )
{
    using Util                       = ComputeShaderParametersTestUtil;
    const ShaderBindingLayout layout = Util::makeLayout( false );
    ComputePipeline           pipeline{};
    pipeline._pso = RHIPipelineStateHandle{ 42 };
    SW_REQUIRE_TRUE( ComputeShaderParameterTable::ofType<TestComputeShader>()._pParameter != ComputeShaderParameterTable::ofType<TestComputeShaderInAnotherModule>()._pParameter );
    SW_REQUIRE_TRUE( ComputeShaderBindings::tryResolve( layout, ComputeShaderParameterTable::ofType<TestComputeShader>(), "test.hlsl", pipeline._bindings ) );
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_TRUE( ComputeShaderParameters<TestComputeShaderInAnotherModule>{}.apply( context, pipeline ) );
}

/** @brief [ComputeShaderParametersTest] 다른 셰이더 형식의 표로 푼 PSO 에는 걸지 않는다. 변이: 표를 대조하지 않으면 남의 서수로 칸을 고른다. */
SW_TEST_CASE( ComputeShaderParametersTest, PipelineResolvedForAnotherShaderIsNotApplied )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    ComputePipeline             pipeline{};
    pipeline._pso = RHIPipelineStateHandle{ 41 }; // 표로 풀지 않은 PSO
    SW_EXPECT_LOG( "ComputeShaderBindings.PipelineTableMismatch" );
    SW_EXPECT_FALSE( ComputeShaderParameters<TestComputeShader>{}.apply( context, pipeline ) );
}

SW_TEST_FILE_END()
