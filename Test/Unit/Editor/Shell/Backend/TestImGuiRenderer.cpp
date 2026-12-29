/**
 * @file TestImGuiRenderer.cpp
 * @brief ImGui 렌더러가 그리기 목록을 버퍼 칸에 놓는 차례(`ImGuiRenderer::writeDrawLists`)입니다 — 업로드 메모리에 바로 쓰는 본문이라 디바이스 없이 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Editor/Shell/Backend/ImGuiRenderer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <imgui.h>

SW_TEST_FILE_BEGIN( TestImGuiRenderer )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ImGuiRendererTestAccess @brief `ImGuiRenderer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ImGuiRendererTestAccess
    {
        static constexpr const utf8* kWriteDrawLists = "writeDrawLists";

        static void writeDrawLists( const vector<ImDrawData*>& listDrawData, uint32* pDestination ) { test::ReflectedMethod<void( const vector<ImDrawData*>&, uint32* )>::callStatic<ImGuiRenderer>( kWriteDrawLists, listDrawData, pDestination ); }
    };

    struct ImGuiRendererTestUtil
    {
        /** @brief @p outList 에 정점 @p vertexCount 개(색 칸에 @p firstNumber 부터의 번호)와 인덱스 @p indexCount 개(@p firstNumber 부터)를 넣습니다. */
        static void addGeometry( ImDrawList& outList, uint32 firstNumber, uint32 vertexCount, uint32 indexCount )
        {
            for ( uint32 index = 0; index < vertexCount; ++index )
            {
                ImDrawVert vertex{};
                vertex.col = firstNumber + index;
                outList.VtxBuffer.push_back( vertex );
            }
            for ( uint32 index = 0; index < indexCount; ++index )
            {
                outList.IdxBuffer.push_back( static_cast<ImDrawIdx>( firstNumber + index ) );
            }
        }
    };
} // namespace

/**
 * @brief [ImGuiRendererTest] 목록마다 정점(uint 다섯) 뒤에 인덱스가 uint 하나에 둘씩 이어지고, 홀수 인덱스의 남는 반 칸은 0 이며, 다음 목록은 바로 그 뒤 칸에서 시작한다
 * @details `prepareFrame` 도 같은 순회(`forEachDrawList`)로 목록의 시작 칸(정점 칸 · 인덱스 반 칸)을 정해 셰이더에 넘긴다. 변이: 인덱스를 정점 앞에 쓰거나 목록 사이에 칸을 남기면 UI 가 엉뚱한 정점으로 그려진다.
 */
SW_TEST_CASE( ImGuiRendererTest, DrawListsArePackedAsVerticesThenIndexPairs )
{
    ImDrawList first( nullptr );
    ImDrawList second( nullptr );
    ImGuiRendererTestUtil::addGeometry( first, 10u, 2u, 3u );  // 정점 2(10 칸) + 인덱스 3(2 칸, 반 칸이 남는다)
    ImGuiRendererTestUtil::addGeometry( second, 20u, 1u, 2u ); // 정점 1(5 칸) + 인덱스 2(1 칸)
    ImDrawData drawData;
    drawData.CmdLists.push_back( &first );
    drawData.CmdLists.push_back( &second );
    vector<ImDrawData*> listDrawData;
    listDrawData.push_back( nullptr ); // 없는 목록(캡처가 없는 프레임)은 건너뛴다
    listDrawData.push_back( &drawData );

    constexpr uint32 kVertexWords = static_cast<uint32>( sizeof( ImDrawVert ) / sizeof( uint32 ) );
    constexpr uint32 kFirstWords  = 2u * kVertexWords + 2u;
    constexpr uint32 kWordCount   = kFirstWords + kVertexWords + 1u;
    constexpr uint32 kUntouched   = 0xDEADBEEFu;
    vector<uint32>   listWord( kWordCount + 1u, kUntouched ); // 끝 칸은 넘겨 쓰는지 본다
    ImGuiRendererTestAccess::writeDrawLists( listDrawData, listWord.data() );

    // 첫 목록: 정점 둘의 색 칸(정점의 마지막 칸), 이어서 인덱스 10 · 11 과 12 · (빈 반 칸)
    SW_EXPECT_EQUAL( 10u, listWord[kVertexWords - 1u] );
    SW_EXPECT_EQUAL( 11u, listWord[2u * kVertexWords - 1u] );
    SW_EXPECT_EQUAL( 10u | ( 11u << 16u ), listWord[2u * kVertexWords] );
    SW_EXPECT_EQUAL( 12u, listWord[2u * kVertexWords + 1u] );
    // 둘째 목록은 첫 목록 바로 뒤 칸이다
    SW_EXPECT_EQUAL( 20u, listWord[kFirstWords + kVertexWords - 1u] );
    SW_EXPECT_EQUAL( 20u | ( 21u << 16u ), listWord[kFirstWords + kVertexWords] );
    SW_EXPECT_EQUAL( kUntouched, listWord[kWordCount] );
}

SW_TEST_FILE_END()
