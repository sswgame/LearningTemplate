/**
 * @file TestShaderParameterBinder.cpp
 * @brief 뷰 · 프레임 상수 버퍼를 패스들이 나눠 거는 길(`ShaderParameterBinder::resolveSharedConstantBuffer`)입니다 — 뷰 칸을 고쳐 쓰지 않은 패스는 올린 슬롯을 그대로 걸고, 고쳐 쓴 패스는 알린다.
 */
#include "pch.h"

#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantRing.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"
#include "Engine/Rendering/Renderer/Frame/Resource/ShaderParameterBinder.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestShaderParameterBinder )

using namespace sw;

namespace
{
    /** @brief 링 · 리스트 · 시드를 갖춘 뷰 하나입니다. 패스는 시드의 사본으로 ViewCB 를 찾는다(`FrameGraphExecutor::onGraphPassExecute` 와 같은 모양). */
    struct SharedConstantBufferFixture
    {
        test::FakeRHIDevice       _device;
        test::FakeRHICommandList  _commands{ 0 };
        EngineConstantRing        _ring;
        SharedConstantBufferTable _viewCbTable; ///< 뷰마다의 기록이 가지는 표(`FrameGraphExecutor::ViewRecord`)
        FrameResourceRegistry     _registry;
        EngineConstantValues     _seed;
        ShaderEngineCbPlan       _viewPlan;
        hashed_string            _passValueName{ "g_TestPassValue" }; ///< 표에 없는 이름 — PassCB 칸으로 센다

        /** @brief 링을 열고, 뷰 칸 `g_ViewPosition` 과 그 뒤에 패스 값 칸 하나를 든 ViewCB 배치를 짓습니다. */
        bool begin()
        {
            if ( _ring.initialize( &_device ) == false )
                return false;
            _ring.beginFrame();
            _seed.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ViewPosition ), float4{ 1.0f, 2.0f, 3.0f, 0.0f } );

            ShaderEngineCbPlan::Member position{};
            position._valueKey = EngineConstantNames::getBuiltin().get( EngineConstant::ViewPosition );
            position._offset   = 0;
            position._size     = static_cast<uint32>( sizeof( float4 ) );
            ShaderEngineCbPlan::Member passValue{};
            passValue._valueKey = _passValueName;
            passValue._offset   = static_cast<uint32>( sizeof( float4 ) );
            passValue._size     = static_cast<uint32>( sizeof( uint32 ) );
            _viewPlan._listMember.push_back( position );
            _viewPlan._listMember.push_back( passValue );
            _viewPlan._size       = static_cast<uint32>( sizeof( float4 ) * 2u );
            _viewPlan._layoutHash = 0x51u;
            return true;
        }

        /** @brief 값 @p values 를 든 패스가 ViewCB 를 찾습니다. */
        RHIBufferSRVIndex resolve( const EngineConstantValues& values, const utf8* pPassName )
        {
            return ShaderParameterBinder::resolveSharedConstantBuffer( _commands, EngineConstantBuffer::View, _viewPlan, _viewPlan._layoutHash, _registry, values, _viewCbTable, _ring,
                                                                       hashed_string{ pPassName } );
        }
    };
} // namespace

/**
 * @brief [ShaderParameterBinderTest] 뷰 칸을 고쳐 쓰지 않은 패스는 첫 패스가 올린 ViewCB 슬롯을 그대로 건다 — 바이트를 다시 만들어 견주지 않는다
 * @details 둘째 패스는 뷰 칸이 아닌 값(표에 없는 이름)만 다르다. 변이: 바이트를 다시 만들어 견주면 올린 바이트와 달라 `ShaderParameterBinder.SharedConstantBufferRewritten`
 *          오류가 나고(적지 않은 오류 로그) 케이스가 진다 — 패스마다 ViewCB · FrameCB 를 다시 채우던 비용이 돌아온 것이다.
 */
SW_TEST_CASE( ShaderParameterBinderTest, PassWithUntouchedViewConstantsBindsTheUploadedSlot )
{
    SharedConstantBufferFixture fixture;
    SW_REQUIRE_TRUE( fixture.begin() );

    EngineConstantValues first = fixture._seed;
    first.setUint( fixture._passValueName, 1u );
    const RHIBufferSRVIndex uploaded = fixture.resolve( first, "First" );
    SW_EXPECT_TRUE( uploaded != kInvalidDescriptorIndex );

    EngineConstantValues second = fixture._seed;
    second.setUint( fixture._passValueName, 2u );
    SW_EXPECT_TRUE( fixture.resolve( second, "Second" ) == uploaded );

    // 다음 뷰는 제 ViewCB 를 새로 올린다(값 번호가 같아도 앞 뷰의 슬롯을 걸지 않는다)
    fixture._viewCbTable.reset();
    SW_EXPECT_TRUE( fixture.resolve( second, "NextView" ) != uploaded );
    fixture._ring.release( &fixture._device );
}

/**
 * @brief [ShaderParameterBinderTest] 뷰 칸을 고쳐 쓴 패스는 올린 슬롯을 걸되(그 값은 셰이더에 닿지 않는다) 그 칸을 PassCB 로 옮기라는 오류를 남긴다
 * @details 변이: 값 번호만 보고 넘기면(바이트를 견주지 않으면) 오류가 나지 않아 `SW_EXPECT_LOG` 가 진다.
 */
SW_TEST_CASE( ShaderParameterBinderTest, PassThatRewroteAViewConstantIsReported )
{
    SW_EXPECT_LOG( "ShaderParameterBinder.SharedConstantBufferRewritten" );
    SharedConstantBufferFixture fixture;
    SW_REQUIRE_TRUE( fixture.begin() );

    const RHIBufferSRVIndex uploaded = fixture.resolve( fixture._seed, "First" );
    SW_EXPECT_TRUE( uploaded != kInvalidDescriptorIndex );

    EngineConstantValues rewritten = fixture._seed;
    rewritten.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::ViewPosition ), float4{ 9.0f, 2.0f, 3.0f, 0.0f } );
    SW_EXPECT_TRUE( fixture.resolve( rewritten, "Rewriter" ) == uploaded );
    fixture._ring.release( &fixture._device );
}

/**
 * @brief [ShaderParameterBinderTest] bindless 번호 칸이 있는 배치는 값 번호가 같아도 바이트를 다시 만들어 견준다 — 번호 칸의 바이트는 패스의 레지스트리에 달렸다
 * @details 바이트 차이는 뷰 칸이 아닌 값으로 낸다. 변이: `_bHasIndexField` 를 보지 않고 값 번호만으로 넘기면 오류가 나지 않아 `SW_EXPECT_LOG` 가 진다.
 */
SW_TEST_CASE( ShaderParameterBinderTest, LayoutWithIndexFieldIsRefilledEvenAtTheSameVersion )
{
    SW_EXPECT_LOG( "ShaderParameterBinder.SharedConstantBufferRewritten" );
    SharedConstantBufferFixture fixture;
    SW_REQUIRE_TRUE( fixture.begin() );
    fixture._viewPlan._bHasIndexField = true;

    EngineConstantValues first = fixture._seed;
    first.setUint( fixture._passValueName, 1u );
    const RHIBufferSRVIndex uploaded = fixture.resolve( first, "First" );

    EngineConstantValues second = fixture._seed;
    second.setUint( fixture._passValueName, 2u );
    SW_EXPECT_TRUE( fixture.resolve( second, "Second" ) == uploaded );
    fixture._ring.release( &fixture._device );
}

SW_TEST_FILE_END()
