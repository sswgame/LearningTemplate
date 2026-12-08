#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Compile/ShaderSourceResolver.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    /** @brief @p sourceID 의 DX12 바이너리 폴더입니다. `shaders` 칸이 없으면 빈 글입니다. */
    string makeDX12BinFolder( string_view sourceID )
    {
        const optional<ShaderBinaryLocation> location = ShaderBinaryLocation::make( ShaderSourceID{ sourceID }, RHIBackend::DirectX12 );
        return location.has_value() ? location->_binFolder : string{};
    }
} // namespace

SW_TEST_CASE( ShaderBinaryLocationTest, BinFolderSitsUnderTheFirstShadersComponent )
{
    const string                             rhi = string( ShaderCooker::getSubfolderForFormat( RHIBackend::DirectX12 ) );
    StringBuilder<constant::buffer::kMax128> expected;
    expected.appendFormat( "engine/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinFolder( "engine/shaders/forward_lit.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "engine/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinFolder( "engine/shaders/sub/x.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "game/playground/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinFolder( "game/playground/shaders/x.hlsl" ), string( expected.view() ) );
    expected.clear();
    expected.appendFormat( "mounted/myshaders/shaders/bin/%#", rhi );
    SW_EXPECT_EQUAL( makeDX12BinFolder( "mounted/myshaders/shaders/x.hlsl" ), string( expected.view() ) ); // `myshaders` 는 shaders 칸이 아니다
}

SW_TEST_CASE( ShaderBinaryLocationTest, IDWithoutADomainShadersFolderHasNoLocation )
{
    SW_EXPECT_TRUE( makeDX12BinFolder( "shaders/x.hlsl" ).empty() );          // 도메인 없음
    SW_EXPECT_TRUE( makeDX12BinFolder( "engine/myshaders/x.hlsl" ).empty() ); // shaders 칸 없음
    SW_EXPECT_TRUE( makeDX12BinFolder( "engine/shaders" ).empty() );          // 파일 없음
    SW_EXPECT_TRUE( makeDX12BinFolder( "" ).empty() );
}

SW_TEST_CASE( ShaderBinaryLocationTest, DomainFolderMatchesTheSourceRule )
{
    // 쿠킹 판정(도메인마다)과 쿠커 출력(소스마다)이 같은 자리를 본다.
    const ShaderBinaryLocation domain = ShaderBinaryLocation::makeForDomain( "game/playground", RHIBackend::DirectX12 );
    SW_EXPECT_EQUAL( domain._binFolder, makeDX12BinFolder( "game/playground/shaders/x.hlsl" ) );
}

/**
 * @brief [ShaderBinaryLocationTest] 셰이더 폴더 이름은 그 형식으로 되돌아간다 — 쿠킹 표의 모든 형식이 왕복하고, 표에 없는 이름 · 빈 이름은 Count 다
 */
SW_TEST_CASE( ShaderBinaryLocationTest, SubfolderNameMapsBackToItsFormat )
{
    for ( uint32 formatIndex = 0; formatIndex < static_cast<uint32>( RHIBackend::Count ); ++formatIndex )
    {
        const RHIBackend format = static_cast<RHIBackend>( formatIndex );
        SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( ShaderCooker::getSubfolderForFormat( format ) ) == format );
    }
    SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( "not-a-backend" ) == RHIBackend::Count );
    SW_EXPECT_TRUE( ShaderCooker::getFormatForSubfolder( "" ) == RHIBackend::Count );
}

/** @brief [ShaderBinaryLocationTest] 바이너리 자리에서 형식을 되찾는다 — 만든 자리는 왕복하고, 도메인을 뗀 팩 안 경로도 받으며, 자리 규칙 밖은 바이너리가 아니다 */
SW_TEST_CASE( ShaderBinaryLocationTest, BinaryPathMapsBackToItsFormat )
{
    const ShaderBinaryLocation location = ShaderBinaryLocation::makeForDomain( "game/playground", RHIBackend::DirectX12 );
    const optional<RHIBackend> made = ShaderBinaryLocation::findBinaryFormat( location.makeFileID( "lit_ps.dxil" ).view() );
    SW_EXPECT_TRUE( made.has_value() && *made == RHIBackend::DirectX12 );
    StringBuilder<constant::buffer::kMax128> inPack;
    inPack.appendFormat( "shaders/bin/%#/lit_ps.dxil", ShaderCooker::getSubfolderForFormat( RHIBackend::DirectX12 ) );
    const optional<RHIBackend> packed = ShaderBinaryLocation::findBinaryFormat( inPack.view() );
    SW_EXPECT_TRUE( packed.has_value() && *packed == RHIBackend::DirectX12 );
    SW_EXPECT_FALSE( ShaderBinaryLocation::findBinaryFormat( "engine/shaders/bin/not-a-backend/x.bin" ).has_value() );
    SW_EXPECT_FALSE( ShaderBinaryLocation::findBinaryFormat( "engine/shaders/forward_lit.hlsl" ).has_value() );
    SW_EXPECT_FALSE( ShaderBinaryLocation::findBinaryFormat( "engine/myshaders/bin/dx12/x.bin" ).has_value() ); // `myshaders` 는 shaders 칸이 아니다
    SW_EXPECT_FALSE( ShaderBinaryLocation::findBinaryFormat( location._binFolder ).has_value() ); // 폴더 자신은 파일이 아니다
}
