#include "pch.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Graph/DependencyGraph.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct DialogueGraphAssetInternal
        {
            static uint32 selectOutPin( const DialogueStepInput& ) { return DialogueGraphAsset::kPinOffsetOut; }

            static uint32 selectBranchPin( const DialogueStepInput& input ) { return input._bConditionMet ? DialogueGraphAsset::kPinOffsetTrue : DialogueGraphAsset::kPinOffsetFalse; }

            static uint32 selectChoicePin( const DialogueStepInput& input )
            {
                const bool bInRange = input._choiceIndex.has_value() && 0 <= *input._choiceIndex && *input._choiceIndex < DialogueGraphAsset::getMaxChoiceCount();
                return bInRange ? DialogueGraphAsset::kPinOffsetChoiceBase + static_cast<uint32>( *input._choiceIndex ) : DialogueGraphAsset::kPinOffsetOut;
            }

            static uint32 selectTestimonyPin( const DialogueStepInput& input )
            {
                if ( input._bPresent )
                    return DialogueGraphAsset::kPinOffsetPresent;
                return input._bPress ? DialogueGraphAsset::kPinOffsetPress : DialogueGraphAsset::kPinOffsetOut;
            }

            /** @brief 노드 @p node 가 오프셋 @p pinOffset 의 출력 핀을 가지는지입니다(종류 표의 출력 형태와 선택지 수가 정한다). */
            static bool hasOutputPin( const DialogueAssetNode& node, uint32 pinOffset )
            {
                const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( node._type );
                if ( pInfo == nullptr )
                    return false;
                const DialogueOutputInfo& output = DialogueGraphAsset::getOutputInfo( pInfo->_output );
                if ( output._selectPin == nullptr )
                    return false;
                if ( pinOffset == DialogueGraphAsset::kPinOffsetOut )
                    return true; // 출력이 있는 형태는 늘 기본 출력을 받는다
                for ( const DialogueOutputPin& pin : output._listPin )
                {
                    if ( pin._offset == pinOffset )
                        return true;
                }
                return output._bPinPerChoice && pinOffset >= DialogueGraphAsset::kPinOffsetChoiceBase && pinOffset - DialogueGraphAsset::kPinOffsetChoiceBase < node._listChoice.size();
            }

            /** @brief 입력을 기다리지 않고 지나가는 노드(시작 · 동작 · 분기)인지입니다. 이런 노드끼리 도는 고리는 러너가 한 프레임 안에서 끝없이 돈다. */
            static bool isImmediateNode( const DialogueAssetNode& node )
            {
                const DialogueNodeInfo* pInfo = DialogueGraphAsset::findNodeInfo( node._type );
                return pInfo != nullptr && ( pInfo->_flow == DialogueNodeFlow::PassThrough || pInfo->_flow == DialogueNodeFlow::Condition );
            }

            /**
             * @brief 기다림 없는 노드만으로 된 고리가 있으면 그 고리의 한 노드 id 를 돌려줍니다.
             * @details 링크 방향을 간선으로 둔 의존 그래프에서 기다림 없는 노드만 후보로 순환을 찾는다(후보는 번호 순, 간선은 링크 순).
             */
            [[nodiscard]] static optional<uint32> findInfiniteLoop( const DialogueGraphAsset& asset, const unordered_map<uint32, size_t>& mapNode )
            {
                const uint32    nodeCount = static_cast<uint32>( asset._listNode.size() );
                DependencyGraph graph{ nodeCount };
                for ( const DialogueAssetLink& link : asset._listLink )
                {
                    const auto from = mapNode.find( DialogueGraphAsset::decodePinNodeID( link._fromPin ) );
                    const auto to   = mapNode.find( DialogueGraphAsset::decodePinNodeID( link._toPin ) );
                    if ( from != mapNode.end() && to != mapNode.end() )
                        graph.addDependency( static_cast<uint32>( from->second ), static_cast<uint32>( to->second ) );
                }
                vector<uint32> listImmediate;
                for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
                {
                    if ( isImmediateNode( asset._listNode[nodeIndex] ) )
                        listImmediate.push_back( nodeIndex );
                }
                const vector<uint32> listCycle = graph.findCycle( listImmediate );
                if ( listCycle.empty() )
                    return nullopt;
                return asset._listNode[listCycle.front()]._id;
            }
        };
    } // namespace

    DialogueAssetNode DialogueAssetNode::make( DialogueAssetNodeType type, uint32 nodeID )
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

    bool DialogueGraphAsset::loadFromAsset( const AssetID& assetID )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        // 빈 id 는 "그래프 없음" 이다 — 읽기 오류로 알리지 않는다.
        if ( assetID.view().empty() )
        {
            *this = DialogueGraphAsset{};
            return false;
        }
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    bool DialogueGraphAsset::loadFromFile( const DiskPath& diskPath )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( diskPath.empty() )
        {
            *this = DialogueGraphAsset{};
            return false;
        }
        return ReflectedXMLFile::loadAssetFromDiskFile( diskPath, *this );
    }

    bool DialogueGraphAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        return ReflectedXMLFile::saveDesc( absPath, *this );
    }

    bool DialogueGraphAsset::loadFromDetachedText( string_view xml )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xml, "<dialogue graph text>", *this );
    }

    void DialogueGraphAsset::validate( ValidationContext& context ) const
    {
        // id 마다 처음 나온 자리다. 검사마다 목록을 다시 훑으면 노드 수의 제곱이 된다.
        unordered_map<uint32, size_t> mapNode;
        unordered_map<uint32, size_t> mapSpeaker;
        unordered_map<uint32, size_t> mapLinkID;
        unordered_map<uint32, size_t> mapFromPin;
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            mapNode.try_emplace( _listNode[nodeIndex]._id, nodeIndex );
        }
        for ( size_t speakerIndex = 0; speakerIndex < _listSpeaker.size(); ++speakerIndex )
        {
            mapSpeaker.try_emplace( _listSpeaker[speakerIndex]._id, speakerIndex );
        }
        for ( size_t linkIndex = 0; linkIndex < _listLink.size(); ++linkIndex )
        {
            mapLinkID.try_emplace( _listLink[linkIndex]._id, linkIndex );
            mapFromPin.try_emplace( _listLink[linkIndex]._fromPin, linkIndex );
        }
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            const uint32 nodeID     = _listNode[nodeIndex]._id;
            const bool   bDuplicate = mapNode.find( nodeID )->second != nodeIndex; // 앞에 같은 id 가 있다
            const bool   bIDInRange = nodeID != 0 && nodeID <= kMaxNodeID;
            if ( bIDInRange && bDuplicate == false )
                continue;
            context.addError( "Dialogue.NodeIDInvalid", "node %# needs a unique _id from 1 to %# (has %#)", nodeIndex, kMaxNodeID, nodeID );
        }
        // 선택지는 핀 오프셋 칸만큼만 담긴다. 넘는 선택지는 핀이 없어 링크를 걸 수 없고, 고르면 기본 출력으로 떨어진다.
        for ( const DialogueAssetNode& node : _listNode )
        {
            if ( node._listChoice.size() > static_cast<size_t>( getMaxChoiceCount() ) )
                context.addError( "Dialogue.ChoiceCount", "node %# has %# choices; at most %# fit the pin numbers", node._id, node._listChoice.size(), getMaxChoiceCount() );
        }
        for ( size_t linkIndex = 0; linkIndex < _listLink.size(); ++linkIndex )
        {
            const DialogueAssetLink& link       = _listLink[linkIndex];
            const bool               bDuplicate = mapLinkID.find( link._id )->second != linkIndex;
            const bool               bValidLink = link._id != 0 && bDuplicate == false && link._fromPin != 0 && link._toPin != 0;
            if ( bValidLink )
                continue;
            context.addError( "Dialogue.LinkInvalid", "link %# needs a unique _id of 1 or more and two pins (id %#, %# -> %#)", linkIndex, link._id, link._fromPin, link._toPin );
        }
        for ( size_t speakerIndex = 0; speakerIndex < _listSpeaker.size(); ++speakerIndex )
        {
            const uint32 speakerID  = _listSpeaker[speakerIndex]._id;
            const bool   bDuplicate = mapSpeaker.find( speakerID )->second != speakerIndex;
            if ( speakerID != kDialogueNoSpeaker && bDuplicate == false )
                continue;
            context.addError( "Dialogue.SpeakerIDInvalid", "speaker %# needs a unique _id of 1 or more (has %#)", speakerIndex, speakerID );
        }
        // 시작은 정확히 하나다 — 없으면 첫 노드로 대신하던 폴백이 엉뚱한 줄에서 대화를 열었다(감사 S-12, Yarn Spinner 는 컴파일 오류).
        const int32 startCount = VectorUtil::countBy<&DialogueAssetNode::_type>( _listNode, DialogueAssetNodeType::Start );
        if ( _listNode.empty() == false && startCount != 1 )
            context.addError( "Dialogue.StartNodeCount", "needs exactly one Start node (has %#)", startCount );
        // 링크 끝점은 있는 노드의 있는 핀이어야 한다 — 끊긴 링크는 러너가 조용히 기본 출력으로 떨어지거나 대화를 끝냈다(감사 S-12, Yarn Spinner 는 컴파일 오류).
        // 한 출력 핀에는 링크 하나다 — 둘이면 `findLinkedNodeID` 가 파일 순서의 첫 링크만 따른다.
        for ( size_t linkIndex = 0; linkIndex < _listLink.size(); ++linkIndex )
        {
            const DialogueAssetLink& link       = _listLink[linkIndex];
            const auto               from       = mapNode.find( decodePinNodeID( link._fromPin ) );
            const auto               to         = mapNode.find( decodePinNodeID( link._toPin ) );
            const DialogueAssetNode* pFrom      = from != mapNode.end() ? &_listNode[from->second] : nullptr;
            const DialogueAssetNode* pTo        = to != mapNode.end() ? &_listNode[to->second] : nullptr;
            const DialogueNodeInfo*  pToInfo    = pTo != nullptr ? findNodeInfo( pTo->_type ) : nullptr;
            const bool               bFromPin   = pFrom != nullptr && DialogueGraphAssetInternal::hasOutputPin( *pFrom, decodePinOffset( link._fromPin ) );
            const bool               bToPin     = pToInfo != nullptr && pToInfo->_bHasInputPin && decodePinOffset( link._toPin ) == kPinOffsetIn;
            const bool               bSharedPin = mapFromPin.find( link._fromPin )->second != linkIndex;
            const bool               bBothPins  = bFromPin && bToPin;
            if ( bBothPins && bSharedPin == false )
                continue;
            context.addError( "Dialogue.LinkDangling", "link %# (%# -> %#) needs an existing output pin used once and an existing node's input pin", link._id, link._fromPin, link._toPin );
        }
        // 기다림(대사 · 선택 · 끝) 없는 고리는 러너가 한 프레임 안에서 끝없이 돈다.
        if ( const optional<uint32> cycleNodeID = DialogueGraphAssetInternal::findInfiniteLoop( *this, mapNode ) )
            context.addError( "Dialogue.InfiniteLoop", "node %# is on a loop of Start, Action and Branch nodes only - add a Dialogue or Choice node to the loop", *cycleNodeID );
        for ( size_t evidenceIndex = 0; evidenceIndex < _listEvidence.size(); ++evidenceIndex )
        {
            const DialogueRecordItem& evidence = _listEvidence[evidenceIndex];
            const bool                bBadID   = evidence._id.empty() || findRecordItem( evidence._id ) != &evidence;
            if ( bBadID || evidence._listDescription.empty() )
                context.addError( "Dialogue.EvidenceInvalid", "evidence %# needs a unique _id and at least one description", evidenceIndex );
            const bool bHasDetail = evidence._detailTolerance > 0.0f;
            const bool bRevision  = 0 < evidence._detailRevision && static_cast<size_t>( evidence._detailRevision ) < evidence._listDescription.size();
            if ( bHasDetail && bRevision == false )
                context.addError( "Dialogue.EvidenceDetailInvalid", "evidence %# has a hidden detail but no later description revision %#", evidenceIndex, evidence._detailRevision );
        }
        bool bHasStatement = false;
        for ( const DialogueAssetNode& node : _listNode )
        {
            const bool bStatement  = node._type == DialogueAssetNodeType::Statement;
            bHasStatement          = bHasStatement || bStatement;
            const bool bHasPresent = findLinkedNodeID( node._id, kPinOffsetPresent ).has_value();
            const bool bHasTic     = node._tellTo > node._tellFrom;
            const bool bBreakable  = node._evidence.empty() == false || node._conflictNode != 0 || bHasTic;
            if ( bStatement && bHasPresent != bBreakable )
                context.addError( "Dialogue.StatementEvidence", "node %# needs both a Present link and _evidence, _conflictNode or a tic, or neither", node._id );
            if ( bHasTic && bStatement == false )
                context.addError( "Dialogue.TicInvalid", "node %# has a tic but is not a Statement", node._id );
            if ( node._conflictNode != 0 )
            {
                const DialogueAssetNode* pConflict = findNode( node._conflictNode );
                const bool               bPair     = pConflict != nullptr && pConflict != &node && pConflict->_type == DialogueAssetNodeType::Statement;
                if ( bStatement == false || bPair == false )
                    context.addError( "Dialogue.ConflictInvalid", "node %# needs to be a Statement and _conflictNode %# another Statement", node._id, node._conflictNode );
            }
            if ( node._evidence.empty() == false && findRecordItem( node._evidence ) == nullptr )
                context.addError( "Dialogue.EvidenceMissing", "node %# refers to evidence '%#' which is not in _listEvidence", node._id, node._evidence.c_str() );
            if ( node._grant.empty() == false )
            {
                const DialogueRecordItem* pGranted  = findRecordItem( node._grant );
                const bool                bRevision = pGranted != nullptr && 0 <= node._grantRevision && static_cast<size_t>( node._grantRevision ) < pGranted->_listDescription.size();
                if ( bRevision == false )
                    context.addError( "Dialogue.GrantInvalid", "node %# grants '%#' revision %# which _listEvidence does not have", node._id, node._grant.c_str(), node._grantRevision );
            }
            // 제한 시간이 지나면 기본 출력으로 간다 — 핀이 없으면 대화가 말없이 끝난다.
            const bool bTimed = node._timeLimit > Duration::zero();
            if ( bTimed && findDefaultNextNodeID( node._id ).has_value() == false )
                context.addError( "Dialogue.TimeLimitNeedsOut", "node %# has a time limit, so its default Out pin needs a link (silence)", node._id );
        }
        if ( bHasStatement && findNode( _gameOverNode ) == nullptr )
            context.addError( "Dialogue.GameOverNodeMissing", "a graph with Statement nodes needs _gameOverNode (has %#)", _gameOverNode );
        // 화자는 id 로만 가리킨다 — 목록에 없는 id 는 이름으로 찾아 메우지 않고 읽기 오류다.
        for ( const DialogueAssetNode& node : _listNode )
        {
            if ( node._speaker == kDialogueNoSpeaker || ContainerUtil::contains( mapSpeaker, node._speaker ) )
                continue;
            context.addError( "Dialogue.SpeakerMissing", "node %# refers to speaker %# which is not in _listSpeaker", node._id, node._speaker );
        }
    }

    const DialogueSpeaker* DialogueGraphAsset::findSpeaker( uint32 speakerID ) const
    {
        if ( speakerID == kDialogueNoSpeaker )
            return nullptr;
        return VectorUtil::findBy<&DialogueSpeaker::_id>( _listSpeaker, speakerID );
    }

    const DialogueRecordItem* DialogueGraphAsset::findRecordItem( const hashed_string& evidenceID ) const
    {
        return VectorUtil::findBy<&DialogueRecordItem::_id>( _listEvidence, evidenceID );
    }

    string DialogueGraphAsset::getSpeakerName( uint32 speakerID ) const
    {
        const DialogueSpeaker* pSpeaker = findSpeaker( speakerID );
        return pSpeaker != nullptr ? pSpeaker->_name : string{};
    }

    uint32 DialogueGraphAsset::makeNextSpeakerID() const
    {
        uint32 largestID = kDialogueNoSpeaker;
        for ( const DialogueSpeaker& speaker : _listSpeaker )
        {
            largestID = speaker._id > largestID ? speaker._id : largestID;
        }
        return largestID + 1;
    }

    string DialogueGraphAsset::toXML() const
    {
        return XMLSerializer::serialize( this, *StaticType(), SerializeWriteParams().withoutDefaults() );
    }

    const DialogueAssetNode* DialogueGraphAsset::findStartNode() const
    {
        // 읽기 검증이 Start 하나를 보장한다 — 편집 중인 그래프는 없을 수 있다
        return VectorUtil::findBy<&DialogueAssetNode::_type>( _listNode, DialogueAssetNodeType::Start );
    }

    const DialogueAssetNode* DialogueGraphAsset::findNode( uint32 nodeID ) const
    {
        return VectorUtil::findBy<&DialogueAssetNode::_id>( _listNode, nodeID );
    }

    uint32 DialogueGraphAsset::encodePin( uint32 nodeID, uint32 pinOffset )
    {
        // 담기지 않는 값은 다른 노드의 핀이 되므로 만들지 않고 0(없는 핀)을 돌려준다.
        const bool bInvalidPinID = nodeID == 0 || nodeID > kMaxNodeID || pinOffset == 0 || pinOffset >= kPinScale;
        if ( bInvalidPinID )
            return 0;
        return nodeID * kPinScale + pinOffset;
    }

    uint32 DialogueGraphAsset::encodeChoicePin( uint32 nodeID, int32 choiceIndex )
    {
        if ( choiceIndex < 0 || choiceIndex >= getMaxChoiceCount() )
            return 0;
        return encodePin( nodeID, kPinOffsetChoiceBase + static_cast<uint32>( choiceIndex ) );
    }

    uint32 DialogueGraphAsset::decodePinNodeID( uint32 pin )
    {
        if ( pin < kPinScale )
            return 0; // 노드 id 는 1 부터라 핀 값은 kPinScale 이상이다
        return pin / kPinScale;
    }

    uint32 DialogueGraphAsset::decodePinOffset( uint32 pin )
    {
        if ( pin < kPinScale )
            return 0;
        return pin % kPinScale;
    }

    optional<uint32> DialogueGraphAsset::findLinkedNodeID( uint32 fromNodeID, uint32 pinOffset ) const
    {
        for ( const DialogueAssetLink& link : _listLink )
        {
            if ( decodePinNodeID( link._fromPin ) != fromNodeID )
                continue;
            if ( decodePinOffset( link._fromPin ) != pinOffset )
                continue;
            const uint32 toNodeID = decodePinNodeID( link._toPin );
            return toNodeID != 0 ? optional<uint32>( toNodeID ) : nullopt;
        }
        return nullopt;
    }

    optional<uint32> DialogueGraphAsset::findDefaultNextNodeID( uint32 fromNodeID ) const
    {
        return findLinkedNodeID( fromNodeID, kPinOffsetOut );
    }

    optional<uint32> DialogueGraphAsset::findNextNodeID( const DialogueAssetNode& node, const DialogueStepInput& input ) const
    {
        const DialogueNodeInfo* pInfo = findNodeInfo( node._type );
        if ( pInfo == nullptr )
            return nullopt;

        const DialogueOutputInfo& output = getOutputInfo( pInfo->_output );
        if ( output._selectPin == nullptr )
            return nullopt;
        const optional<uint32> nextID = findLinkedNodeID( node._id, output._selectPin( input ) );
        return nextID.has_value() == false && output._bFallbackToOut ? findDefaultNextNodeID( node._id ) : nextID;
    }

    const utf8* DialogueGraphAsset::nodeTypeName( DialogueAssetNodeType type )
    {
        const DialogueNodeInfo* pInfo = findNodeInfo( type );
        return pInfo != nullptr ? pInfo->_pName : "Unknown";
    }

    const DialogueNodeInfo* DialogueGraphAsset::findNodeInfo( DialogueAssetNodeType type )
    {
        return type < DialogueAssetNodeType::Count ? &kArrDialogueNodeInfo[type] : nullptr;
    }

    const DialogueOutputInfo& DialogueGraphAsset::getOutputInfo( DialogueNodeOutput output )
    {
        using Internal                                   = DialogueGraphAssetInternal;
        using Output                                     = DialogueNodeOutput;
        static constexpr DialogueOutputPin kArrNextPin[] = {
            { "Next ->", kPinOffsetOut }
        };
        static constexpr DialogueOutputPin kArrBranchPin[] = {
            { "True ->",  kPinOffsetTrue, true,  true},
            {"False ->", kPinOffsetFalse, true, false}
        };
        static constexpr DialogueOutputPin kArrTestimonyPin[] = {
            {   "Next ->",     kPinOffsetOut},
            {  "Press ->",   kPinOffsetPress},
            {"Present ->", kPinOffsetPresent}
        };
        static constexpr auto kArrInfo = EnumArray<Output, DialogueOutputInfo>::makeKeyed( {
            {     Output::None,                                     { nullptr, {}, false, false }},
            {     Output::Next,            { &Internal::selectOutPin, kArrNextPin, false, false }},
            {   Output::Branch,        { &Internal::selectBranchPin, kArrBranchPin, false, true }},
            {   Output::Choice,                    { &Internal::selectChoicePin, {}, true, true }},
            {Output::Testimony, { &Internal::selectTestimonyPin, kArrTestimonyPin, false, false }},
        } );
        return kArrInfo[output];
    }

    SW_ASSET_TYPE( DialogueGraphAsset, DialogueGraphAsset::kAssetType );
} // namespace sw
