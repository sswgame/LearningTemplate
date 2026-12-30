#include "pch.h"

#include "Engine/Gameplay/Dialogue/DialogueCursor.h"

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
} // namespace sw
