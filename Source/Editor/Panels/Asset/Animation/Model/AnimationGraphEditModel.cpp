#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationGraphEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    ReadResult AnimationGraphEditModel::loadGraph( AnimationGraphAsset& outGraph, const string_view path )
    {
        return EditorToolAssetCommands::loadToolDocument( outGraph, path );
    }

    bool AnimationGraphEditModel::saveGraph( AssetWriter& writer, const AnimationGraphAsset& graph, const string_view path )
    {
        return EditorToolAssetCommands::saveToolDocument( writer, graph, path );
    }

    vector<hashed_string> AnimationGraphEditModel::getPoseNodeTypeNames()
    {
        vector<string> listName;
        AnimationPoseNodeRegistry::collectNames( listName );
        vector<hashed_string> listTypeName;
        listTypeName.reserve( listName.size() );
        for ( const string& name : listName )
        {
            listTypeName.push_back( hashed_string( name ) );
        }
        return listTypeName;
    }

    bool AnimationGraphEditModel::tryMakeDefaultPoseNode( const hashed_string& typeName, AnimationGraphPoseNodeDef& outDef )
    {
        const AnimationPoseNodeType* const pType = findPoseNodeType( typeName );
        if ( pType == nullptr )
        {
            SW_LOG_ERROR_ID( "AnimationPoseNode.PoseNodeTypeUnknown", "Pose node type '%#' is not registered", typeName.c_str() );
            return false;
        }
        outDef = pType->makeDefaultNodeDef();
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

    void AnimationGraphEditModel::commitNodeAdded( const DocumentEditRecorder& recorder )
    {
        recorder.notifyEdited( "Add Animation Graph Node" );
    }

    void AnimationGraphEditModel::addLink( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const AnimationStateTransition& link )
    {
        inoutGraph._listLink.push_back( link );
        recorder.notifyEdited( "Link Animation Graph Nodes" );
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

    namespace
    {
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
        };
    } // namespace

    hashed_string AnimationGraphEditModel::makeNewSectionName( const vector<AnimationMontageSection>& listSection )
    {
        return EditorNaming::makeNumberedInterned( "Section", "", listSection.size() + 1u, [&listSection]( const hashed_string& candidate )
        { return VectorUtil::findBy<&AnimationMontageSection::_name>( listSection, candidate ) != nullptr; } );
    }

    void AnimationGraphEditModel::addParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const AnimationParameterType type )
    {
        inoutGraph.declareParameter( AnimationGraphEditModelInternal::makeUniqueName( inoutGraph, type ), type );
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
        inoutGraph.declareParameter( inoutName, type );
    }
} // namespace sw::editor
