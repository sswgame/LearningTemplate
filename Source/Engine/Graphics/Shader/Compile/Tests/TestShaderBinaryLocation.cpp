#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Compile/ShaderSourceResolver.h"

using namespace sw;

namespace
{
    /** @brief @p sourceID 의 DX12 바이너리 폴더입니다. `shaders` 칸이 없으면 빈 글입니다. */
    string makeDX12BinDirectory( string_view sourceID )
    {
        const optional<ShaderBinaryLocation> location = ShaderBinaryLocation::make( ShaderSourceID{ sourceID }, ShaderTargetFormat::DXIL_D3D12 );
        return location.has_value() ? location->_binDirectory : string{};
    }
} // namespace

SW_TEST_CASE( ShaderBinaryLocationTest, BinFolderSitsUnderTheFirstShadersComponent )
{
    const string                             rhi = string( ShaderCooker::getSubfolderForFormat( ShaderTargetFormat::DXIL_D3D12 ) );
    StringBuilder<constant::buffer::kMax128> expected;
    expected.appendFormat( "engine/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinDirectory( "engine/shaders/forward_lit.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "engine/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinDirectory( "engine/shaders/sub/x.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "game/playground/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinDirectory( "game/playground/shaders/x.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "mounted/myshaders/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinDirectory( "mounted/myshaders/shaders/x.hlsl" ), string( expected.view() ) ); // `myshaders` 는 shaders 칸이 아니다
}

SW_TEST_CASE( ShaderBinaryLocationTest, IDWithoutADomainShadersFolderHasNoLocation )
{
    SW_EXPECT_TRUE( makeDX12BinDirectory( "shaders/x.hlsl" ).empty() );          // 도메인 없음
    SW_EXPECT_TRUE( makeDX12BinDirectory( "engine/myshaders/x.hlsl" ).empty() ); // shaders 칸 없음
    SW_EXPECT_TRUE( makeDX12BinDirectory( "engine/shaders" ).empty() );          // 파일 없음
    SW_EXPECT_TRUE( makeDX12BinDirectory( "" ).empty() );
}

SW_TEST_CASE( ShaderBinaryLocationTest, DomainFolderMatchesTheSourceRule )
{
    // 쿠킹 판정(도메인마다)과 쿠커 출력(소스마다)이 같은 자리를 본다.
    const ShaderBinaryLocation domain = ShaderBinaryLocation::makeForDomain( "game/playground", ShaderTargetFormat::DXIL_D3D12 );
    SW_EXPECT_EQUAL( domain._binDirectory, makeDX12BinDirectory( "game/playground/shaders/x.hlsl" ) );
}

/**
 * @brief [ShaderBinaryLocationTest] 셰이더 폴더 이름은 그 형식으로 되돌아간다 — 쿠킹 표의 모든 형식이 왕복하고, 표에 없는 이름 · 빈 이름은 Count 다
 */
SW_TEST_CASE( ShaderBinaryLocationTest, SubfolderNameMapsBackToItsFormat )
{
    for ( uint32 formatIndex = 0; formatIndex < static_cast<uint32>( ShaderTargetFormat::Count ); ++formatIndex )
    {
        const ShaderTargetFormat format = static_cast<ShaderTargetFormat>( formatIndex );
        SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( ShaderCooker::getSubfolderForFormat( format ) ) == format );
    }
    SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( "not-a-backend" ) == ShaderTargetFormat::Count );
    SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( "" ) == ShaderTargetFormat::Count );
}
