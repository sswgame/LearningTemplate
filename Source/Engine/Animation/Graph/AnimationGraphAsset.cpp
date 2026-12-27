#include "pch.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Graph/AnimationGraphParams.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AnimationGraphAssetInternal
        {
            /** @brief `PingPong` 은 애니메이션 커서가 못 하므로 읽는 자리에서 거절합니다. */
            [[nodiscard]] static bool acceptLoopMode( LoopMode loopMode, const utf8* pOwner, ValidationContext& context )
            {
                if ( loopMode != LoopMode::PingPong )
                    return true;
                context.addError( "AnimationGraphAsset.LoopModePingPong", "'%#' loopMode PingPong is not supported by animation graphs (use Once or Loop)", pOwner );
                return false;
            }

            /** @brief 블렌드 스페이스를 파일 칸으로 옮깁니다(`assignBlendSpace` 의 짝). */
            [[nodiscard]] static AnimationGraphBlendSpaceParams makeBlendSpaceParams( const AnimationGraphBlendSpaceDef& def )
            {
                AnimationGraphBlendSpaceParams params;
                params._x      = def._parameterX;
                params._y      = def._parameterY;
                params._notify = def._notifyMode;
                params._minX   = def._space.getAxisMinimum()._x;
                params._maxX   = def._space.getAxisMaximum()._x;
                params._minY   = def._space.getAxisMinimum()._y;
                params._maxY   = def._space.getAxisMaximum()._y;
                for ( const BlendSpaceSample& sample : def._space.getSamples() )
                {
                    AnimationGraphSampleParams& sampleParams = params._listSample.emplace_back();
                    sampleParams._clip                       = sample._clipName;
                    sampleParams._x                          = sample._position._x;
                    sampleParams._y                          = sample._position._y;
                }
                return params;
            }

            /** @brief 노드를 파일 칸으로 옮깁니다. */
            [[nodiscard]] static AnimationGraphNodeParams makeNodeParams( const AnimationGraphNode& node )
            {
                AnimationGraphNodeParams params;
                params._id        = node._id;
                params._name      = node._name;
                params._x         = node._position._x;
                params._y         = node._position._y;
                params._syncGroup = node._syncGroup;
                params._maxLod    = node._maxLODGrade;
                params._loopMode  = node._loopMode;
                if ( node.hasBlendSpace() )
                    params._blendSpace = makeBlendSpaceParams( node._blendSpace );
                if ( node.hasPoseNode() )
                    params._poseNode = node._poseNode;
                return params;
            }

            /** @brief 링크를 파일 칸으로 옮깁니다. */
            [[nodiscard]] static AnimationGraphLinkParams makeLinkParams( const AnimationStateTransition& link )
            {
                AnimationGraphLinkParams params;
                static_cast<AnimationStateTransition&>( params ) = link;
                if ( link._condition == AnimationConditionKind::Trigger )
                {
                    AnimationGraphTriggerParams trigger;
                    trigger._param           = link._parameter;
                    params._triggerCondition = trigger;
                }
                else if ( link._condition == AnimationConditionKind::Compare )
                {
                    AnimationGraphConditionParams condition;
                    condition._param         = link._parameter;
                    condition._op            = link._compare;
                    condition._value         = link._threshold;
                    params._compareCondition = condition;
                }
                return params;
            }

            /** @brief 열쇠 있는 목록의 규칙 하나입니다. */
            [[nodiscard]] static DataInheritanceSchema makeKeyedList( const utf8* pName, const utf8* pKey )
            {
                DataInheritanceSchema list = DataInheritanceSchema::makeKeyedList( pName, pKey );
                list._bEmptyClears         = SW_FALSE; // 숫자 칸의 빈 글은 읽히지 않는다 — 기본값으로 되돌린 칸은 저장의 왕복 검사가 잡는다(`saveToFile`)
                return list;
            }

            /** @brief 상속 규칙입니다(`AnimationGraphAsset` 설명). */
            [[nodiscard]] static DataInheritanceSchema makeInheritanceSchema()
            {
                DataInheritanceSchema schema{ "AnimationGraphAsset" };
                schema._bEmptyClears = SW_FALSE;
                schema._listField.push_back( makeKeyedList( "parameters", "name" ) );
                schema._listField.push_back( makeKeyedList( "nodes", "name" ) );
                schema._listField.push_back( makeKeyedList( "links", "id" ) );
                schema._listField.back()._listIdentityAttribute = { "from", "to" }; // 전이 id 는 숫자라 자식이 새로 더한 전이가 부모 id 와 우연히 겹친다 — 끝점이 다르면 오류다
                schema._listField.push_back( makeKeyedList( "bone_masks", "name" ) );
                schema._listField.push_back( makeKeyedList( "layers", "name" ) );
                schema._listField.push_back( makeKeyedList( "comments", "id" ) );
                return schema;
            }
        };
        SW_DATA_INHERITANCE_SCHEMA( AnimationGraphAsset, &AnimationGraphAssetInternal::makeInheritanceSchema ); // 팩 쿠커가 루트 이름으로 찾는다
    } // namespace

    bool AnimationStateTransition::isConditionMet( float32 parameterValue ) const
    {
        switch ( _condition )
        {
            case AnimationConditionKind::None:
                return false;
            case AnimationConditionKind::Compare:
                return CompareOpInfo::evaluate( _compare, parameterValue, _threshold );
            case AnimationConditionKind::Trigger:
                return parameterValue != 0.0f;
        }
        return false;
    }

    bool AnimationGraphAsset::loadFromAsset( const AssetID& assetID )
    {
        const string_view     path = assetID.view();
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( path.empty() )
            return false;

        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
            return false;
        return parseText( text, path, AssetComposeContext::forSchema( &AnimationGraphAssetInternal::makeInheritanceSchema ).withAsset( assetID ) );
    }

    bool AnimationGraphAsset::loadFromFile( const DiskPath& diskPath )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( diskPath.empty() )
            return false;

        string text;
        if ( AssetIO::readTextFile( diskPath, text ) == false )
            return false;
        return parseText( text, diskPath.str(), AssetComposeContext::forSchema( &AnimationGraphAssetInternal::makeInheritanceSchema ) );
    }

    bool AnimationGraphAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        if ( absPath.str().empty() )
            return false;
        const string fullText = toXML();
        if ( _baseID.empty() )
            return AssetComposer::saveText( absPath, AssetSaveText::makeComplete( fullText ) );
        AnimationGraphAsset parent;
        if ( parent.loadFromAsset( AssetID{ _baseID } ) == false )
        {
            DataInheritance::reportBaseNotFound( _baseID, absPath.str() );
            return false;
        }
        return AssetComposer::saveDelta( absPath, fullText, parent.toXML(), AnimationGraphAssetInternal::makeInheritanceSchema(), _baseID, [&absPath]( const string& deltaText )
        {
            AnimationGraphAsset reread;
            return reread.parseText( deltaText, absPath.str(), AssetComposeContext::forSchema( &AnimationGraphAssetInternal::makeInheritanceSchema ) ) ? reread.toXML() : string{};
        } );
    }

    bool AnimationGraphAsset::loadFromDetachedText( string_view xmlView )
    {
        return parseText( xmlView, "<animation graph text>", AssetComposeContext::forSchema( &AnimationGraphAssetInternal::makeInheritanceSchema ) );
    }

    bool AnimationGraphAsset::parseText( string_view text, string_view sourceLabel, const AssetComposeContext& context )
    {
        return StagedRead::into( *this, [&]( AnimationGraphAsset& staged )
        {
            staged._baseID = DataInheritance::findBasePath( text );
            string flatText;
            bool   bComposed = false; // 펼치지 않으면 flatText 는 빈 채로 남는다
            if ( AssetComposer::compose( text, sourceLabel, context, flatText, bComposed ) == false )
                return false;
            XMLDocument doc;
            if ( doc.parse( bComposed ? string_view{ flatText } : text, sourceLabel ) == false )
                return false;
            // 파싱한 문서를 그대로 읽는다(문자열로 덤프해 다시 넘기지 않는다).
            // 그래프 판정은 문맥 하나에 적고 읽기를 끝낸 이 자리에서 낸다(합치기 문맥 context 와 다르다).
            ValidationContext issues( sourceLabel );
            const bool        bLoaded = staged.parseRoot( doc.getRoot( "AnimationGraphAsset" ), issues );
            (void)issues.report();
            return bLoaded;
        } );
    }

    bool AnimationGraphAsset::assignBlendSpace( const AnimationGraphBlendSpaceParams& params, AnimationGraphNode& inoutNode, ValidationContext& context )
    {
        AnimationGraphBlendSpaceDef& def = inoutNode._blendSpace;
        def._parameterX                  = params._x;
        def._parameterY                  = params._y;
        def._notifyMode                  = params._notify;
        const uint32 axisCount           = def._parameterY.empty() ? 1u : 2u;
        const float2 axisMinimum{ params._minX, params._minY };
        const float2 axisMaximum{ params._maxX, params._maxY };
        (void)def._space.assign( axisCount, axisMinimum, axisMaximum, {} ); // 빈 표본은 상한에 걸리지 않는다. 축 범위 검사가 먼저다
        if ( def._space.hasValidAxisRange() == false )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceAxisRange", "node \'%#\' blend space needs max_x > min_x%#", inoutNode._name.c_str(),
                              def._space.getAxisCount() == 2 ? " and max_y > min_y" : "" );
            return false;
        }

        bool                     bValid = true;
        vector<BlendSpaceSample> listSample;
        for ( const AnimationGraphSampleParams& sample : params._listSample )
        {
            listSample.push_back( BlendSpaceSample{
                float2{ sample._x, sample._y },
                sample._clip
            } );
        }
        const uint32 sampleCount = static_cast<uint32>( listSample.size() );
        if ( def._space.assign( axisCount, axisMinimum, axisMaximum, std::move( listSample ) ) == false )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceTooManySamples", "node \'%#\' blend space has %# samples (at most %#)", inoutNode._name.c_str(), sampleCount,
                              BlendSpace::kMaxSampleCount );
            return false;
        }
        // 범위 밖 표본은 가둔 파라미터가 닿지 못하고, 겹친 표본은 늘 가중치 0 이다 — 둘 다 조용히 버리지 않고 로드 오류로 멈춘다.
        if ( def._space.hasSampleOutsideAxisRange() )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceSampleOutsideRange", "node \'%#\' blend space has a sample outside its axis range", inoutNode._name.c_str() );
            bValid = false;
        }
        if ( bValid && def._space.hasCoincidentSamples() )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceCoincidentSamples", "node \'%#\' blend space has two samples at the same position", inoutNode._name.c_str() );
            bValid = false;
        }
        // 2D 가중치는 삼각분할의 무게중심이라 넓이가 없는 표본(둘 · 한 줄)은 섞을 삼각형이 없다 — 대신할 규칙을 두지 않고 로드 오류로 멈춘다.
        const bool bNeedsArea = bValid && def._space.getAxisCount() == 2 && def._space.getSampleCount() >= 2;
        if ( bNeedsArea && def._space.hasArea() == false )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceNoArea", "node \'%#\' has a 2D blend space whose samples do not span an area (need three not on one line)", inoutNode._name.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool AnimationGraphAsset::assignPoseNode( const AnimationGraphPoseNodeDef& def, AnimationGraphNode& inoutNode, ValidationContext& context )
    {
        inoutNode._poseNode                = def;
        const AnimationPoseNodeType* pType = engine::getSubsystem<AnimationPoseNodeRegistrySubsystem>().findType( def._type );
        if ( pType == nullptr )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphNodeUnknown", "node \'%#\' has an unknown pose_node type '%#'", inoutNode._name.c_str(), def._type.c_str() );
            return false;
        }
        // 종류마다 요구하는 값은 그 종류의 계약이다(입력 수 · weight · 축 · 섹션 — 표가 정하고 어긴 까닭은 계약이 남긴다).
        return AnimationPoseNodeRegistrySubsystem::isSatisfiedBy( *pType, def, inoutNode._name );
    }

    bool AnimationGraphAsset::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        if ( root.isValid() == false )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphExpectedAnimationGraphAsset", "expected an <AnimationGraphAsset> root element" );
            return false;
        }
        const auto [params, bRead] = XMLFields::readProperties<AnimationGraphRootParams>( root, context );
        if ( bRead == false )
            return false;
        _entryNode  = params._entry;
        bool bValid = addParameters( params, context );
        // 진입 대조는 노드가 다 읽힌 뒤에만 한다(깨진 노드를 가리키면 같은 원인이 두 번 나온다).
        const bool bNodesValid = addNodes( params, context );
        bValid                 = bNodesValid && ( validateEntryNode( context ) && bValid );
        bValid                 = addTransitions( params, context ) && bValid;
        bValid                 = addComments( params, context ) && bValid;
        bValid                 = addBoneMasks( params, context ) && bValid;
        bValid                 = addLayers( params, context ) && bValid;
        // 이름 대조는 나머지가 다 읽힌 뒤에만 한다(깨진 노드 · 링크의 이름까지 알리면 같은 원인이 두 번 나온다).
        if ( bValid )
            bValid = validateParameterUses( context );
        // 지면 비우지 않는다 — 부르는 parseText 가 새 값에 읽고 지면 버린다.
        return validateGraphIDs( context ) && bValid;
    }

    bool AnimationGraphAsset::addParameters( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const AnimationGraphParameterParams& parameter : params._listParameter )
        {
            if ( findParameter( parameter._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.ParameterRepeats", "parameter '%#' has a repeated 'name'", parameter._name.c_str() );
                bValid = false;
                continue;
            }
            // 불은 0 · 1 이고 트리거는 꺼진 채 시작한다(켜진 채 시작하는 트리거는 첫 프레임에 전이를 일으키는 데이터 실수다).
            const bool bNotBinary       = parameter._kind != AnimationParameterKind::Float && parameter._value != 0.0f && parameter._value != 1.0f;
            const bool bTriggerStartsOn = parameter._kind == AnimationParameterKind::Trigger && parameter._value != 0.0f;
            if ( bNotBinary || bTriggerStartsOn )
            {
                context.addError( "AnimationGraphAsset.ParameterDefault", "parameter '%#' of kind %# cannot start at %#", parameter._name.c_str(), getEnumName( parameter._kind ), parameter._value );
                bValid = false;
                continue;
            }
            AnimationParameterEntry entry{};
            entry._name  = parameter._name;
            entry._kind  = parameter._kind;
            entry._value = parameter._value;
            _listParameter.push_back( entry );
        }
        return bValid;
    }

    bool AnimationGraphAsset::validateParameterUses( ValidationContext& context ) const
    {
        bool bValid = true;
        forEachParameterUse( [this, &context, &bValid]( const hashed_string& name, AnimationParameterKind kind, AnimationParameterKind otherKind, const utf8* pUse, string_view ownerName,
                                                        uint32 ownerID )
        {
            if ( name.empty() )
                return;
            const AnimationParameterEntry* pDeclared    = findParameter( name );
            const bool                     bKindMatches = pDeclared != nullptr && ( pDeclared->_kind == kind || pDeclared->_kind == otherKind );
            if ( bKindMatches )
                return;
            const string owner = ownerName.empty() ? to_string( ownerID ) : string( ownerName );
            context.addError( "AnimationGraphAsset.ParameterUndeclared", "%# '%#' uses parameter '%#' as %#, but <parameters> does not declare it with that kind", pUse, owner.c_str(),
                              name.c_str(), getEnumName( kind ) );
            bValid = false;
        } );
        return bValid;
    }

    bool AnimationGraphAsset::validateGraphIDs( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( size_t nodeIndex = 0; nodeIndex < _listNode.size(); ++nodeIndex )
        {
            if ( findNode( _listNode[nodeIndex]._id ) == &_listNode[nodeIndex] )
                continue;
            context.addError( "AnimationGraphAsset.NodeIDRepeats", "node '%#' repeats id %#", _listNode[nodeIndex]._name.c_str(), _listNode[nodeIndex]._id );
            bValid = false;
        }
        for ( const AnimationStateTransition& link : _listLink )
        {
            if ( VectorUtil::findBy<&AnimationStateTransition::_id>( _listLink, link._id ) != &link )
            {
                context.addError( "AnimationGraphAsset.LinkIDRepeats", "link id %# repeats", link._id );
                bValid = false;
            }
            if ( findNode( link._fromNode ) == nullptr || findNode( link._toNode ) == nullptr )
            {
                context.addError( "AnimationGraphAsset.LinkNodeMissing", "link %# joins nodes %# and %#, which the graph does not both have", link._id, link._fromNode, link._toNode );
                bValid = false;
            }
        }
        return bValid;
    }

    bool AnimationGraphAsset::validateEntryNode( ValidationContext& context ) const
    {
        if ( _entryNode.empty() )
        {
            if ( _listNode.empty() )
                return true;
            context.addError( "AnimationGraphAsset.EntryMissing", "the graph has nodes but the root has no 'entry' attribute naming the entry node" );
            return false;
        }
        if ( findNodeByName( _entryNode ) != nullptr )
            return true;
        context.addError( "AnimationGraphAsset.EntryUnknown", "entry '%#' is not a node of this graph", _entryNode.c_str() );
        return false;
    }

    bool AnimationGraphAsset::addNodes( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const AnimationGraphNodeParams& nodeParams : params._listNode )
        {
            const bool bLoopModeAccepted = nodeParams._loopMode.has_value() == false || AnimationGraphAssetInternal::acceptLoopMode( *nodeParams._loopMode, nodeParams._name.c_str(), context );
            if ( bLoopModeAccepted == false )
            {
                bValid = false;
                continue;
            }
            // 이름이 상태를 찾는 열쇠다(`findNodeByName` 은 첫 일치). 겹치면 진입 · 전이가 뒤 상태를 찾지 못하고, 비면 재생 이름이 없는 상태가 된다.
            if ( nodeParams._name.empty() )
            {
                context.addError( "AnimationGraphAsset.NodeNameEmpty", "노드 %# 에 'name' 이 없다", nodeParams._id );
                bValid = false;
                continue;
            }
            if ( findNodeByName( nodeParams._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.NodeNameRepeats", "노드 이름 '%#' 이 겹친다", nodeParams._name.c_str() );
                bValid = false;
                continue;
            }
            AnimationGraphNode node{};
            node._id          = nodeParams._id;
            node._name        = nodeParams._name;
            node._position    = float2{ nodeParams._x, nodeParams._y };
            node._syncGroup   = nodeParams._syncGroup;
            node._maxLODGrade = nodeParams._maxLod;
            node._loopMode    = nodeParams._loopMode;
            if ( nodeParams._blendSpace.has_value() && assignBlendSpace( *nodeParams._blendSpace, node, context ) == false )
                bValid = false;
            if ( nodeParams._poseNode.has_value() && assignPoseNode( *nodeParams._poseNode, node, context ) == false )
                bValid = false;
            if ( node.hasBlendSpace() && node.hasPoseNode() )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphNodeBoth", "node '%#' has both blend_space and pose_node", node._name.c_str() );
                bValid = false;
            }
            // 등급이 접는 것은 섞는 표본이다 — 클립 하나인 상태에는 접을 것이 없다(조용히 무시하지 않는다).
            if ( node._maxLODGrade.has_value() && node.hasBlendSpace() == false )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphNodeMaxLOD", "node '%#' sets 'max_lod' but is not a blend space state", node._name.c_str() );
                bValid = false;
            }
            _listNode.push_back( std::move( node ) );
        }
        return bValid;
    }

    bool AnimationGraphAsset::addTransitions( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const AnimationGraphLinkParams& linkParams : params._listLink )
        {
            AnimationStateTransition link = linkParams;
            if ( link._blendMode == AnimationBlendMode::Inertialization && link._halfLife <= Duration::zero() )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphLinkUses", "link %# uses Inertialization without a positive 'halfLife'", link._id );
                bValid = false;
            }
            if ( linkParams._compareCondition.has_value() )
            {
                link._parameter = linkParams._compareCondition->_param;
                link._condition = AnimationConditionKind::Compare;
                link._compare   = linkParams._compareCondition->_op;
                link._threshold = linkParams._compareCondition->_value;
            }
            if ( linkParams._triggerCondition.has_value() )
            {
                if ( linkParams._compareCondition.has_value() )
                {
                    context.addError( "AnimationGraphAsset.AnimationGraphLinkBothConditions", "link %# has both <condition> and <trigger> (keep one, an empty element clears an inherited one)", link._id );
                    bValid = false;
                }
                link._parameter = linkParams._triggerCondition->_param;
                link._condition = AnimationConditionKind::Trigger;
            }
            _listLink.push_back( link );
        }
        return bValid;
    }

    bool AnimationGraphAsset::addComments( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const GraphCommentBox& comment : params._listComment )
        {
            if ( comment._id == 0 || VectorUtil::containsBy<&GraphCommentBox::_id>( _listComment, comment._id ) )
            {
                context.addError( "AnimationGraphAsset.CommentNeedsID", "comment id %# is 0 or repeats", comment._id );
                bValid = false;
                continue;
            }
            _listComment.push_back( comment );
        }
        return bValid;
    }

    bool AnimationGraphAsset::addBoneMasks( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const AnimationGraphBoneMaskParams& maskParams : params._listBoneMask )
        {
            if ( findBoneMask( maskParams._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphRepeatsBone", "bone mask '%#' has a repeated 'name'", maskParams._name.c_str() );
                bValid = false;
                continue;
            }
            // 프리셋 파일("file")이나 바로 적은 본문(<roots>, <bones>) 중 하나다. 둘 다 적으면 어느 쪽이 기준인지 모르므로 오류다.
            const bool bFromFile = maskParams._file.empty() == false;
            const bool bInline   = maskParams._listRoot.empty() == false || maskParams._listBone.empty() == false;
            if ( bFromFile && bInline )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphBoneMask2", "bone mask '%#' has both 'file' and inline bones", maskParams._name.c_str() );
                bValid = false;
                continue;
            }
            AnimationBoneMaskDef mask{};
            mask._name         = maskParams._name;
            const bool bLoaded = bFromFile ? mask.loadFromAsset( maskParams._file.getAssetID() ) : mask.assignEntries( maskParams, context );
            if ( bLoaded == false )
            {
                bValid = false;
                continue;
            }
            _listBoneMask.push_back( std::move( mask ) );
        }
        return bValid;
    }

    bool AnimationGraphAsset::addLayers( const AnimationGraphRootParams& params, ValidationContext& context )
    {
        bool bValid = true;
        for ( const AnimationGraphLayerDef& layer : params._listLayer )
        {
            const bool bNewName   = findLayer( layer._name ) == nullptr;
            const bool bOneSource = layer._clipName.empty() != layer._slotName.empty();
            if ( bNewName == false || bOneSource == false )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphRepeatsLayer", "layer '%#' needs exactly one of 'clip' and 'slot' (one of the other kind over a base layer needs _op=\"Replace\") and a 'name' no other layer has", layer._name.c_str() );
                bValid = false;
                continue;
            }
            if ( layer._maskName.empty() == false && findBoneMask( layer._maskName ) == nullptr )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphLayerNames", "layer '%#' names unknown bone mask '%#'", layer._name.c_str(), layer._maskName.c_str() );
                bValid = false;
                continue;
            }
            if ( AnimationGraphAssetInternal::acceptLoopMode( layer._loopMode, layer._name.c_str(), context ) == false )
            {
                bValid = false;
                continue;
            }
            _listLayer.push_back( layer );
        }
        return bValid;
    }

    const AnimationBoneMaskDef* AnimationGraphAsset::findBoneMask( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationBoneMaskDef::_name>( _listBoneMask, name );
    }

    const AnimationGraphLayerDef* AnimationGraphAsset::findLayer( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationGraphLayerDef::_name>( _listLayer, name );
    }

    const AnimationParameterEntry* AnimationGraphAsset::findParameter( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationParameterEntry::_name>( _listParameter, name );
    }

    void AnimationGraphAsset::declareParameter( const hashed_string& name, AnimationParameterKind kind )
    {
        if ( name.empty() || findParameter( name ) != nullptr )
            return;
        AnimationParameterEntry entry{};
        entry._name = name;
        entry._kind = kind;
        _listParameter.push_back( entry );
    }

    string AnimationGraphAsset::toXML() const
    {
        AnimationGraphRootParams params;
        params._entry = _entryNode;
        for ( const AnimationParameterEntry& parameter : _listParameter )
        {
            AnimationGraphParameterParams& parameterParams = params._listParameter.emplace_back();
            parameterParams._name                          = parameter._name;
            parameterParams._kind                          = parameter._kind;
            parameterParams._value                         = parameter._value;
        }
        for ( const AnimationGraphNode& node : _listNode )
        {
            params._listNode.push_back( AnimationGraphAssetInternal::makeNodeParams( node ) );
        }
        for ( const AnimationStateTransition& link : _listLink )
        {
            params._listLink.push_back( AnimationGraphAssetInternal::makeLinkParams( link ) );
        }
        for ( const AnimationBoneMaskDef& mask : _listBoneMask )
        {
            AnimationGraphBoneMaskParams& maskParams = params._listBoneMask.emplace_back();
            if ( mask._filePath.empty() )
                static_cast<AnimationBoneMaskRootParams&>( maskParams ) = mask.makeParams();
            maskParams._name = mask._name;
            maskParams._file = mask._filePath;
        }
        params._listLayer   = _listLayer;
        params._listComment = _listComment;

        XMLDocument doc;
        XMLFields::writeProperties( doc.appendRoot( "AnimationGraphAsset" ), params );
        return doc.saveToString();
    }

    void AnimationGraphAsset::collectNodeNames( vector<string>& outListName ) const
    {
        outListName.clear();
        outListName.reserve( _listNode.size() );
        for ( const AnimationGraphNode& node : _listNode )
        {
            if ( node._name.empty() == false )
                outListName.push_back( node._name );
        }
    }

    const AnimationGraphNode* AnimationGraphAsset::findNode( uint32 nodeID ) const
    {
        return VectorUtil::findBy<&AnimationGraphNode::_id>( _listNode, nodeID );
    }

    const AnimationGraphNode* AnimationGraphAsset::findNodeByName( string_view name ) const
    {
        if ( name.empty() )
            return nullptr;
        return VectorUtil::findBy<&AnimationGraphNode::_name>( _listNode, name );
    }

    const AnimationGraphNode* AnimationGraphAsset::findEntryNode() const
    {
        return findNodeByName( _entryNode );
    }

    const AnimationStateTransition* AnimationGraphAsset::findFinishTransition( uint32 fromNodeID ) const
    {
        return VectorUtil::findIf( _listLink, [&]( const AnimationStateTransition& link )
        { return link._fromNode == fromNodeID && link._condition == AnimationConditionKind::None; } );
    }

    SW_ASSET_TYPE( AnimationGraphAsset, AnimationGraphAsset::kAssetType );
} // namespace sw
