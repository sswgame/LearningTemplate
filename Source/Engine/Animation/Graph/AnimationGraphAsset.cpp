#include "pch.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/fixed_string.h"

#include "Engine/Animation/Graph/AnimationGraphParams.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AnimationGraphAssetInternal
        {
            static constexpr const utf8* kArrNodeChild[]       = { "blend_space", "pose_node" };
            static constexpr const utf8* kArrBlendSpaceChild[] = { "samples" };
            static constexpr const utf8* kArrPoseNodeChild[]   = { "inputs", "sections" };
            static constexpr const utf8* kArrLinkChild[]       = { "condition", "trigger" };
            static constexpr const utf8* kArrBoneMaskChild[]   = { "roots", "bones" };

            /** @brief `PingPong` 은 애니메이션 커서가 못 하므로 읽는 자리에서 거절합니다. */
            [[nodiscard]] static bool acceptLoopMode( LoopMode loopMode, const utf8* pOwner, ValidationContext& context )
            {
                if ( loopMode != LoopMode::PingPong )
                    return true;
                context.addError( "AnimationGraphAsset.LoopModePingPong", "'%#' loopMode PingPong is not supported by animation graphs (use Once or Loop)", pOwner );
                return false;
            }

            /**
             * @brief 원소 하나를 스키마 @p TParams 로 읽고, 자식 원소가 @p arrChild 안의 이름뿐인지 봅니다. 칸 하나라도 틀리면 false 입니다.
             * @details 모르는 자식은 @p context 에 적는다. 칸 읽기(XMLFields)는 아직 출처 이름을 받아 바로 로그한다.
             */
            template <typename TParams, size_t ChildCount>
            [[nodiscard]] static PropertyReadResult<TParams> readElement( const XMLNode& element, ValidationContext& context, const utf8* const ( &arrChild )[ChildCount] )
            {
                PropertyReadResult<TParams> result = XMLFields::readProperties<TParams>( element, context );
                result._bValid                     = element.reportUnknownChildren( arrChild, context ) && result._bValid;
                return result;
            }

            /** @brief 자식이 없는 원소 하나를 스키마 @p TParams 로 읽습니다. 규칙은 `readElement` 와 같습니다. */
            template <typename TParams>
            [[nodiscard]] static PropertyReadResult<TParams> readLeafElement( const XMLNode& element, ValidationContext& context )
            {
                PropertyReadResult<TParams> result = XMLFields::readProperties<TParams>( element, context );
                result._bValid                     = element.reportUnknownChildren( nullptr, 0, context ) && result._bValid;
                return result;
            }

            /** @brief @p parent 아래의 원소가 모두 @p pTag 인지 봅니다. 아니면 @p context 에 오류를 적고 false 입니다. */
            [[nodiscard]] static bool isTag( const XMLNode& element, const utf8* pTag, const utf8* pParentTag, ValidationContext& context )
            {
                if ( string_view{ element.getName() } == pTag )
                    return true;
                context.addError( "AnimationGraphAsset.UnexpectedElement", "<%#> holds only <%#> elements (found <%#>)", pParentTag, pTag, element.getName() );
                return false;
            }

            /** @brief 내용이 있는 자식 원소입니다. 빈 원소는 차이 파일이 물려받은 것을 비운 것이라 없는 것과 같습니다. */
            [[nodiscard]] static XMLNode findFilledChild( const XMLNode& parent, const utf8* pName )
            {
                const XMLNode child   = parent.findChild( pName );
                const bool    bFilled = child.isValid() && ( child.getFirstAttribute().isValid() || child.findChild().isValid() );
                return bFilled ? child : XMLNode{};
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
} // namespace sw

namespace sw
{
    bool AnimationGraphLink::isConditionMet( float32 parameterValue ) const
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

    bool AnimationGraphAsset::loadFromDiskFile( const DiskPath& diskPath )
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

    bool AnimationGraphAsset::parseBlendSpace( const XMLNode& blendSpaceXML, AnimationGraphNode& inoutNode, ValidationContext& context )
    {
        using Internal             = AnimationGraphAssetInternal;
        auto [params, bParamsRead] = Internal::readElement<AnimationGraphBlendSpaceParams>( blendSpaceXML, context, Internal::kArrBlendSpaceChild );
        if ( bParamsRead == false )
            return false;
        AnimationGraphBlendSpaceDef& def = inoutNode._blendSpace;
        def._parameterX                  = params._x;
        def._parameterY                  = params._y;
        def._notifyMode                  = params._notify;
        const uint32 axisCount           = def._parameterY.empty() ? 1u : 2u;
        const float2 axisMinimum{ params._minX, params._minY };
        const float2 axisMaximum{ params._maxX, params._maxY };
        (void)def._space.assign( axisCount, axisMinimum, axisMaximum, {} ); // 빈 표본은 상한에 걸리지 않는다. 축 범위 검사가 먼저다
        if ( def._parameterX.empty() )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphNodeBlend", "node \'%#\' has a blend space without an 'x' parameter", inoutNode._name.c_str() );
            return false;
        }
        if ( def._space.hasValidAxisRange() == false )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceAxisRange", "node \'%#\' blend space needs max_x > min_x%#", inoutNode._name.c_str(),
                              def._space.getAxisCount() == 2 ? " and max_y > min_y" : "" );
            return false;
        }

        bool                     bValid = true;
        vector<BlendSpaceSample> listSample;
        for ( XMLNode sampleXML = blendSpaceXML.findChild( "samples" ).findChild(); sampleXML.isValid(); sampleXML = sampleXML.findNextSibling() )
        {
            auto [sample, bSampleRead] = Internal::isTag( sampleXML, "sample", "samples", context ) ? Internal::readLeafElement<AnimationGraphSampleParams>( sampleXML, context )
                                                                                                    : PropertyReadResult<AnimationGraphSampleParams>{};
            if ( bSampleRead == false )
            {
                bValid = false;
                continue;
            }
            if ( sample._clip.empty() )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphNodeBlend4", "node \'%#\' blend space has a sample with an empty 'clip'", inoutNode._name.c_str() );
                bValid = false;
                continue;
            }
            listSample.push_back( BlendSpaceSample{
                float2{ sample._x, sample._y },
                hashed_string( sample._clip )
            } );
        }
        const uint32 sampleCount = static_cast<uint32>( listSample.size() );
        if ( def._space.assign( axisCount, axisMinimum, axisMaximum, std::move( listSample ) ) == false )
        {
            context.addError( "AnimationGraphAsset.BlendSpaceTooManySamples", "node \'%#\' blend space has %# samples (at most %#)", inoutNode._name.c_str(), sampleCount,
                              BlendSpace::kMaxSampleCount );
            return false;
        }
        if ( bValid && def._space.getSampleCount() == 0 )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphNodeBlend6", "node \'%#\' has a blend space without samples", inoutNode._name.c_str() );
            bValid = false;
        }
        // 범위 밖 표본은 가둔 파라미터가 닿지 못하고, 겹친 표본은 늘 가중치 0 이다 — 둘 다 조용히 버리지 않고 로드 오류로 멈춘다.
        if ( bValid && def._space.hasSampleOutsideAxisRange() )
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

    bool AnimationGraphAsset::parsePoseNode( const XMLNode& poseNodeXML, AnimationGraphNode& inoutNode, ValidationContext& context )
    {
        using Internal             = AnimationGraphAssetInternal;
        auto [params, bParamsRead] = Internal::readElement<AnimationGraphPoseNodeParams>( poseNodeXML, context, Internal::kArrPoseNodeChild );
        if ( bParamsRead == false )
            return false;
        AnimationGraphPoseNodeDef& def     = inoutNode._poseNode;
        def                                = AnimationGraphPoseNodeDef{};
        def._type                          = params._type;
        def._weightParameter               = params._weight;
        def._mirrorAxis                    = params._mirrorAxis;
        const AnimationPoseNodeType* pType = engine::getSubsystem<AnimationPoseNodeRegistrySubsystem>().findType( def._type );
        if ( pType == nullptr )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphNodeUnknown", "node \'%#\' has an unknown pose_node type '%#'", inoutNode._name.c_str(), def._type.c_str() );
            return false;
        }
        for ( XMLNode input = poseNodeXML.findChild( "inputs" ).findChild(); input.isValid(); input = input.findNextSibling() )
        {
            if ( Internal::isTag( input, "item", "inputs", context ) == false )
                return false;
            def._listInput.push_back( hashed_string( string_view{ input.getText() } ) );
        }
        for ( XMLNode sectionXML = poseNodeXML.findChild( "sections" ).findChild(); sectionXML.isValid(); sectionXML = sectionXML.findNextSibling() )
        {
            auto [section, bSectionRead] = Internal::isTag( sectionXML, "section", "sections", context )
                                             ? Internal::readLeafElement<AnimationGraphMontageSectionParams>( sectionXML, context )
                                             : PropertyReadResult<AnimationGraphMontageSectionParams>{};
            if ( bSectionRead == false )
                return false;
            def._listSection.push_back( AnimationMontageSection{ section._name, section._start, section._next, section._branchParam, section._branch } );
        }

        // 종류마다 요구하는 값은 그 종류의 계약이다(입력 수 · weight · 축 · 섹션 — 표가 정하고 어긴 까닭은 계약이 남긴다).
        return AnimationPoseNodeRegistrySubsystem::isSatisfiedBy( *pType, def, inoutNode._name );
    }

    bool AnimationGraphAsset::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        // 그래프 판정은 문맥 하나에 적고 읽기 끝에서 낸다. 블렌드 스페이스 · 포즈 노드 · 레이어 · 본 마스크 읽기는 노드 이름으로 따로 알린다.
        if ( root.isValid() == false )
        {
            context.addError( "AnimationGraphAsset.AnimationGraphExpectedAnimationGraphAsset", "expected an <AnimationGraphAsset> root element" );
            return false;
        }
        const PropertyReadResult<AnimationGraphRootParams> rootRead = XMLFields::readProperties<AnimationGraphRootParams>( root, context );
        bool                                               bValid   = XMLFields::hasOnlyFieldChildren<AnimationGraphRootParams>( root, context ) && rootRead._bValid;
        _entryNode                                                  = rootRead._value._entry; // 적지 않으면 빈 글(첫 노드)이다
        bValid                                                      = parseParameters( root, context ) && bValid;
        // 진입 대조는 노드가 다 읽힌 뒤에만 한다(깨진 노드를 가리키면 같은 원인이 두 번 나온다).
        const bool bNodesValid = loadNodes( root, context );
        bValid                 = bNodesValid && ( validateEntryNode( context ) && bValid );
        bValid                 = parseLinks( root, context ) && bValid;
        bValid                 = parseComments( root, context ) && bValid;
        if ( parseLayers( root, context ) == false )
            bValid = false;
        // 이름 대조는 나머지가 다 읽힌 뒤에만 한다(깨진 노드 · 링크의 이름까지 알리면 같은 원인이 두 번 나온다).
        if ( bValid )
            bValid = validateParameterUses( context );
        // 지면 비우지 않는다 — 부르는 parseText 가 새 값에 읽고 지면 버린다.
        return validateGraphIDs( context ) && bValid;
    }

    bool AnimationGraphAsset::parseParameters( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode parameterXML = root.findChild( "parameters" ).findChild(); parameterXML.isValid(); parameterXML = parameterXML.findNextSibling() )
        {
            auto [params, bParamsRead] = Internal::isTag( parameterXML, "parameter", "parameters", context ) ? Internal::readLeafElement<AnimationGraphParameterParams>( parameterXML, context )
                                                                                                             : PropertyReadResult<AnimationGraphParameterParams>{};
            if ( bParamsRead == false )
            {
                bValid = false;
                continue;
            }
            if ( params._name.empty() || findParameter( params._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.ParameterRepeats", "parameter '%#' has an empty or repeated 'name'", params._name.c_str() );
                bValid = false;
                continue;
            }
            // 불은 0 · 1 이고 트리거는 꺼진 채 시작한다(켜진 채 시작하는 트리거는 첫 프레임에 전이를 일으키는 데이터 실수다).
            const bool bNotBinary       = params._kind != AnimationParameterKind::Float && params._value != 0.0f && params._value != 1.0f;
            const bool bTriggerStartsOn = params._kind == AnimationParameterKind::Trigger && params._value != 0.0f;
            if ( bNotBinary || bTriggerStartsOn )
            {
                context.addError( "AnimationGraphAsset.ParameterDefault", "parameter '%#' of kind %# cannot start at %#", params._name.c_str(), getEnumName( params._kind ), params._value );
                bValid = false;
                continue;
            }
            AnimationParameterEntry entry{};
            entry._name  = params._name;
            entry._kind  = params._kind;
            entry._value = params._value;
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
        for ( const AnimationGraphLink& link : _listLink )
        {
            if ( VectorUtil::findBy<&AnimationGraphLink::_id>( _listLink, link._id ) != &link )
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

    bool AnimationGraphAsset::loadNodes( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode nodeXML = root.findChild( "nodes" ).findChild(); nodeXML.isValid(); nodeXML = nodeXML.findNextSibling() )
        {
            auto [params, bRead]         = Internal::isTag( nodeXML, "node", "nodes", context ) ? Internal::readElement<AnimationGraphNodeParams>( nodeXML, context, Internal::kArrNodeChild )
                                                                                                : PropertyReadResult<AnimationGraphNodeParams>{};
            const bool bLoopModeAccepted = bRead && ( params._loopMode.has_value() == false || Internal::acceptLoopMode( *params._loopMode, params._name.c_str(), context ) );
            if ( bLoopModeAccepted == false )
            {
                bValid = false;
                continue;
            }
            // 이름이 상태를 찾는 열쇠다(`findNodeByName` 은 첫 일치). 겹치면 진입 · 전이가 뒤 상태를 찾지 못하고, 비면 재생 이름이 없는 상태가 된다.
            if ( params._name.empty() )
            {
                context.addError( "AnimationGraphAsset.NodeNameEmpty", "노드 %# 에 'name' 이 없다", params._id );
                bValid = false;
                continue;
            }
            if ( findNodeByName( params._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.NodeNameRepeats", "노드 이름 '%#' 이 겹친다", params._name.c_str() );
                bValid = false;
                continue;
            }
            AnimationGraphNode node{};
            node._id                    = params._id;
            node._name                  = params._name;
            node._position              = float2{ params._x, params._y };
            node._syncGroup             = params._syncGroup;
            node._maxLODGrade           = params._maxLod;
            node._loopMode              = params._loopMode;
            const XMLNode blendSpaceXML = Internal::findFilledChild( nodeXML, "blend_space" );
            if ( blendSpaceXML.isValid() && parseBlendSpace( blendSpaceXML, node, context ) == false )
                bValid = false;
            const XMLNode poseNodeXML = Internal::findFilledChild( nodeXML, "pose_node" );
            if ( poseNodeXML.isValid() && parsePoseNode( poseNodeXML, node, context ) == false )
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

    bool AnimationGraphAsset::parseLinks( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode linkXML = root.findChild( "links" ).findChild(); linkXML.isValid(); linkXML = linkXML.findNextSibling() )
        {
            auto [params, bParamsRead] = Internal::isTag( linkXML, "link", "links", context ) ? Internal::readElement<AnimationGraphLinkParams>( linkXML, context, Internal::kArrLinkChild )
                                                                                              : PropertyReadResult<AnimationGraphLinkParams>{};
            if ( bParamsRead == false )
            {
                bValid = false;
                continue;
            }
            AnimationGraphLink link{};
            link._id        = params._id;
            link._fromNode  = params._from;
            link._toNode    = params._to;
            link._blend     = params._blend;
            link._blendMode = params._blendMode;
            link._halfLife  = params._halfLife;
            if ( link._blendMode == AnimationBlendMode::Inertialization && link._halfLife <= Duration::zero() )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphLinkUses", "link %# uses Inertialization without a positive 'halfLife'", link._id );
                bValid = false;
            }
            const XMLNode conditionXML = Internal::findFilledChild( linkXML, "condition" );
            if ( conditionXML.isValid() )
            {
                auto [condition, bConditionRead] = Internal::readLeafElement<AnimationGraphConditionParams>( conditionXML, context );
                if ( bConditionRead == false )
                    bValid = false;
                link._parameter = condition._param;
                link._condition = AnimationConditionKind::Compare;
                link._compare   = condition._op;
                link._threshold = condition._value;
            }
            const XMLNode triggerXML = Internal::findFilledChild( linkXML, "trigger" );
            if ( triggerXML.isValid() )
            {
                if ( conditionXML.isValid() )
                {
                    context.addError( "AnimationGraphAsset.AnimationGraphLinkBothConditions", "link %# has both <condition> and <trigger> (keep one, an empty element clears an inherited one)", link._id );
                    bValid = false;
                }
                auto [trigger, bTriggerRead] = Internal::readLeafElement<AnimationGraphTriggerParams>( triggerXML, context );
                if ( bTriggerRead == false )
                    bValid = false;
                link._parameter = trigger._param;
                link._condition = AnimationConditionKind::Trigger;
            }
            _listLink.push_back( link );
        }
        return bValid;
    }

    void AnimationGraphAsset::clear()
    {
        _listParameter.clear();
        _listNode.clear();
        _listLink.clear();
        _listBoneMask.clear();
        _listLayer.clear();
        _listComment.clear();
        _entryNode.clear();
        _baseID.clear();
    }

    bool AnimationGraphAsset::parseComments( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode commentXML = root.findChild( "comments" ).findChild(); commentXML.isValid(); commentXML = commentXML.findNextSibling() )
        {
            auto [params, bParamsRead] = Internal::isTag( commentXML, "comment", "comments", context ) ? Internal::readLeafElement<AnimationGraphCommentParams>( commentXML, context )
                                                                                                       : PropertyReadResult<AnimationGraphCommentParams>{};
            if ( bParamsRead == false )
            {
                bValid = false;
                continue;
            }
            if ( VectorUtil::containsBy<&GraphCommentBox::_id>( _listComment, params._id ) )
            {
                context.addError( "AnimationGraphAsset.CommentNeedsID", "comment id %# repeats", params._id );
                bValid = false;
                continue;
            }
            GraphCommentBox comment{};
            comment._id       = params._id;
            comment._text     = params._text;
            comment._position = float2{ params._x, params._y };
            comment._size     = float2{ params._w, params._h };
            _listComment.push_back( std::move( comment ) );
        }
        return bValid;
    }

    bool AnimationGraphAsset::parseLayers( const XMLNode& root, ValidationContext& context )
    {
        const bool bMasksValid = parseBoneMasks( root, context );
        return parseLayerDefs( root, context ) && bMasksValid;
    }

    bool AnimationGraphAsset::parseBoneMasks( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode maskXML = root.findChild( "bone_masks" ).findChild(); maskXML.isValid(); maskXML = maskXML.findNextSibling() )
        {
            auto [params, bParamsRead] = Internal::isTag( maskXML, "bone_mask", "bone_masks", context )
                                           ? Internal::readElement<AnimationGraphBoneMaskParams>( maskXML, context, Internal::kArrBoneMaskChild )
                                           : PropertyReadResult<AnimationGraphBoneMaskParams>{};
            if ( bParamsRead == false )
            {
                bValid = false;
                continue;
            }
            if ( params._name.empty() || findBoneMask( params._name ) != nullptr )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphRepeatsBone", "bone mask '%#' has an empty or repeated 'name'", params._name.c_str() );
                bValid = false;
                continue;
            }
            // 프리셋 파일("file")이나 바로 적은 본문(<roots>, <bones>) 중 하나다. 둘 다 적으면 어느 쪽이 기준인지 모르므로 오류다.
            const bool bFromFile = params._file.empty() == false;
            const bool bInline   = maskXML.findChild( "roots" ).isValid() || maskXML.findChild( "bones" ).isValid();
            if ( bFromFile && bInline )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphBoneMask2", "bone mask '%#' has both 'file' and inline bones", params._name.c_str() );
                bValid = false;
                continue;
            }
            AnimationBoneMaskDef mask{};
            mask._name = params._name;
            // 바로 적은 본문의 결과는 어느 마스크인지 머리에 단다 — 마스크 하나의 문맥을 두고 바로 낸다.
            fixed_string<constant::buffer::kMax256> label;
            label.assignFormatTruncated( "%# bone mask '%#'", context.getSourceLabel(), mask._name.c_str() );
            ValidationContext maskContext( label );
            const bool        bLoaded = bFromFile ? mask.loadFromAsset( params._file.id() ) : mask.parseObject( maskXML, maskContext );
            if ( maskContext.report() == false || bLoaded == false )
            {
                bValid = false;
                continue;
            }
            _listBoneMask.push_back( std::move( mask ) );
        }
        return bValid;
    }

    bool AnimationGraphAsset::parseLayerDefs( const XMLNode& root, ValidationContext& context )
    {
        using Internal = AnimationGraphAssetInternal;
        bool bValid    = true;
        for ( XMLNode layerXML = root.findChild( "layers" ).findChild(); layerXML.isValid(); layerXML = layerXML.findNextSibling() )
        {
            auto [params, bParamsRead] = Internal::isTag( layerXML, "layer", "layers", context ) ? Internal::readLeafElement<AnimationGraphLayerParams>( layerXML, context )
                                                                                                 : PropertyReadResult<AnimationGraphLayerParams>{};
            if ( bParamsRead == false )
            {
                bValid = false;
                continue;
            }
            const bool bNewName   = params._name.empty() == false && findLayer( params._name ) == nullptr;
            const bool bOneSource = params._clip.empty() != params._slot.empty();
            if ( bNewName == false || bOneSource == false )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphRepeatsLayer", "layer '%#' needs exactly one of 'clip' and 'slot' (one of the other kind over a base layer needs _op=\"Replace\") and a 'name' no other layer has", params._name.c_str() );
                bValid = false;
                continue;
            }
            if ( params._mask.empty() == false && findBoneMask( params._mask ) == nullptr )
            {
                context.addError( "AnimationGraphAsset.AnimationGraphLayerNames", "layer '%#' names unknown bone mask '%#'", params._name.c_str(), params._mask.c_str() );
                bValid = false;
                continue;
            }
            if ( Internal::acceptLoopMode( params._loopMode, params._name.c_str(), context ) == false )
            {
                bValid = false;
                continue;
            }
            AnimationGraphLayerDef layer{};
            layer._name            = params._name;
            layer._clipName        = params._clip;
            layer._slotName        = params._slot;
            layer._maskName        = params._mask;
            layer._weightParameter = params._weightParam;
            layer._weight          = params._weight;
            layer._halfLife        = params._halfLife;
            layer._maxLODGrade     = params._maxLod;
            layer._blend           = params._blend;
            layer._loopMode        = params._loopMode;
            _listLayer.push_back( layer );
        }
        return bValid;
    }

    void AnimationGraphAsset::writeLayers( const XMLNode& root ) const
    {
        if ( _listBoneMask.empty() == false )
        {
            const XMLNode masksXML = root.appendChild( "bone_masks" );
            for ( const AnimationBoneMaskDef& mask : _listBoneMask )
            {
                AnimationGraphBoneMaskParams params;
                params._name          = mask._name;
                params._file          = mask._filePath;
                const XMLNode maskXML = masksXML.appendChild( "bone_mask" );
                XMLFields::writeProperties( maskXML, params );
                if ( mask._filePath.empty() )
                    mask.writeObject( maskXML );
            }
        }
        if ( _listLayer.empty() )
            return;
        const XMLNode layersXML = root.appendChild( "layers" );
        for ( const AnimationGraphLayerDef& layer : _listLayer )
        {
            AnimationGraphLayerParams params;
            params._name        = layer._name;
            params._clip        = layer._clipName;
            params._slot        = layer._slotName;
            params._mask        = layer._maskName;
            params._weightParam = layer._weightParameter;
            params._weight      = layer._weight;
            params._halfLife    = layer._halfLife;
            params._maxLod      = layer._maxLODGrade;
            params._blend       = layer._blend;
            params._loopMode    = layer._loopMode;
            XMLFields::writeProperties( layersXML.appendChild( "layer" ), params );
        }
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

    void AnimationGraphAsset::writeNode( const XMLNode& nodesXML, const AnimationGraphNode& node )
    {
        AnimationGraphNodeParams params;
        params._id            = node._id;
        params._name          = node._name;
        params._x             = node._position._x;
        params._y             = node._position._y;
        params._syncGroup     = node._syncGroup;
        params._maxLod        = node._maxLODGrade;
        params._loopMode      = node._loopMode;
        const XMLNode nodeXML = nodesXML.appendChild( "node" );
        XMLFields::writeProperties( nodeXML, params );
        if ( node.hasBlendSpace() )
        {
            const AnimationGraphBlendSpaceDef& def = node._blendSpace;
            AnimationGraphBlendSpaceParams     blendSpace;
            blendSpace._x               = def._parameterX;
            blendSpace._y               = def._parameterY;
            blendSpace._notify          = def._notifyMode;
            blendSpace._minX            = def._space.getAxisMinimum()._x;
            blendSpace._maxX            = def._space.getAxisMaximum()._x;
            blendSpace._minY            = def._space.getAxisMinimum()._y;
            blendSpace._maxY            = def._space.getAxisMaximum()._y;
            const XMLNode blendSpaceXML = nodeXML.appendChild( "blend_space" );
            XMLFields::writeProperties( blendSpaceXML, blendSpace );
            const XMLNode samplesXML = blendSpaceXML.appendChild( "samples" );
            for ( const BlendSpaceSample& sample : def._space.getSamples() )
            {
                AnimationGraphSampleParams sampleProperties;
                sampleProperties._clip = sample._clipName;
                sampleProperties._x    = sample._position._x;
                sampleProperties._y    = sample._position._y;
                XMLFields::writeProperties( samplesXML.appendChild( "sample" ), sampleProperties );
            }
        }
        if ( node.hasPoseNode() )
        {
            const AnimationGraphPoseNodeDef& def = node._poseNode;
            AnimationGraphPoseNodeParams     poseNode;
            poseNode._type            = def._type;
            poseNode._weight          = def._weightParameter;
            poseNode._mirrorAxis      = def._mirrorAxis;
            const XMLNode poseNodeXML = nodeXML.appendChild( "pose_node" );
            XMLFields::writeProperties( poseNodeXML, poseNode );
            const XMLNode inputsXML = poseNodeXML.appendChild( "inputs" );
            for ( const hashed_string& input : def._listInput )
            {
                (void)inputsXML.appendChild( "item", string_view{ input.c_str() } );
            }
            if ( def._listSection.empty() == false )
            {
                const XMLNode sectionsXML = poseNodeXML.appendChild( "sections" );
                for ( const AnimationMontageSection& section : def._listSection )
                {
                    AnimationGraphMontageSectionParams sectionProperties;
                    sectionProperties._name        = section._name;
                    sectionProperties._start       = section._startSeconds;
                    sectionProperties._next        = section._next;
                    sectionProperties._branchParam = section._branchParameter;
                    sectionProperties._branch      = section._branch;
                    XMLFields::writeProperties( sectionsXML.appendChild( "section" ), sectionProperties );
                }
            }
        }
    }

    void AnimationGraphAsset::writeLink( const XMLNode& linksXML, const AnimationGraphLink& link )
    {
        AnimationGraphLinkParams params;
        params._id            = link._id;
        params._from          = link._fromNode;
        params._to            = link._toNode;
        params._blend         = link._blend;
        params._blendMode     = link._blendMode;
        params._halfLife      = link._halfLife;
        const XMLNode linkXML = linksXML.appendChild( "link" );
        XMLFields::writeProperties( linkXML, params );
        if ( link._condition == AnimationConditionKind::Trigger )
        {
            AnimationGraphTriggerParams trigger;
            trigger._param = link._parameter;
            XMLFields::writeProperties( linkXML.appendChild( "trigger" ), trigger );
            return;
        }
        if ( link._condition == AnimationConditionKind::None )
            return;
        AnimationGraphConditionParams condition;
        condition._param = link._parameter;
        condition._op    = link._compare;
        condition._value = link._threshold;
        XMLFields::writeProperties( linkXML.appendChild( "condition" ), condition );
    }

    string AnimationGraphAsset::toXML() const
    {
        XMLDocument   doc;
        const XMLNode root = doc.appendRoot( "AnimationGraphAsset" );
        if ( _entryNode.empty() == false )
            root.appendAttribute( "entry", string_view{ _entryNode } );

        if ( _listParameter.empty() == false )
        {
            const XMLNode parametersXML = root.appendChild( "parameters" );
            for ( const AnimationParameterEntry& parameter : _listParameter )
            {
                AnimationGraphParameterParams params;
                params._name  = parameter._name;
                params._kind  = parameter._kind;
                params._value = parameter._value;
                XMLFields::writeProperties( parametersXML.appendChild( "parameter" ), params );
            }
        }
        const XMLNode nodesXML = root.appendChild( "nodes" );
        for ( const AnimationGraphNode& node : _listNode )
        {
            writeNode( nodesXML, node );
        }
        const XMLNode linksXML = root.appendChild( "links" );
        for ( const AnimationGraphLink& link : _listLink )
        {
            writeLink( linksXML, link );
        }
        writeLayers( root );

        if ( _listComment.empty() == false )
        {
            const XMLNode commentsXML = root.appendChild( "comments" );
            for ( const GraphCommentBox& comment : _listComment )
            {
                AnimationGraphCommentParams params;
                params._id   = comment._id;
                params._text = comment._text;
                params._x    = comment._position._x;
                params._y    = comment._position._y;
                params._w    = comment._size._x;
                params._h    = comment._size._y;
                XMLFields::writeProperties( commentsXML.appendChild( "comment" ), params );
            }
        }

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

    const AnimationGraphLink* AnimationGraphAsset::findFinishLink( uint32 fromNodeID ) const
    {
        return VectorUtil::findIf( _listLink, [&]( const AnimationGraphLink& link )
        { return link._fromNode == fromNodeID && link._condition == AnimationConditionKind::None; } );
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( AnimationGraphAsset, AnimationGraphAsset::kAssetType );
} // namespace sw
