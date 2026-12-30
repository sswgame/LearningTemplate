#include "pch.h"

#include "Engine/Gameplay/Dialogue/DialogueCursor.h"

#include "Core/String/StringBuilder.h"

namespace sw
{
    optional<uint32> DialogueCursor::step( const DialogueGraphAsset& asset, const DialogueAssetNode& node, const DialogueStepInput& input )
    {
        const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( node._type );
        if ( pInfo == nullptr )
            return nullopt;

        const DialogueOutputInfo& output = DialogueGraphAsset::getOutputInfo( pInfo->_output );
        if ( output._selectPin == nullptr )
            return nullopt;
        const optional<uint32> nextID = asset.findLinkedNodeID( node._id, output._selectPin( input ) );
        return nextID.has_value() == false && output._bFallbackToOut ? asset.findDefaultNextNodeID( node._id ) : nextID;
    }

    DialogueAssetNode DialogueCursor::makeNode( DialogueAssetNodeType type, uint32 nodeID )
    {
        DialogueAssetNode node{};
        node._id   = nodeID;
        node._type = type;

        const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( type );
        if ( pInfo == nullptr )
            return node;

        if ( pInfo->_pBodyField != nullptr )
            node.*pInfo->_pBodyField = pInfo->_pDefaultBody;

        node._listChoice.reserve( pInfo->_defaultChoiceCount );
        for ( uint32 choiceIndex = 0; choiceIndex < pInfo->_defaultChoiceCount; ++choiceIndex )
        {
            StringBuilder<constant::buffer::kMax32> choiceBuilder;
            choiceBuilder.append( "Option " );
            choiceBuilder.append( choiceIndex + 1 );
            node._listChoice.emplace_back( choiceBuilder.c_str() );
        }
        return node;
    }
} // namespace sw
