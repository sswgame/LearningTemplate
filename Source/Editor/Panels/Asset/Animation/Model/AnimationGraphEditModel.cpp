#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationGraphEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        constexpr float2 kNewNodeOrigin{ 40.0f, 40.0f }; ///< 자리를 정하지 않은 새 노드는 여기서부터 계단처럼 벌려 놓는다
        constexpr float2 kNewNodeStep{ 40.0f, 30.0f };

        struct AnimationGraphEditModelInternal
        {
            static AnimationParameterEntry* findEntry( AnimationGraphAsset& inoutGraph, const hashed_string& name )
            {
                return VectorUtil::findBy<&AnimationParameterEntry::_name>( inoutGraph._listParameter, name );
            }

            /** @brief "New<종류>" 에서 시작해 선언에 없을 때까지 번호를 붙인 이름입니다. */
            static hashed_string makeUniqueName( const AnimationGraphAsset& graph, AnimationParameterType type )
            {
                StringBuilder<constant::buffer::kMax64> base;
                base.appendFormat( "New%#", EnumNameCache::getEnumName( type ) );
                return EditorNaming::makeUniqueInterned( base.view(), "", [&graph]( const hashed_string& candidate )
                { return graph.findParameter( candidate ) != nullptr; } );
            }

            /** @brief 파라미터 @p name 이 선언에 없으면 @p type 로 더합니다(기본값 0). 비었거나 이미 있으면 그대로입니다. */
            static void declareParameter( AnimationGraphAsset& inoutGraph, const hashed_string& name, AnimationParameterType type )
            {
                if ( name.empty() || inoutGraph.findParameter( name ) != nullptr )
                    return;
                AnimationParameterEntry entry{};
                entry._name = name;
                entry._type = type;
                inoutGraph._listParameter.push_back( entry );
            }

            /**
             * @brief 종류 @p type 의 새 노드 정의를 만듭니다. 입력은 `Input1` … 의 자리 이름(클립 이름으로 바꿔 쓴다), 나머지 칸은 종류의 `_fillDefault` 가 채운다.
             * @details 만든 정의는 종류의 계약(`AnimationPoseNodeType::isSatisfiedBy`)을 지킨다.
             */
            static AnimationGraphPoseNodeDef makeDefaultNodeDef( const AnimationPoseNodeType& type )
            {
                AnimationGraphPoseNodeDef def;
                def._type = hashed_string( type._name );
                for ( uint32 inputIndex = 0; inputIndex < type._inputCount; ++inputIndex )
                {
                    fixed_string<constant::buffer::kMax32> inputName;
                    formatstring( inputName, "Input%#", inputIndex + 1u );
                    def._listInput.push_back( hashed_string( inputName.view() ) );
                }
                if ( type._fillDefault != nullptr )
                    type._fillDefault( def );
                return def;
            }
        };
    } // namespace

    expected<ReadResult, string> AnimationGraphEditModel::readDocument( const string_view path, AnimationGraphAsset& outStaged, string& /*outStatus*/ ) const
    {
        return EditorToolAssetCommands::loadToolDocument( outStaged, path );
    }

    bool AnimationGraphEditModel::saveDocument( AssetWriter& writer, const string_view path ) const
    {
        // 노드 자리는 그린 프레임마다 캔버스가 사본에 싣는다 — 저장이 캔버스에 다시 물으면 아직 그리지 않은 노드(되돌리기 직후)는 FLT_MAX 가 파일에 남는다.
        return EditorToolAssetCommands::saveToolDocument( writer, _graph, path );
    }

    const EditorGraphEditLabels& AnimationGraphEditModel::getEditLabels() const
    {
        static constexpr EditorGraphEditLabels kLabels{
            "Move Animation Graph Nodes", "Paste Animation Graph Nodes", "Duplicate Animation Graph Node", "Delete Animation Graph Node", "Delete Animation Graph Link",
            EnumArray<EditorGraphCommentEdit, const utf8*>::makeKeyed( {
                                                                        { EditorGraphCommentEdit::Add, "Add Graph Comment" },
                                                                        { EditorGraphCommentEdit::Rename, "Rename Graph Comment" },
                                                                        { EditorGraphCommentEdit::Move, "Move Graph Comment" },
                                                                        { EditorGraphCommentEdit::Delete, "Delete Graph Comment" },
                                                                        }
               )
        };
        return kLabels;
    }

    void AnimationGraphEditModel::applyNodeRules( AnimationGraphAsset& inoutGraph ) const
    {
        fitStateNames( inoutGraph ); // 더하기 · 붙여 넣기 · 복제가 같은 이름을 들인다
        fitEntryNode( inoutGraph );
        // 복사 조각과 다른 그래프에서 붙인 노드는 쓰는 파라미터가 선언에 없다 — 두면 그 글을 다시 읽지 못한다. 이미 있는 선언은 그대로다.
        inoutGraph.forEachParameterUse( [&inoutGraph]( const hashed_string& name, AnimationParameterType type, AnimationParameterType /*otherType*/, const utf8* /*pUse*/, string_view /*ownerName*/, uint32 /*ownerID*/ )
        { AnimationGraphEditModelInternal::declareParameter( inoutGraph, name, type ); } );
    }

    void AnimationGraphEditModel::setLinkEnds( AnimationStateTransition& inoutLink, const LinkEnds& ends ) const
    {
        inoutLink._fromNode = ends._fromNode;
        inoutLink._toNode   = ends._toNode;
    }

    bool AnimationGraphEditModel::tryDecodePin( const uint32 pinID, bool& outbInput ) const
    {
        if ( findNodeIndexByID( kPinCode.decodeNodeID( pinID ) ).has_value() == false )
            return false;
        outbInput = kPinCode.decodeSlot( pinID ) == kInputPinSlot;
        return true;
    }

    uint32 AnimationGraphEditModel::appendLink( const uint32 fromNodeID, const uint32 toNodeID )
    {
        AnimationStateTransition link{};
        link._id            = computeNextLinkID();
        link._fromNode      = fromNodeID;
        link._toNode        = toNodeID;
        const uint32 linkID = link._id;
        _graph._listLink.push_back( link );
        queueEdit( "Link Animation Graph Nodes" );
        return linkID;
    }

    void AnimationGraphEditModel::connectPins( const uint32 fromPin, const uint32 toPin )
    {
        (void)appendLink( kPinCode.decodeNodeID( fromPin ), kPinCode.decodeNodeID( toPin ) );
    }

    void AnimationGraphEditModel::connectNodes( const uint32 fromNodeID, const uint32 toNodeID )
    {
        selectLinkByID( appendLink( fromNodeID, toNodeID ) );
    }

    void AnimationGraphEditModel::collectNodeTypes( vector<EditorGraphNodeType>& outListType )
    {
        // 표는 게임 · 플러그인이 종류를 더할 수 있어 메뉴를 열 때마다 다시 읽는다.
        vector<string> listName;
        AnimationPoseNodeRegistry::collectNames( listName );
        _listPoseTypeName.clear();
        outListType.clear();
        uint32 typeID = kClipStateTypeID;
        outListType.push_back( EditorGraphNodeType{ kNewStateName, "State", typeID++ } );
        for ( const string& name : listName )
        {
            _listPoseTypeName.push_back( hashed_string( name ) );
            outListType.push_back( EditorGraphNodeType{ _listPoseTypeName.back().c_str(), "Pose", typeID++ } );
        }
    }

    bool AnimationGraphEditModel::addNode( const uint32 typeID, const optional<float2>& canvasPosition )
    {
        AnimationGraphNode node{};
        node._name = kNewStateName; // 겹치면 `applyNodeRules` 가 번호를 붙인다
        if ( typeID != kClipStateTypeID )
        {
            const uint32 poseIndex = typeID - kClipStateTypeID - 1;
            if ( poseIndex >= _listPoseTypeName.size() )
                return false;
            const hashed_string&               typeName = _listPoseTypeName[poseIndex];
            const AnimationPoseNodeType* const pType    = findPoseNodeType( typeName );
            if ( pType == nullptr )
            {
                SW_LOG_ERROR_ID( "AnimationPoseNode.PoseNodeTypeUnknown", "Pose node type '%#' is not registered", typeName.c_str() );
                return false;
            }
            node._name     = typeName.c_str();
            node._poseNode = AnimationGraphEditModelInternal::makeDefaultNodeDef( *pType );
            // 종류의 첫 값이 쓰는 파라미터를 선언에 더한다 — 저장 · 되돌리기 글이 로드의 선언 대조를 지난다.
            AnimationGraphEditModelInternal::declareParameter( _graph, node._poseNode._weightParameter, AnimationParameterType::Float );
            for ( const AnimationMontageSection& section : node._poseNode._listSection )
            {
                AnimationGraphEditModelInternal::declareParameter( _graph, section._branchParameter, AnimationParameterType::Bool );
            }
        }
        node._position = canvasPosition.has_value() ? *canvasPosition : kNewNodeOrigin + kNewNodeStep * static_cast<float32>( getNodeCount() );
        (void)appendNode( std::move( node ) );
        queueEdit( "Add Animation Graph Node" );
        return true;
    }

    const AnimationPoseNodeType* AnimationGraphEditModel::findPoseNodeType( const hashed_string& typeName )
    {
        return AnimationPoseNodeRegistry::find( typeName.view() );
    }

    void AnimationGraphEditModel::commitLayerEdit( const DocumentEditRecorder& recorder, const utf8* pLayerEditLabel )
    {
        recorder.notifyEdited( pLayerEditLabel );
    }

    bool AnimationGraphEditModel::renameState( AnimationGraphAsset& inoutGraph, string& inoutStateName, const DocumentEditRecorder& recorder, string_view name )
    {
        const bool bRejected = name.empty() || inoutStateName == name || inoutGraph.findNodeByName( name ) != nullptr;
        if ( bRejected )
            return false;
        if ( inoutGraph._entryNode == inoutStateName )
            inoutGraph._entryNode = string{ name };
        inoutStateName = string{ name };
        recorder.notifyEdited( "Rename Animation State" );
        return true;
    }

    void AnimationGraphEditModel::fitStateNames( AnimationGraphAsset& inoutGraph )
    {
        vector<AnimationGraphNode>& listNode = inoutGraph._listNode;
        for ( size_t nodeIndex = 1; nodeIndex < listNode.size(); ++nodeIndex )
        {
            const string& name      = listNode[nodeIndex]._name;
            const bool    bRepeated = std::any_of( listNode.begin(), listNode.begin() + static_cast<ptrdiff_t>( nodeIndex ), [&name]( const AnimationGraphNode& earlier )
            { return earlier._name == name; } );
            if ( bRepeated == false )
                continue;
            listNode[nodeIndex]._name = EditorNaming::makeUnique( name, "", [&inoutGraph]( string_view candidate )
            { return inoutGraph.findNodeByName( candidate ) != nullptr; } );
        }
    }

    bool AnimationGraphEditModel::setEntryNode( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, string_view stateName )
    {
        if ( inoutGraph._entryNode == stateName || inoutGraph.findNodeByName( stateName ) == nullptr )
            return false;
        inoutGraph._entryNode = string{ stateName };
        recorder.notifyEdited( "Set Entry Animation State" );
        return true;
    }

    void AnimationGraphEditModel::fitEntryNode( AnimationGraphAsset& inoutGraph )
    {
        if ( inoutGraph._listNode.empty() )
            inoutGraph._entryNode.clear();
        else if ( inoutGraph.findEntryNode() == nullptr )
            inoutGraph._entryNode = inoutGraph._listNode.front()._name;
    }

    void AnimationGraphEditModel::ensureDefaultState( AnimationGraphAsset& inoutGraph )
    {
        if ( inoutGraph._listNode.empty() == false )
            return;
        AnimationGraphNode node{};
        node._id   = 1;
        node._name = kNewStateName;
        inoutGraph._listNode.push_back( std::move( node ) );
        fitEntryNode( inoutGraph );
    }

    void AnimationGraphEditModel::setStateLoopMode( optional<LoopMode>& inoutLoopMode, const DocumentEditRecorder& recorder, const optional<LoopMode>& loopMode )
    {
        inoutLoopMode = loopMode;
        recorder.notifyEdited( "Edit Animation State" );
    }

    void AnimationGraphEditModel::setPoseNode( AnimationGraphPoseNodeDef& inoutPoseNode, const DocumentEditRecorder& recorder, AnimationGraphPoseNodeDef&& edited )
    {
        inoutPoseNode = std::move( edited );
        recorder.notifyEdited( "Edit Animation Pose Node" );
    }

    void AnimationGraphEditModel::commitTransitionEdit( const DocumentEditRecorder& recorder )
    {
        recorder.notifyEdited( "Edit Animation Transition" );
    }

    hashed_string AnimationGraphEditModel::makeNewSectionName( const vector<AnimationMontageSection>& listSection )
    {
        return EditorNaming::makeNumberedInterned( "Section", "", listSection.size() + 1u, [&listSection]( const hashed_string& candidate )
        { return VectorUtil::findBy<&AnimationMontageSection::_name>( listSection, candidate ) != nullptr; } );
    }

    void AnimationGraphEditModel::addParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const AnimationParameterType type )
    {
        AnimationGraphEditModelInternal::declareParameter( inoutGraph, AnimationGraphEditModelInternal::makeUniqueName( inoutGraph, type ), type );
        recorder.notifyEdited( "Add Animation Parameter" );
    }

    void AnimationGraphEditModel::renameParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, const hashed_string& newName )
    {
        AnimationParameterEntry* pEntry = AnimationGraphEditModelInternal::findEntry( inoutGraph, name );
        if ( pEntry == nullptr || newName == name )
            return;
        if ( newName.empty() || inoutGraph.findParameter( newName ) != nullptr )
        {
            SW_LOG_WARNING_ID( "AnimationGraphParameters.NameEmptyOrTaken", "Parameter name '%#' is empty or already used - the name stays '%#'", newName.c_str(), name.c_str() );
            return;
        }
        // 이름을 쓰는 칸이 함께 따라가지 않으면 저장한 글이 선언 대조에서 로드 오류다.
        inoutGraph.forEachParameterUse( [&name, &newName]( hashed_string& use, AnimationParameterType, AnimationParameterType, const utf8*, string_view, uint32 )
        {
            if ( use == name )
                use = newName;
        } );
        pEntry->_name = newName;
        recorder.notifyEdited( "Rename Animation Parameter" );
    }

    void AnimationGraphEditModel::setParameterType( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, const AnimationParameterType type )
    {
        AnimationParameterEntry* pEntry = AnimationGraphEditModelInternal::findEntry( inoutGraph, name );
        if ( pEntry == nullptr || pEntry->_type == type )
            return;
        uint32 refusedCount = 0;
        inoutGraph.forEachParameterUse( [&name, type, &refusedCount]( const hashed_string& use, AnimationParameterType useType, AnimationParameterType otherType, const utf8*, string_view, uint32 )
        { refusedCount += ( use == name && useType != type && otherType != type ) ? 1u : 0u; } );
        if ( refusedCount > 0 )
        {
            SW_LOG_WARNING_ID( "AnimationGraphParameters.TypeRefusedByUses", "Parameter '%#' stays %# - %# field(s) that use it cannot read %# (pick another parameter there first)", name.c_str(),
                               EnumNameCache::getEnumName( pEntry->_type ), refusedCount, EnumNameCache::getEnumName( type ) );
            return;
        }
        pEntry->_type  = type;
        pEntry->_value = 0.0f; // 불 · 트리거의 기본값은 0 · 1 뿐이고, 트리거는 꺼진 채 시작한다
        recorder.notifyEdited( "Edit Animation Parameter" );
    }

    void AnimationGraphEditModel::setParameterDefault( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, const float32 value )
    {
        AnimationParameterEntry* pEntry = AnimationGraphEditModelInternal::findEntry( inoutGraph, name );
        if ( pEntry == nullptr || pEntry->_type == AnimationParameterType::Trigger )
            return;
        // 같은 값이어도 알린다 — 끄는 칸은 끄는 동안 값을 바로 써 두고 놓을 때 이 명령을 부른다.
        pEntry->_value = pEntry->_type == AnimationParameterType::Bool ? ( value != 0.0f ? 1.0f : 0.0f ) : value;
        recorder.notifyEdited( "Edit Animation Parameter" );
    }

    void AnimationGraphEditModel::removeParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name )
    {
        const uint32 useCount = countParameterUses( inoutGraph, name );
        if ( useCount > 0 )
        {
            SW_LOG_WARNING_ID( "AnimationGraphParameters.RemoveRefusedByUses", "Parameter '%#' is used by %# field(s) - pick another parameter there before removing it", name.c_str(), useCount );
            return;
        }
        if ( VectorUtil::removeIf( inoutGraph._listParameter, [&name]( const AnimationParameterEntry& entry )
        { return entry._name == name; } ) > 0 )
            recorder.notifyEdited( "Remove Animation Parameter" );
    }

    uint32 AnimationGraphEditModel::countParameterUses( const AnimationGraphAsset& graph, const hashed_string& name )
    {
        uint32 count = 0;
        graph.forEachParameterUse( [&name, &count]( const hashed_string& use, AnimationParameterType, AnimationParameterType, const utf8*, string_view, uint32 )
        { count += ( use.empty() == false && use == name ) ? 1u : 0u; } );
        return count;
    }

    void AnimationGraphEditModel::collectParameterUseCounts( const AnimationGraphAsset& graph, unordered_map<hashed_string, uint32>& outMapCount )
    {
        outMapCount.clear();
        graph.forEachParameterUse( [&outMapCount]( const hashed_string& use, AnimationParameterType, AnimationParameterType, const utf8*, string_view, uint32 )
        {
            if ( use.empty() == false )
                ++outMapCount[use];
        } );
    }

    uint32 AnimationGraphEditModel::countUndeclaredParameterUses( const AnimationGraphAsset& graph )
    {
        uint32 count = 0;
        graph.forEachParameterUse( [&graph, &count]( const hashed_string& use, AnimationParameterType type, AnimationParameterType otherType, const utf8*, string_view, uint32 )
        {
            if ( use.empty() )
                return;
            const AnimationParameterEntry* pDeclared = graph.findParameter( use );
            count += ( pDeclared == nullptr || ( pDeclared->_type != type && pDeclared->_type != otherType ) ) ? 1u : 0u;
        } );
        return count;
    }

    void AnimationGraphEditModel::fitParameter( AnimationGraphAsset& inoutGraph, hashed_string& inoutName, const AnimationParameterType type, const AnimationParameterType otherType )
    {
        const auto accepts = [type, otherType]( const AnimationParameterEntry& entry )
        { return entry._type == type || entry._type == otherType; };
        const AnimationParameterEntry* pCurrent = inoutGraph.findParameter( inoutName );
        if ( pCurrent != nullptr && accepts( *pCurrent ) )
            return;
        for ( const AnimationParameterEntry& entry : inoutGraph._listParameter )
        {
            if ( accepts( entry ) )
            {
                inoutName = entry._name;
                return;
            }
        }
        inoutName = AnimationGraphEditModelInternal::makeUniqueName( inoutGraph, type );
        AnimationGraphEditModelInternal::declareParameter( inoutGraph, inoutName, type );
    }
} // namespace sw::editor
