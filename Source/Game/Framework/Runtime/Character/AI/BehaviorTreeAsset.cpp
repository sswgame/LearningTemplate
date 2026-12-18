#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Core/Base/ReadResult.h"
#include "Core/String/StringUtil.h"

#include "Engine/Behavior/ActionRegistry.h"
#include "Engine/Behavior/ConditionExpr.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeNodeData.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct BehaviorTreeAssetInternal
        {
            /** @brief 원소에 적을 수 있는 공통 속성입니다. 칸 구조체가 아니라 노드가 직접 듭니다. */
            static bool isHandRead( const utf8* pName )
            {
                return XMLNode::isSameName( pName, "id" ) || XMLNode::isSameName( pName, "name" );
            }

            /** @brief 작업 노드에서 동작 칸이 아닌 속성입니다. */
            static bool isTaskOwnAttribute( const utf8* pName )
            {
                return isHandRead( pName ) || XMLNode::isSameName( pName, "task" );
            }

            /** @brief 작업 노드의 스키마를 읽을 때 `task` 말고는 모두 동작의 칸이다. */
            static bool isNotTaskField( const utf8* pName )
            {
                return XMLNode::isSameName( pName, "task" ) == false;
            }

            /** @brief 종류와 스키마의 짝은 이 switch 하나다 — 읽기 · 쓰기 · 인스펙터가 모두 이것을 지난다. */
            static const InstancedStructOps& findPropertiesOps( BehaviorNodeKind type )
            {
                switch ( type )
                {
                    case BehaviorNodeKind::Selector:
                        return InstancedStructOps::of<BehaviorSelectorParams>();
                    case BehaviorNodeKind::Repeat:
                        return InstancedStructOps::of<BehaviorRepeatParams>();
                    case BehaviorNodeKind::Cooldown:
                    case BehaviorNodeKind::TimeLimit:
                    case BehaviorNodeKind::Wait:
                        return InstancedStructOps::of<BehaviorTimedParams>();
                    case BehaviorNodeKind::BlackboardCondition:
                        return InstancedStructOps::of<BehaviorConditionDecoratorParams>();
                    case BehaviorNodeKind::Condition:
                        return InstancedStructOps::of<BehaviorConditionParams>();
                    case BehaviorNodeKind::Action:
                        return InstancedStructOps::of<BehaviorActionParams>();
                    case BehaviorNodeKind::MoveTo:
                        return InstancedStructOps::of<BehaviorMoveToParams>();
                    case BehaviorNodeKind::SubTree:
                        return InstancedStructOps::of<BehaviorSubTreeParams>();
                    case BehaviorNodeKind::Sequence:
                    case BehaviorNodeKind::Inverter:
                    case BehaviorNodeKind::ForceSuccess:
                        break;
                }
                return InstancedStructOps::of<EmptyParams>();
            }

            /** @brief 잎 노드(자식을 가질 수 없는 종류)인지 판정합니다. */
            static bool isLeaf( BehaviorNodeKind type )
            {
                return type == BehaviorNodeKind::Action || type == BehaviorNodeKind::Condition || type == BehaviorNodeKind::Wait || type == BehaviorNodeKind::MoveTo || type == BehaviorNodeKind::SubTree;
            }
        };

        /** @brief 노드 원소 하나와 그 아래를 읽어 트리에 더하는 읽기 상태입니다. */
        class BehaviorTreeReader
        {
        public:
            BehaviorTreeReader( BehaviorTree& tree, ValidationContext& context, DataInheritanceSource& source )
                : _tree{ tree }
                , _source{ source }
                , _context{ context }
                , _listChain{}
            {
            }

            /** @brief @p node 와 자손을 읽어 @p parent 아래에 더합니다. 하나라도 틀리면 false 이고, 읽을 수 있는 나머지는 계속 읽어 오류를 모두 알립니다. */
            [[nodiscard]] bool readNode( const XMLNode& node, const optional<int32>& parent, uint32 depth );

        private:
            /** @brief 칸을 읽은 노드 하나를 트리에 더합니다. 틀린 식 · 모르는 동작이면 더하지 않고 오류입니다(이유는 로그). */
            [[nodiscard]] expected<int32> addNode( const BehaviorTreeNodeData& data, const XMLNode& node, const optional<int32>& parent, bool& inoutbValid );
            /** @brief `<SubTree tree="…">` 를 그 자리에 펼칩니다. 순환 · 없는 파일 · 틀린 파일은 오류입니다. */
            [[nodiscard]] bool expandSubTree( const string& treePath, optional<int32> parent, uint32 depth );

        private:
            BehaviorTree&          _tree;
            DataInheritanceSource& _source;
            ValidationContext&     _context;
            vector<string>         _listChain; ///< 펼치는 중인 하위 트리 파일(순환 검사)
        };

        bool BehaviorTreeReader::expandSubTree( const string& treePath, optional<int32> parent, uint32 depth )
        {
            for ( const string& active : _listChain )
            {
                if ( active == treePath )
                {
                    _context.addError( "BehaviorTreeAsset.SubTreeCycle", "<SubTree tree=\"%#\"> includes itself", treePath.c_str() );
                    return false;
                }
            }
            string text;
            if ( _source.readText( treePath, text ) == false )
            {
                _context.addError( "BehaviorTreeAsset.SubTreeNotFound", "<SubTree tree=\"%#\"> cannot be read", treePath.c_str() );
                return false;
            }
            string flatText;
            if ( DataInheritance::flatten( text, treePath, DataInheritanceSchema::makeBehaviorTree(), _source, flatText ) == false )
                return false;
            XMLDocument document;
            if ( document.parse( flatText, treePath ) == false )
            {
                _context.addError( "BehaviorTreeAsset.SubTreeUnreadable", "<SubTree tree=\"%#\">: %#", treePath.c_str(), document.getLastError().c_str() );
                return false;
            }
            const XMLNode root  = document.getRoot( "BehaviorTree" );
            const XMLNode first = root.isValid() ? root.findChild() : XMLNode{};
            if ( first.isValid() == false || first.findNextSibling().isValid() )
            {
                _context.addError( "BehaviorTreeAsset.SubTreeNeedsOneRoot", "<SubTree tree=\"%#\"> needs a <BehaviorTree> with exactly one root node", treePath.c_str() );
                return false;
            }
            _listChain.push_back( treePath );
            const bool bValid = readNode( first, std::move( parent ), depth );
            _listChain.pop_back();
            return bValid;
        }

        expected<int32> BehaviorTreeReader::addNode( const BehaviorTreeNodeData& data, const XMLNode& node, const optional<int32>& parent, bool& inoutbValid )
        {
            const string name = data._name.empty() ? string( node.getName() ) : data._name; // 이름이 없으면 원소 이름(편집기 표시와 같다)
            switch ( data._type )
            {
                case BehaviorNodeKind::Selector:
                {
                    return _tree.addSelector( parent, name.c_str(), data._params.find<BehaviorSelectorParams>()->_bReactive );
                }
                case BehaviorNodeKind::Sequence:
                {
                    return _tree.addSequence( parent, name.c_str() );
                }
                case BehaviorNodeKind::Inverter:
                {
                    return _tree.addInverter( parent );
                }
                case BehaviorNodeKind::ForceSuccess:
                {
                    return _tree.addForceSuccess( parent );
                }
                case BehaviorNodeKind::Repeat:
                {
                    return _tree.addRepeat( parent, data._params.find<BehaviorRepeatParams>()->_count );
                }
                case BehaviorNodeKind::Cooldown:
                {
                    return _tree.addCooldown( parent, data._params.find<BehaviorTimedParams>()->_duration );
                }
                case BehaviorNodeKind::TimeLimit:
                {
                    return _tree.addTimeLimit( parent, data._params.find<BehaviorTimedParams>()->_duration );
                }
                case BehaviorNodeKind::Wait:
                {
                    return _tree.addWait( parent, data._params.find<BehaviorTimedParams>()->_duration );
                }
                case BehaviorNodeKind::MoveTo:
                {
                    const BehaviorMoveToParams* pParams = data._params.find<BehaviorMoveToParams>();
                    return _tree.addMoveTo( parent, hashed_string( pParams->_key ), pParams->_repathDistance );
                }
                case BehaviorNodeKind::BlackboardCondition:
                {
                    const BehaviorConditionDecoratorParams* pParams = data._params.find<BehaviorConditionDecoratorParams>();
                    ConditionExpr                           condition;
                    if ( ConditionExpr::compile( pParams->_test, _context.getSourceLabel(), condition, GameFlags::makeNameResolver() ) )
                        return _tree.addConditionDecorator( parent, name.c_str(), condition, pParams->_abort );
                    break;
                }
                case BehaviorNodeKind::Condition:
                {
                    ConditionExpr condition;
                    if ( ConditionExpr::compile( data._params.find<BehaviorConditionParams>()->_test, _context.getSourceLabel(), condition, GameFlags::makeNameResolver() ) )
                        return _tree.addCondition( parent, name.c_str(), condition );
                    break;
                }
                case BehaviorNodeKind::Action:
                {
                    // 동작 이름이 있는지는 런타임만 본다 — 편집기는 아직 안 만든 동작의 트리도 연다(`BehaviorTreeEditModel::collectIssues`).
                    const string&            task   = data._params.find<BehaviorActionParams>()->_task;
                    const ActionEntry* const pEntry = ActionRegistry::find( task );
                    if ( pEntry != nullptr && data._actionParams.isValid() )
                        return _tree.addAction( parent, name.c_str(), GameActionCall::make( *pEntry, data._actionParams ) );
                    _context.addError( "BehaviorTreeAsset.NamesUnknownTaskRegistered", "<%#> names the unknown task '%#' (registered: %#)", node.getName(), task.c_str(), ActionRegistry::joinNames().c_str() );
                    break;
                }
                case BehaviorNodeKind::SubTree:
                {
                    return _tree.addSubTreeSlot( parent, name.c_str(), hashed_string( data._params.find<BehaviorSubTreeParams>()->_slot ) );
                }
            }
            inoutbValid = false;
            return unexpected( Error{ ErrorKind::InvalidArgument, "the behavior tree node was not added" } ); // 이유는 위에서 로그로 남겼다
        }

        bool BehaviorTreeReader::readNode( const XMLNode& node, const optional<int32>& parent, uint32 depth )
        {
            if ( BehaviorTreeNames::kDepthLimits.allowsDepth( depth ) == false )
            {
                _context.addError( "BehaviorTreeAsset.NestedDeeperLevels", "<%#> is nested deeper than %# levels", node.getName(), BehaviorTreeNames::kDepthLimits._maxDepth );
                return false;
            }
            BehaviorNodeKind type{};
            if ( BehaviorTreeNames::parse( node.getName(), type ) == false )
            {
                _context.addError( "BehaviorTreeAsset.UnknownBehaviorTreeNode", "unknown behavior tree node <%#> (%#)", node.getName(), BehaviorTreeNames::joinNodeTypeNames().c_str() );
                return false;
            }

            BehaviorTreeNodeData data;
            bool                 bValid = BehaviorTreeXML::readNodeProperties( node, type, _context, data );
            if ( bValid == false )
                return false; // 칸이 틀린 노드는 뜻을 모른다 - 스키마 값을 믿고 더하지 않는다
            if ( type == BehaviorNodeKind::SubTree )
            {
                const BehaviorSubTreeParams* pParams = data._params.find<BehaviorSubTreeParams>();
                if ( pParams->_tree.empty() == pParams->_slot.empty() )
                {
                    _context.addError( "BehaviorTreeAsset.SubTreeNeedsOne", "<SubTree> needs exactly one of tree / slot" );
                    return false;
                }
                if ( pParams->_tree.empty() == false )
                    return expandSubTree( pParams->_tree.path(), parent, depth );
            }
            const expected<int32> index = addNode( data, node, parent, bValid );
            if ( BehaviorTreeNames::isLeaf( type ) )
            {
                if ( node.findChild() )
                {
                    _context.addError( "BehaviorTreeAsset.LeafCannotChildNodes", "<%#> is a leaf and cannot have child nodes", node.getName() );
                    bValid = false;
                }
                return bValid;
            }
            if ( index.has_value() == false )
                return false; // 노드를 더하지 못했다 - 아래를 읽을 부모가 없다
            for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
            {
                bValid = readNode( child, *index, depth + 1 ) && bValid;
            }
            return bValid;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool BehaviorTreeNames::parse( string_view text, BehaviorNodeKind& outValue )
    {
        const optional<BehaviorNodeKind> value = tryParseEnum<BehaviorNodeKind>( text );
        if ( value.has_value() )
            outValue = *value;
        return value.has_value();
    }

    bool BehaviorTreeNames::parse( string_view text, BehaviorAbortMode& outValue )
    {
        const optional<BehaviorAbortMode> value = tryParseEnum<BehaviorAbortMode>( text );
        if ( value.has_value() )
            outValue = *value;
        return value.has_value();
    }

    string BehaviorTreeNames::joinNodeTypeNames()
    {
        string          text;
        const EnumInfo* pInfo = findEnumInfo<BehaviorNodeKind>();
        if ( pInfo == nullptr )
            return text;
        for ( const EnumeratorInfo& enumerator : pInfo->_listEnumerator )
        {
            text += text.empty() ? "" : ", ";
            text += enumerator._name.view();
        }
        return text;
    }

    bool BehaviorTreeNames::isLeaf( BehaviorNodeKind type )
    {
        return BehaviorTreeAssetInternal::isLeaf( type );
    }

    bool BehaviorTreeNames::isDecorator( BehaviorNodeKind type )
    {
        const bool bComposite = type == BehaviorNodeKind::Selector || type == BehaviorNodeKind::Sequence;
        return bComposite == false && BehaviorTreeAssetInternal::isLeaf( type ) == false;
    }
} // namespace sw

namespace sw
{
    void BehaviorTreeXML::resetNodeProperties( BehaviorNodeKind type, BehaviorTreeNodeData& inoutData )
    {
        inoutData._type         = type;
        inoutData._params       = InstancedStruct( BehaviorTreeAssetInternal::findPropertiesOps( type ) );
        inoutData._actionParams = InstancedStruct{};
        inoutData._listRawParam.clear();
    }

    bool BehaviorTreeXML::readNodeProperties( const XMLNode& node, BehaviorNodeKind type, ValidationContext& context, BehaviorTreeNodeData& inoutData )
    {
        using Internal = BehaviorTreeAssetInternal;
        resetNodeProperties( type, inoutData );
        inoutData._inheritID = string( node.getAttributeText( "id" ) );
        inoutData._name      = string( node.getAttributeText( "name" ) );
        const InstancedStruct defaults( *inoutData._params.getOps() );
        if ( type != BehaviorNodeKind::Action )
            return XMLFields::readProperties( node, inoutData._params.getInstance(), defaults.getInstance(), *inoutData._params.getType(), context, &Internal::isHandRead );
        bool                     bValid = XMLFields::readProperties( node, inoutData._params.getInstance(), defaults.getInstance(), *inoutData._params.getType(), context, &Internal::isNotTaskField );
        const ActionEntry* const pEntry = ActionRegistry::find( inoutData._params.find<BehaviorActionParams>()->_task );
        if ( pEntry != nullptr )
        {
            inoutData._actionParams = InstancedStruct( *pEntry->_pParamsOps );
            const InstancedStruct actionDefaults( *pEntry->_pParamsOps );
            return XMLFields::readProperties( node, inoutData._actionParams.getInstance(), actionDefaults.getInstance(), *inoutData._actionParams.getType(), context, &Internal::isTaskOwnAttribute ) &&
                   bValid;
        }
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( Internal::isTaskOwnAttribute( attribute.getName() ) == false )
                inoutData._listRawParam.push_back( BehaviorRawParam{ string( attribute.getName() ), string( attribute.getValue() ) } );
        }
        return bValid;
    }

    void BehaviorTreeXML::writeNodeProperties( const XMLNode& node, const BehaviorTreeNodeData& data )
    {
        if ( data._inheritID.empty() == false )
            node.setAttribute( "id", string_view{ data._inheritID } );
        if ( data._name.empty() == false )
            node.setAttribute( "name", string_view{ data._name } );
        const InstancedStruct defaults( BehaviorTreeAssetInternal::findPropertiesOps( data._type ) );
        XMLFields::writeProperties( node, data._params.getInstance(), defaults.getInstance(), *data._params.getType() );
        if ( data._actionParams.isValid() )
        {
            const InstancedStruct defaultParams( *data._actionParams.getOps() );
            XMLFields::writeProperties( node, data._actionParams.getInstance(), defaultParams.getInstance(), *data._actionParams.getType() );
        }
        for ( const BehaviorRawParam& param : data._listRawParam )
        {
            node.setAttribute( param._name.c_str(), string_view{ param._value } );
        }
    }

    void BehaviorTreeXML::selectTask( BehaviorTreeNodeData& inoutData, string_view task )
    {
        BehaviorActionParams* const pParams = inoutData._params.find<BehaviorActionParams>();
        if ( pParams == nullptr )
            return;
        pParams->_task = string( task );
        inoutData._listRawParam.clear();
        const ActionEntry* const pEntry = ActionRegistry::find( task );
        inoutData._actionParams         = pEntry != nullptr ? InstancedStruct( *pEntry->_pParamsOps ) : InstancedStruct{};
    }
} // namespace sw

namespace sw
{
    BehaviorTreeAsset::BehaviorTreeAsset()
        : _tree{}
        , _pSource{ nullptr }
    {
    }

    bool BehaviorTreeAsset::loadFromAsset( const AssetID& assetID )
    {
        string text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "BehaviorTreeAsset.FileNotFound", "Behavior tree '%#' cannot be read", assetID.view() );
            return false;
        }
        // 에셋 id 로 읽는다 - 조건 · 덮어쓰기 층 · 다시 읽기 기록이 이 합성 한 길을 지난다.
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::compose( text, assetID.view(), AssetComposeContext::forSchema( &DataInheritanceSchema::makeBehaviorTree ).withAsset( assetID ), flatText, bComposed ) == false )
        {
            _tree = BehaviorTree{};
            return false;
        }
        DataInheritanceAssetSource source;
        return readFlatText( bComposed ? string_view( flatText ) : string_view( text ), assetID.view(), source );
    }

    bool BehaviorTreeAsset::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        DataInheritanceAssetSource source;
        return loadFromDetachedText( xmlText, sourceName, source );
    }

    bool BehaviorTreeAsset::loadFromDetachedText( string_view xmlText, string_view sourceName, DataInheritanceSource& source )
    {
        // 쿠킹본은 이미 펼쳤다 — 글 검색 한 번으로 지나간다.
        string flatText;
        if ( DataInheritance::flatten( xmlText, sourceName, DataInheritanceSchema::makeBehaviorTree(), source, flatText ) == false )
        {
            _tree = BehaviorTree{};
            return false;
        }
        return readFlatText( flatText, sourceName, source );
    }

    bool BehaviorTreeAsset::readFlatText( string_view flatText, string_view sourceName, DataInheritanceSource& source )
    {
        // 하위 파일을 찾는 곳은 새 값에 놓는다. 베이스의 글 읽기는 빈 새 값에 읽어 이 객체의 `_pSource` 를 보지 못한다(빈 포인터로 하위 트리를 찾았다).
        return StagedRead::into( *this, [&]( BehaviorTreeAsset& staged )
        {
            staged._pSource    = &source;
            const bool bLoaded = XMLCatalogLoader::loadFromDetachedText( &staged, &XMLCatalog::readRoot, flatText, sourceName, kXMLRootName );
            staged._pSource    = nullptr;
            return bLoaded;
        } );
    }

    XMLElementReadResult BehaviorTreeAsset::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        _tree = BehaviorTree{};
        // 손 읽기: 트리는 원소 이름이 노드 종류인 재귀 구조라 원소 표로 적을 수 없다 — 루트 아래 노드 하나를 읽기 도구(`BehaviorTreeReader`)에 넘긴다.
        // 루트 모양 판정은 문맥에 적고 노드 읽기 앞에서 낸다.
        const XMLNode& rootNode = root.getRawNode();
        bool           bValid   = rootNode.reportUnknownAttributes( nullptr, 0, context );
        const XMLNode  first    = rootNode.findChild();
        if ( first.isValid() == false )
        {
            context.addError( "BehaviorTreeAsset.BehaviorTreeNoRoot", "the behavior tree has no root node" );
            return XMLElementReadResult::makeFailed();
        }
        if ( first.findNextSibling().isValid() )
        {
            context.addError( "BehaviorTreeAsset.BehaviorTreeMoreOne", "the behavior tree has more than one root node - wrap them in a <Selector> or <Sequence>" );
            bValid = false;
        }
        // 쓰는 쪽이 글을 직접 넘기는 길이 없도록 공개 읽기가 모두 `_pSource` 를 채운다.
        BehaviorTreeReader reader( _tree, context, *_pSource );
        bValid = reader.readNode( first, nullopt, 0 ) && bValid;
        if ( bValid && _tree.isValid() == false )
        {
            context.addError( "BehaviorTreeAsset.BehaviorTreeNotValid", "the behavior tree is not valid (decorators need exactly one child, composites at least one)" );
            bValid = false;
        }
        if ( bValid == false )
        {
            _tree = BehaviorTree{};
            return XMLElementReadResult::makeFailed();
        }
        return XMLElementReadResult::makeCounted( static_cast<uint32>( _tree.getNodeCount() ), 0 ); // 틀린 노드가 있으면 위에서 멈췄다
    }
} // namespace sw

namespace sw
{
    BehaviorSubTreeParams::BehaviorSubTreeParams() = default;

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<BehaviorTreeAsset>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( BehaviorTreeAsset, BehaviorTreeAsset, SW_GAME_API, BehaviorTreeAsset::kAssetType.withLoader( AssetTypeLoader::of<BehaviorTreeAsset>( MemoryTag::Game ) ) );
} // namespace sw
