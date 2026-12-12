#include "pch.h"

#include "Engine/Audio/Graph/AudioGraphDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/File/FileUtil.h"

#include "Engine/Audio/AudioMixerDef.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    SW_ASSET_TYPE( AudioGraph, AudioGraphDef::kAssetType );

    namespace
    {
        /** @brief 노드 하나의 이름 · 입력 규칙 · 값 · 클립을 검사합니다. */
        void validateAudioGraphNode( const AudioGraphDef& def, size_t nodeIndex, ValidationContext& context )
        {
            const AudioGraphNodeDef& node  = def._listNode[nodeIndex];
            const utf8*              pName = node._name.c_str();
            if ( node._name.empty() )
            {
                context.addError( "AudioGraphDef.NodeNoName", "node %# has no name", nodeIndex );
                return;
            }
            // 리플렉션 읽기는 표식 열거자(`Count`)도 받는다. 종류 표에 없는 칸이라 표를 보기 전에 거른다.
            if ( node._type >= AudioGraphNodeKind::Count )
            {
                context.addError( "AudioGraphDef.NodeUnknownType", "node '%#' has no node type (_type)", pName );
                return;
            }
            const AudioGraphNodeKindInfo& typeInfo = AudioGraphRegistry::getNodeType( node._type );
            for ( size_t otherIndex = nodeIndex + 1; otherIndex < def._listNode.size(); ++otherIndex )
            {
                if ( def._listNode[otherIndex]._name == node._name )
                    context.addError( "AudioGraphDef.NodeDeclaredTwice", "node '%#' is declared twice", pName );
            }
            // 소스(오실레이터 · 노이즈 · 그래뉼러)는 입력을 받지 않고, 처리 노드는 입력이 하나 이상이어야 한다.
            if ( typeInfo._bSource && node._listInput.empty() == false )
                context.addError( "AudioGraphDef.NodeSourceTakesNo", "node '%#' (%#) is a source and takes no inputs", pName, typeInfo._pName );
            if ( typeInfo._bSource == false && node._listInput.empty() )
                context.addError( "AudioGraphDef.NodeNeedsLeastOne", "node '%#' (%#) needs at least one input", pName, typeInfo._pName );
            for ( const hashed_string& input : node._listInput )
            {
                if ( input == node._name || def.findNodeIndex( input ).has_value() == false )
                    context.addError( "AudioGraphDef.NodeReadsWhichNot", "node '%#' reads '%#', which is not another node of the graph", pName, input.c_str() );
            }
            if ( typeInfo._bNeedsClip != node._clip.isSet() )
                context.addError( "AudioGraphDef.Node", "node '%#' (%#) %#", pName, typeInfo._pName, typeInfo._bNeedsClip ? "needs a source clip (_clip)" : "does not take a clip" );
            for ( size_t parameterIndex = 0; parameterIndex < node._listParameter.size(); ++parameterIndex )
            {
                const AudioGraphParameterDef& parameter = node._listParameter[parameterIndex];
                if ( AudioGraphRegistry::findParameterIndex( typeInfo, parameter._name ).has_value() == false )
                    context.addError( "AudioGraphDef.NodeNoValueNamed", "node '%#' (%#) has no value named '%#'", pName, typeInfo._pName, parameter._name.c_str() );
                for ( size_t otherIndex = parameterIndex + 1; otherIndex < node._listParameter.size(); ++otherIndex )
                {
                    if ( node._listParameter[otherIndex]._name == parameter._name )
                        context.addError( "AudioGraphDef.NodeSetsTwice", "node '%#' sets '%#' twice", pName, parameter._name.c_str() );
                }
                // 게임 파라미터가 움직이는 값은 곡선이 필수다(곡선 없는 연결을 "값 그대로" 로 읽지 않는다).
                const bool bDriven      = parameter._parameter.empty() == false;
                const bool bCurveUsable = parameter._listPoint.empty() == false && AudioMixerDef::isCurveSorted( parameter._listPoint );
                if ( bDriven && bCurveUsable == false )
                    context.addError( "AudioGraphDef.NodeValueFollowsBut", "node '%#' value '%#' follows '%#' but its curve is empty or out of order", pName, parameter._name.c_str(), parameter._parameter.c_str() );
                if ( bDriven == false && parameter._listPoint.empty() == false )
                    context.addError( "AudioGraphDef.NodeValueCurveBut", "node '%#' value '%#' has a curve but no game parameter (_parameter)", pName, parameter._name.c_str() );
            }
        }
    } // namespace

    bool AudioGraphDef::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this, ReflectedXMLReadParams{ &_baseID, nullptr } );
    }

    bool AudioGraphDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xmlText, sourceName, *this, ReflectedXMLReadParams{ &_baseID, nullptr } );
    }

    bool AudioGraphDef::restoreFromSnapshotText( string_view xmlText, string_view sourceName )
    {
        return ReflectedXMLFile::restoreAssetFromSnapshotText( xmlText, sourceName, *this, ReflectedXMLReadParams{ &_baseID, nullptr } );
    }

    void AudioGraphDef::validate( ValidationContext& context ) const
    {
        if ( _listNode.empty() || _listNode.size() > kMaxNodeCount )
        {
            context.addError( "AudioGraphDef.AudioGraphNeedsNodes", "an audio graph needs 1 to %# nodes (has %#)", kMaxNodeCount, _listNode.size() );
            return;
        }
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            validateAudioGraphNode( *this, nodeIndex, context );
        }
        if ( findNodeIndex( _output ).has_value() == false )
            context.addError( "AudioGraphDef.GraphOutputNotNode", "graph output '%#' is not a node of the graph", _output.c_str() );
        const bool bDurationInRange = Duration::zero() < _durationSeconds && _durationSeconds <= kMaxDurationSeconds;
        if ( bDurationInRange == false )
            context.addError( "AudioGraphDef.GraphLengthDurationSecondsMust", "graph length (_durationSeconds) must be above 0 and at most %# s", kMaxDurationSeconds.toSeconds() );
        if ( context.hasError() == false )
        {
            const DependencyOrder order = makeDependencyGraph().sortInDataOrder();
            if ( order.isSorted() == false )
            {
                string cycle;
                for ( const uint32 nodeIndex : order._listCycle )
                {
                    cycle.append( cycle.empty() ? "" : " -> " ).append( _listNode[nodeIndex]._name.c_str() );
                }
                context.addError( "AudioGraphDef.NodeInputsFormCycle", "node inputs form a cycle: %#", cycle.c_str() );
            }
        }
    }

    string AudioGraphDef::saveToString() const
    {
        return XMLSerializer::serialize( this, *StaticType() );
    }

    bool AudioGraphDef::saveToAsset( const AbsolutePath& absPath ) const
    {
        if ( ValidationContext::validateAndReport( *this, absPath.str() ) == false )
        {
            SW_LOG_ERROR_ID( "AudioGraphDef.AudioGraphNotSaved", "%#: audio graph not saved - it does not pass validation", absPath.str() );
            return false;
        }
        if ( _baseID.empty() == false )
            return ReflectedXMLFile::saveDescAsChild( absPath, *this, AssetID{ _baseID } ); // 부모와 다른 칸만 쓴다. 부모를 읽지 못하면 쓰지 않는다
        const string completeText = XMLSerializer::serialize( this, *StaticType(), {}, SerializeContext::deriveFromDefault( SerializePurpose::Authoring ).setWriteEmptyValues( true ) );
        if ( AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( saveToString(), completeText ) ) == false ) // 빈 칸(SkipIfEmpty)을 뺐을 수 있다
        {
            SW_LOG_ERROR_ID( "AudioGraphDef.AudioGraphCouldNot2", "%#: audio graph could not be written to '%#'", absPath.str(), absPath.str() );
            return false;
        }
        return true;
    }

    bool AudioGraphDef::makeProcessingOrder( vector<uint32>& outListNodeIndex ) const
    {
        outListNodeIndex.clear();
        for ( const AudioGraphNodeDef& node : _listNode )
        {
            for ( const hashed_string& input : node._listInput )
            {
                if ( findNodeIndex( input ).has_value() == false )
                    return false;
            }
        }
        DependencyOrder order = makeDependencyGraph().sortInDataOrder();
        if ( order.isSorted() == false )
            return false;
        outListNodeIndex = std::move( order._listOrder );
        return true;
    }

    DependencyGraph AudioGraphDef::makeDependencyGraph() const
    {
        DependencyGraph graph{ static_cast<uint32>( _listNode.size() ) };
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            for ( const hashed_string& input : _listNode[nodeIndex]._listInput )
            {
                const optional<uint32> inputIndex = findNodeIndex( input );
                if ( inputIndex.has_value() )
                    graph.addDependency( static_cast<uint32>( nodeIndex ), *inputIndex );
            }
        }
        return graph;
    }

    optional<uint32> AudioGraphDef::findNodeIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&AudioGraphNodeDef::_name, uint32>( _listNode, name );
    }
} // namespace sw
