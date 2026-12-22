#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShaderReflectionLibrary )

using namespace sw;

// 리플렉션 매니페스트(ShaderReflectionLibrary) — 손으로 채운 리플렉션을 쓰고 다시 읽는다. 컴파일러 없음.

namespace
{
    struct ShaderReflectionLibraryTestUtil
    {
        static ShaderReflectionData makeReflection( string_view bufferName )
        {
            ShaderReflectionData reflection;
            ShaderBufferInfo     buffer;
            buffer._name      = string( bufferName );
            buffer._totalSize = 64;
            reflection._listConstantBuffer.push_back( std::move( buffer ) );
            reflection._groupSize._x      = 8;
            reflection._groupSharedBytes  = 4096;
            reflection._pushConstantBytes = 12;
            ShaderVertexInputInfo input{};
            input._semantic      = "TEXCOORD";
            input._semanticIndex = 1;
            input._location      = 3;
            reflection._listVertexInput.push_back( std::move( input ) );
            return reflection;
        }
    };
} // namespace

/**
 * @brief [ShaderReflectionLibraryTest] 내용이 같은 리플렉션은 파일에 한 번만 적히고, 읽은 항목은 한 벌을 함께 쓰며, 넣은 순서와 무관하게 같은 바이트다
 */
SW_TEST_CASE( ShaderReflectionLibraryTest, EqualReflectionsAreWrittenOnce )
{
    using Util = ShaderReflectionLibraryTestUtil;
    ShaderReflectionLibrary::EntryMap mapEntry;
    mapEntry.emplace( "b_ps.dxil", sw::make_shared<const ShaderReflectionData>( Util::makeReflection( "PassCB" ) ) );
    mapEntry.emplace( "a_vs.dxil", sw::make_shared<const ShaderReflectionData>( Util::makeReflection( "PassCB" ) ) );
    mapEntry.emplace( "c_cs.dxil", sw::make_shared<const ShaderReflectionData>( Util::makeReflection( "Other" ) ) );
    const AbsolutePath folder = test::makeScratchPath( "reflection_manifest" );
    SW_REQUIRE_TRUE( ShaderReflectionLibrary::save( mapEntry, folder ) );
    const AbsolutePath path = folder.join( ShaderReflectionLibrary::getManifestFileName() );
    vector<uint8>      firstBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, firstBytes ).has_value() );

    ShaderReflectionLibrary::EntryMap mapLoaded;
    SW_REQUIRE_TRUE( ShaderReflectionLibrary::loadManifestFile( path, mapLoaded ) );
    SW_REQUIRE_TRUE( mapLoaded.size() == 3 );
    SW_EXPECT_TRUE( mapLoaded["a_vs.dxil"] == mapLoaded["b_ps.dxil"] );
    SW_EXPECT_TRUE( mapLoaded["a_vs.dxil"] != mapLoaded["c_cs.dxil"] );
    SW_EXPECT_EQUAL( string( "Other" ), mapLoaded["c_cs.dxil"]->_listConstantBuffer.front()._name );
    SW_EXPECT_EQUAL( 8u, mapLoaded["c_cs.dxil"]->_groupSize._x );
    SW_EXPECT_EQUAL( 4096u, mapLoaded["c_cs.dxil"]->_groupSharedBytes );
    SW_EXPECT_EQUAL( 12u, mapLoaded["c_cs.dxil"]->_pushConstantBytes );
    // 정점 입력을 빠뜨리면 배포본의 입력 레이아웃이 비어 PSO 가 서지 않는다
    SW_REQUIRE_TRUE( mapLoaded["c_cs.dxil"]->_listVertexInput.size() == 1 );
    SW_EXPECT_EQUAL( string( "TEXCOORD" ), mapLoaded["c_cs.dxil"]->_listVertexInput.front()._semantic );
    SW_EXPECT_EQUAL( 1u, mapLoaded["c_cs.dxil"]->_listVertexInput.front()._semanticIndex );
    SW_EXPECT_EQUAL( 3u, mapLoaded["c_cs.dxil"]->_listVertexInput.front()._location );

    SW_REQUIRE_TRUE( ShaderReflectionLibrary::save( mapLoaded, folder ) );
    vector<uint8> secondBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, secondBytes ).has_value() );
    SW_EXPECT_TRUE( firstBytes == secondBytes );
}

/** @brief [ShaderReflectionLibraryTest] 잘린 매니페스트는 읽기를 거절하고 빈 항목을 남긴다 */
SW_TEST_CASE( ShaderReflectionLibraryTest, TruncatedManifestIsRejected )
{
    using Util = ShaderReflectionLibraryTestUtil;
    ShaderReflectionLibrary::EntryMap mapEntry;
    mapEntry.emplace( "a_vs.dxil", sw::make_shared<const ShaderReflectionData>( Util::makeReflection( "PassCB" ) ) );
    const AbsolutePath folder = test::makeScratchPath( "reflection_manifest" );
    SW_REQUIRE_TRUE( ShaderReflectionLibrary::save( mapEntry, folder ) );
    const AbsolutePath path = folder.join( ShaderReflectionLibrary::getManifestFileName() );
    vector<uint8>      bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, bytes ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() - 1 ).has_value() );
    SW_EXPECT_LOG( "ShaderReflectionLibrary.ReflectionManifestCorrupt" );
    SW_EXPECT_FALSE( ShaderReflectionLibrary::loadManifestFile( path, mapEntry ) );
    SW_EXPECT_TRUE( mapEntry.empty() );
}

/** @brief [ShaderReflectionLibraryTest] 루트 상수 바이트는 SwRootConstants 블록의 마지막 멤버 끝이다(16 바이트로 올린 블록 크기가 아니다). 변이: `_totalSize` 를 쓰면 16 이 나온다. */
SW_TEST_CASE( ShaderReflectionLibraryTest, RootConstantBytesAreTheLastMemberEnd )
{
    ShaderReflectionData reflection;
    SW_EXPECT_EQUAL( 0u, reflection.findRootConstantBytes() ); // 블록이 없다

    ShaderBufferInfo pass;
    pass._name = "PassCB";
    pass._listVariable.push_back( ShaderVariableInfo{ "g_Far", 60, 4 } );
    reflection._listConstantBuffer.push_back( pass );
    ShaderBufferInfo root;
    root._name      = shaderslot::cbname::kRootConstants;
    root._totalSize = 16;
    root._listVariable.push_back( ShaderVariableInfo{ "g_Count", 0, 4 } );
    root._listVariable.push_back( ShaderVariableInfo{ "g_Slot", 8, 4 } );
    reflection._listConstantBuffer.push_back( root );
    SW_EXPECT_EQUAL( 12u, reflection.findRootConstantBytes() );
}

SW_TEST_FILE_END()
