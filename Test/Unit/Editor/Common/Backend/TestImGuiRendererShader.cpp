/**
 * @file TestImGuiRendererShader.cpp
 * @brief ImGui 렌더러와 셰이더(imgui.hlsl)가 같은 정점 칸 수를 쓰는지 봅니다.
 * @details 에디터 셰이더 상수는 엔진의 셰이더 ↔ C++ 계약(binding_slots.hlsli)에 두지 않는다(엔진이 에디터 값을 품게 된다). 그래서 셰이더 글을 읽어 대조한다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

#include <imgui.h>

SW_TEST_FILE_BEGIN( TestImGuiRendererShader )

using namespace sw;

/**
 * @brief [ImGuiRendererShaderTest] imgui.hlsl 의 kImGuiVertexWords 가 ImDrawVert 하나의 uint 칸 수와 같다
 * @details 어긋나면 셰이더가 정점을 엉뚱한 칸에서 읽어 에디터 UI 가 깨진다. C++ 쪽 칸 수는 ImGuiRenderer.cpp 의 static_assert 가 sizeof( ImDrawVert ) 와 묶는다.
 */
SW_TEST_CASE( ImGuiRendererShaderTest, VertexWordsMatchImDrawVert )
{
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    SW_REQUIRE_FALSE( projectRoot.empty() );
    string shaderText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( projectRoot.join( "Content/editor/resource/shaders/imgui.hlsl" ), shaderText ).has_value() );

    string declaration = "static const uint kImGuiVertexWords = ";
    StringUtil::appendNumber( declaration, static_cast<uint32>( sizeof( ImDrawVert ) / sizeof( uint32 ) ) );
    declaration += "u;";
    SW_EXPECT_TRUE_MSG( string_view( shaderText ).find( string_view( declaration ) ) != string_view::npos, declaration.c_str() );
}

SW_TEST_FILE_END()
