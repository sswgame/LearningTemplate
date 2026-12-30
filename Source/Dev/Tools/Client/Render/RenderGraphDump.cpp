#include "pch.h"

#include "Dev/Tools/Client/Render/RenderGraphDump.h"

#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    string RenderGraphDump::describeCompiledOrder( const RenderGraph& graph )
    {
        const vector<vector<hashed_string>>& listLevel = graph.getExecutionLevels();
        if ( listLevel.empty() )
            return "render graph: not compiled (or the last compile failed)\n";

        StringBuilder<constant::buffer::kMax8192> out;
        out.appendFormat( "render graph: %# passes in %# levels (passes in one level record in parallel)\n",
                          graph.getCompiledPassCount(), static_cast<uint32>( listLevel.size() ) );
        const auto appendNames = [&out]( const vector<hashed_string>& listName )
        {
            StringUtil::appendJoined( out, listName, ", ", []( const hashed_string& name )
            { return name.c_str(); } );
        };
        for ( size_t levelIndex = 0; levelIndex < listLevel.size(); ++levelIndex )
        {
            out.appendFormat( "  level %#\n", static_cast<uint32>( levelIndex ) );
            for ( const hashed_string& passName : listLevel[levelIndex] )
            {
                const RenderGraph::Node* pNode = graph.findNode( passName );
                out.appendFormat( "    %#", passName.c_str() );
                if ( pNode == nullptr )
                {
                    out.append( "\n" );
                    continue;
                }
                out.append( "  reads [" );
                appendNames( pNode->_listInput );
                out.append( "] writes [" );
                appendNames( pNode->_listOutput );
                out.append( "]\n" );
            }
        }
        return out.toString();
    }
} // namespace sw
