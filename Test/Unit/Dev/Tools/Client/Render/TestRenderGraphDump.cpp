// RenderGraphDumpTest — 개발 명령 `render.graph` 가 답하는 글에 레벨 · 패스 · 자원이 든다(nogpu).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/Render/RenderGraphDump.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderGraphDump )

using namespace sw;

/**
 * @brief [RenderGraphDumpTest] 컴파일된 순서를 레벨 · 패스 · 읽고 쓰는 자원으로 적는다(개발 명령 `render.graph` 가 답하는 글)
 */
SW_TEST_CASE( RenderGraphDumpTest, DescribeCompiledOrderListsLevelsAndResources )
{
    RenderGraph graph;
    SW_EXPECT_TRUE( RenderGraphDump::describeCompiledOrder( graph ).find( "not compiled" ) != string::npos );
    const hashed_string sceneColor( "SceneColor" );
    graph.addPass( hashed_string( "Geometry" ), { RenderGraphRenderTarget{ sceneColor } } );
    graph.addPass( hashed_string( "Bloom" ), { RenderGraphTextureSRV{ sceneColor }, RenderGraphRenderTarget{ hashed_string( "BloomOut" ) } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const string text = RenderGraphDump::describeCompiledOrder( graph );
    for ( const utf8* pExpected : { "2 passes in 2 levels", "level 0", "Geometry  reads [] writes [SceneColor]", "level 1", "Bloom  reads [SceneColor] writes [BloomOut]" } )
    {
        StringBuilder<constant::buffer::kMax1024> message;
        message.appendFormat( "missing: %#\n%#", pExpected, text );
        SW_EXPECT_TRUE_MSG( text.find( pExpected ) != string::npos, message.view() );
    }
}

SW_TEST_FILE_END()
