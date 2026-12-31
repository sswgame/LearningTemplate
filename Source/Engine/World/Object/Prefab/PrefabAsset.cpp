#include "pch.h"

#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/ByteRange.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/ScopedAssetLoad.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Object/Prefab/PrefabPathStack.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

/**
 * @file PrefabAsset.cpp
 * @brief 프리팹 에셋의 형식 둘(저작 XML · PFB2 바이너리) 읽기 · 쓰기와 변형 · 중첩 노드 표현을 구현합니다.
 * @details 로드 캐시 · 스폰 · 펼치기 · 쿠킹은 `PrefabCache.cpp` 다(언리얼이 에셋 직렬화와 스폰을 `UObject` 로드 · `SpawnActor` 로 가르는 나눔).
 */

namespace sw
{
    namespace
    {
        /** @brief 이 파일의 도우미입니다. 해체 열쇠는 상태를 굽는 씬 밖 매니저를 비우는 데만 쓴다(`bakeSpawnTemplate`). */
        struct PrefabAssetInternal : private PassKeyAccess<ObjectDestructionKey>
        {
            static constexpr int32 kMinArchiveBytes = 12; ///< 머리(표 + 판)보다 짧으면 프리팹 바이트가 아니다

            static constexpr const utf8* kRoot           = "Prefab";
            static constexpr const utf8* kGameObject     = "GameObject";
            static constexpr const utf8* kNestedInstance = "PrefabInstance";
            static constexpr const utf8* kBaseName       = "PrefabBase"; ///< 이름 없는 프리팹의 원형 오브젝트 이름입니다(`tryMakeBaseState`).

            /**
             * @brief 노드의 지역 id 키 글 @p text 를 @p outNode 에 읽습니다. 비었거나 꼴이 틀리면 오류로 false 입니다(다른 노드로 대신하지 않는다).
             * @details 옛 노드(id 없음 — 부품 키가 목록 인덱스)는 받지 않는다. 인덱스는 앞 노드를 지우거나 끼우면 바깥 덮어쓰기가 다른 부품을 가리킨다.
             */
            [[nodiscard]] static bool readNodeLocalID( const string& text, PrefabInstanceNode& outNode, string_view sourceName )
            {
                if ( text.empty() )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.NestedLocalIDMissing", "Nested prefab instance '%#' in '%#' has no localID - old index-keyed nodes are no longer read", outNode._name, sourceName );
                    return false;
                }
                const optional<uint64> localID = ComponentStableKey::parseKey( text );
                if ( localID.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.NestedLocalIDInvalid", "Nested prefab instance '%#' in '%#' has localID '%#' that is not '#' and 16 lowercase hex digits", outNode._name, sourceName, text );
                    return false;
                }
                outNode._localID = *localID;
                return true;
            }

            /** @brief @p path 가 목록에 없으면 끝에 더합니다(대소문자 · 구분자를 무시한 캐시 키로 비교한다). @p inoutListKey 는 @p inoutListPath 와 같은 자리의 캐시 키라 목록 원소마다 키를 다시 만들지 않는다. */
            static void appendUniquePath( const string& path, vector<string>& inoutListPath, vector<string>& inoutListKey )
            {
                if ( path.empty() )
                    return;
                string key = PrefabCache::makeCacheKey( path );
                for ( const string& existing : inoutListKey )
                {
                    if ( StringUtil::equals( existing, key, TextCase::IgnoreCase ) )
                        return;
                }
                inoutListPath.push_back( path );
                inoutListKey.push_back( std::move( key ) );
            }

            /**
             * @brief 노드 목록이 규칙(부모가 자기보다 앞, 원본 경로나 펼친 상태가 있음, 펼친 노드는 부품 경로가 있고 저작본 노드는 없음, 같은 부모 아래 지역 id 가 겹치지 않음)을
             *        지키면 true 입니다. 어긴 노드를 오류로 알립니다.
             */
            static bool isEveryNodeWellFormed( const vector<PrefabInstanceNode>& listNode, string_view sourceName )
            {
                for ( size_t index = 0; index < listNode.size(); ++index )
                {
                    const PrefabInstanceNode& node = listNode[index];
                    // 같은 부모 아래 두 노드의 지역 id 가 같으면 부품 키(`#<16진>`)가 겹쳐 바깥 덮어쓰기(`<Part path>`)가 어느 부품의 것인지 가릴 수 없다. 손 · 병합으로 겹친
                    // 파일이라 새 id 를 주어 고치지 않고 읽지 않는다. 0 은 코드가 아직 id 를 주지 않은 노드다(파일의 노드는 `readNodeLocalID` 가 0 을 거절한다).
                    for ( size_t earlier = 0; earlier < index && node._localID != 0; ++earlier )
                    {
                        const PrefabInstanceNode& other = listNode[earlier];
                        if ( other._parentIndex != node._parentIndex || other._localID != node._localID )
                            continue;
                        SW_LOG_ERROR_ID( "PrefabAsset.NestedLocalIDDuplicate", "'%#' 의 중첩 프리팹 인스턴스 '%#' 와 '%#' 에 같은 localID %# 가 적혀 있다 - 같은 부모 아래 노드의 id 는 서로 달라야 한다. "
                                                                               "프리팹을 읽지 않는다",
                                         sourceName, other._name, node._name, ComponentStableKey::formatKey( node._localID ) );
                        return false;
                    }
                    const bool bParentOk   = PrefabInstanceNode::kRootParent <= node._parentIndex && node._parentIndex < static_cast<int32>( index );
                    const bool bHasSource  = node.isResolved() || node._prefabPath.empty() == false;
                    const bool bPartPathOk = node.isResolved() != node._partPath.empty();
                    const bool bWellFormed = bParentOk && bHasSource && bPartPathOk;
                    if ( bWellFormed )
                        continue;
                    const utf8* pProblem = bParentOk == false  ? "a parent that does not come before it"
                                         : bHasSource == false ? "no prefab path"
                                                               : "a part path only a flattened (cooked) node may have, or a flattened node without one";
                    SW_LOG_ERROR_ID( "PrefabAsset.NestedPrefabInstancePrefab", "Nested prefab instance #%# ('%#') in '%#' has %# - the prefab is not loaded", static_cast<uint32>( index ), node._name, sourceName, pProblem );
                    return false;
                }
                return true;
            }

            /** @brief `<PrefabInstance>` 가 받는 자식 원소 이름이면 true 입니다(붙은 노드 · 덮어쓰기). 이름으로 골라 읽으므로 읽기가 다른 이름을 알리게 한다. */
            static bool isNodeChildName( const utf8* pName ) { return XMLNode::isSameName( pName, kNestedInstance ) || XMLNode::isSameName( pName, PrefabOverrides::kRootName ); }
            /** @brief 루트 `<Prefab>` 이 받는 자식 원소 이름이면 true 입니다. */
            static bool isRootChildName( const utf8* pName ) { return isNodeChildName( pName ) || XMLNode::isSameName( pName, kGameObject ); }

            /** @brief `<PrefabInstance>` 원소들(@p parent 의 자식)을 읽어 끝에 더합니다.안에 둔 `<PrefabInstance>` 는 그 노드에 붙는 노드입니다. */
            [[nodiscard]] static bool readNodesFromXML( const XMLNode& parent, int32 parentIndex, vector<PrefabInstanceNode>& inoutListNode, ValidationContext& context )
            {
                for ( const XMLNode element : parent.children( kNestedInstance ) )
                {
                    auto [params, bParamsRead] = XMLFields::readProperties<PrefabInstanceParams>( element, context, nullptr, &isNodeChildName );
                    if ( bParamsRead == false || element.reportRepeatedChild( PrefabOverrides::kRootName, context ) == false )
                        return false;
                    PrefabInstanceNode node{};
                    node._name        = std::move( params._name );
                    node._prefabPath  = params._prefab.path();
                    node._attachKey   = std::move( params._attach );
                    node._parentIndex = parentIndex;
                    if ( readNodeLocalID( params._localID, node, context.getSourceLabel() ) == false )
                        return false;
                    const XMLNode overrides = element.findChild( PrefabOverrides::kRootName );
                    if ( overrides.isValid() )
                        node._overrideXML = overrides.toString();
                    inoutListNode.push_back( std::move( node ) );
                    if ( readNodesFromXML( element, static_cast<int32>( inoutListNode.size() - 1 ), inoutListNode, context ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 부모가 @p parentIndex 인 노드를 `<PrefabInstance>` 로 씁니다(그 노드에 붙는 노드는 안에). 오버라이드가 XML 이 아니면 false 입니다. */
            [[nodiscard]] static bool writeNodesToXML( XMLNode parent, const vector<PrefabInstanceNode>& listNode, int32 parentIndex )
            {
                for ( size_t index = 0; index < listNode.size(); ++index )
                {
                    const PrefabInstanceNode& node = listNode[index];
                    if ( node._parentIndex != parentIndex )
                        continue;
                    XMLNode element = parent.appendChild( kNestedInstance );
                    XMLFields::writeProperties( element, PrefabInstanceParams{ node._name, AssetRef<PrefabAsset>{ node._prefabPath }, node._attachKey, ComponentStableKey::formatKey( node._localID ) } );
                    if ( node._overrideXML.empty() == false )
                    {
                        XMLDocument overrideDoc;
                        if ( overrideDoc.parse( node._overrideXML ) == false )
                        {
                            SW_LOG_ERROR_ID( "PrefabAsset.NestedPrefabInstanceOverrides", "Nested prefab instance '%#' has overrides that are not XML", node._name );
                            return false;
                        }
                        element.appendClone( overrideDoc.getRoot() );
                    }
                    if ( writeNodesToXML( element, listNode, static_cast<int32>( index ) ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 저장할 XML 본문입니다 — 형식 기본값과 같은 칸을 뺀 글이고, 빼고 읽은 값이 뺀 전과 같을 때만 그것을 씁니다.
             * @details 대조는 데이터를 지키는 자리다. 칸의 초기값이 다른 칸에 달려 있으면(접근자 칸) 뺀 글이 다르게 읽힐 수 있다 — 그때는 모든 칸을 쓰고 경고한다.
             */
            static string makeBodyWithoutDefaults( const PrefabAsset& asset, const string& fullBody )
            {
                if ( fullBody.empty() )
                    return fullBody;
                vector<string> listTrimmed{ fullBody };
                PrefabOverrides::omitDefaultValues( listTrimmed );
                PrefabAsset trimmedAsset;
                string      fullState;
                string      trimmedState;
                const bool  bBothStates = trimmedAsset.setNameAndState( asset.getName(), listTrimmed.front() ) && asset.tryMakeBaseState( fullState ) && trimmedAsset.tryMakeBaseState( trimmedState );
                if ( bBothStates && fullState == trimmedState )
                    return listTrimmed.front();
                SW_LOG_WARNING_ID( "PrefabAsset.DefaultOmitMismatch", "Prefab '%#' reads differently without its default values - all fields are written", asset.getName() );
                return fullBody;
            }

            /**
             * @brief 변형의 노드 목록을 물려받은 것과 자기 것으로 나눕니다. 물려받은 노드를 고친 것은 그 노드의 `<Part>` 가 됩니다.
             * @details 지우거나 옮긴 물려받은 노드는 파일로 적을 수 없어 오류다(유니티 Prefab Variant 도 물려받은 자식을 지우지 못한다). 자기 노드는 물려받은 노드 아래에 둘 수 없다 — 파일에서 노드는 자기 노드 안에만 중첩한다.
             */
            [[nodiscard]] static bool splitVariantNodes( const PrefabAsset& base, const vector<PrefabInstanceNode>& listNode, string_view prefabName, vector<PrefabInstanceNode>& outListOwnNode, vector<PrefabPartOverride>& inoutListPart )
            {
                const vector<PrefabInstanceNode>& listBaseNode = base.getNestedInstances();
                const size_t                      inherited    = listBaseNode.size();
                if ( listNode.size() < inherited )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.VariantRemovedInheritedNode", "Variant '%#' removed nested instances its base has - a variant cannot remove them", prefabName );
                    return false;
                }
                PrefabCache sources;
                for ( size_t index = 0; index < inherited; ++index )
                {
                    const PrefabInstanceNode& node     = listNode[index];
                    const PrefabInstanceNode& baseNode = listBaseNode[index];
                    const bool                bMoved   = node._prefabPath != baseNode._prefabPath || node._parentIndex != baseNode._parentIndex || node._attachKey != baseNode._attachKey;
                    if ( bMoved )
                    {
                        SW_LOG_ERROR_ID( "PrefabAsset.VariantMovedInheritedNode", "Variant '%#' moved or replaced nested instance '%#' its base has - a variant cannot", prefabName, baseNode._name );
                        return false;
                    }
                    if ( node._overrideXML == baseNode._overrideXML )
                        continue;
                    const shared_ptr<const PrefabAsset> pSource = sources.loadPrefab( node._prefabPath );
                    string                              sourceState;
                    string                              baseNodeState;
                    string                              nodeState;
                    expected<void>                      overrides{};
                    PrefabPartOverride                  part{ to_string( static_cast<uint64>( index ) ), {} };
                    vector<PrefabPartOverride>          listDeepPart;
                    const bool                          bMade = pSource != nullptr && pSource->tryMakeBaseState( sourceState ) &&
                                                                PrefabOverrides::tryMakeInstanceState( sourceState, baseNode._overrideXML, node._name, baseNodeState ) &&
                                                                PrefabOverrides::tryMakeInstanceState( sourceState, node._overrideXML, node._name, nodeState ) &&
                                                                ( overrides = PrefabOverrides::computeOverrides( nodeState, baseNodeState, part._overrideXML ) ).has_value() &&
                                                                PrefabOverrides::collectPartOverrides( node._overrideXML, listDeepPart );
                    if ( bMade == false )
                    {
                        SW_LOG_ERROR_ID( "PrefabAsset.VariantNodeDeltaFailed", "Variant '%#': the difference of nested instance '%#' could not be made (%#)", prefabName, node._name,
                                         overrides.has_value() ? string_view{} : overrides.error().detail() );
                        return false;
                    }
                    if ( part._overrideXML.empty() == false )
                        inoutListPart.push_back( std::move( part ) );
                    for ( PrefabPartOverride& deepPart : listDeepPart )
                    {
                        deepPart._partPath = PrefabPartOverride::joinPath( to_string( static_cast<uint64>( index ) ), deepPart._partPath );
                        inoutListPart.push_back( std::move( deepPart ) );
                    }
                }
                outListOwnNode.clear();
                for ( size_t index = inherited; index < listNode.size(); ++index )
                {
                    PrefabInstanceNode node = listNode[index];
                    if ( node.hasParentNode() && static_cast<size_t>( node._parentIndex ) < inherited )
                    {
                        SW_LOG_ERROR_ID( "PrefabAsset.VariantNodeUnderInherited", "Variant '%#': nested instance '%#' hangs under an inherited one - a variant adds nodes only at its root or under its own", prefabName, node._name );
                        return false;
                    }
                    if ( node.hasParentNode() )
                        node._parentIndex -= static_cast<int32>( inherited );
                    outListOwnNode.push_back( std::move( node ) );
                }
                return true;
            }

            /** @brief 노드로 담은 부품 오브젝트와 그 노드 인덱스입니다(`captureNestedParts`). */
            struct NestedPartEntry
            {
                const GameObject* _pObject;
                int32             _nodeIndex;
            };

            /**
             * @brief @p root 가 스폰한 부품(`PrefabInstanceRegistrySubsystem`)을 중첩 인스턴스 노드로 만듭니다 — 원본 프리팹과 다른 점이 오버라이드가 됩니다.
             * @details 부모 노드가 자식 노드보다 앞에 오도록 레지스트리의 기록 순서(스폰 순서)로 돈다. 사용자가 옮긴 부품 · 원본을 읽지 못한 부품은 싣지 않는다.
             */
            static void captureNestedParts( const GameObject& root, PrefabCache* pPrefabs, vector<PrefabInstanceNode>& outListNode )
            {
                outListNode.clear();
                const GameObjectManager* pManager = root.getManager();
                if ( pManager == nullptr )
                    return;
                const PrefabInstanceRegistrySubsystem& registry = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
                vector<uint64>                         listPartID;
                registry.collectNestedPartsOf( root.getObjectID(), listPartID );
                if ( listPartID.empty() )
                    return;
                if ( pPrefabs == nullptr )
                {
                    SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstancesBut", "'%#' has nested prefab instances but no prefab cache is given - they are not written to the prefab", root.getName().c_str() );
                    return;
                }

                vector<NestedPartEntry> listCaptured;
                for ( const uint64 partID : listPartID )
                {
                    const GameObject* pPart        = pManager->findGameObjectByID( partID );
                    const bool        bForeignPart = pPart == nullptr || pPart->isPendingDestroy() || registry.isAttachedNestedPart( pPart ) == false;
                    if ( bForeignPart )
                        continue; // 지운 부품 · 옮긴 부품은 이 프리팹의 것이 아니다
                    const PrefabNestedPart* pRecord = registry.findNestedPart( partID );

                    PrefabInstanceNode    node{};
                    const SceneComponent* pPartRoot = pPart->getPrimarySceneComponent();
                    const GameObject*     pParent   = pPartRoot != nullptr ? pPart->getParent() : &root;
                    if ( pParent != &root )
                    {
                        bool bParentCaptured = false;
                        for ( const NestedPartEntry& entry : listCaptured )
                        {
                            if ( entry._pObject != pParent )
                                continue;
                            node._parentIndex = entry._nodeIndex;
                            bParentCaptured   = true;
                        }
                        if ( bParentCaptured == false )
                        {
                            SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstanceHangs", "Nested prefab instance '%#' hangs under '%#', which is not part of '%#' - it is not written to the prefab", pPart->getName().c_str(),
                                               pParent != nullptr ? pParent->getName().c_str() : "?", root.getName().c_str() );
                            continue;
                        }
                    }
                    const SceneComponent* pAttachedTo               = pPartRoot != nullptr ? pPartRoot->getParent() : nullptr;
                    const bool            bAttachedToOtherComponent = pAttachedTo != nullptr && pParent != nullptr && pAttachedTo != pParent->getPrimarySceneComponent();
                    if ( bAttachedToOtherComponent )
                        node._attachKey = ComponentStableKey::makeKey( pAttachedTo );
                    node._name       = pPart->getName().c_str();
                    node._prefabPath = pRecord->_prefabPath;
                    // 노드의 고정 지역 id — 이 부품을 스폰한 노드의 id 키를 잇고, 노드 없이 들인 부품은 새 id 를 받는다.
                    const optional<uint64> spawnedID = ComponentStableKey::parseKey( pRecord->_partKey );
                    node._localID                    = spawnedID.has_value() ? *spawnedID : ComponentStableKey::makeRandomLocalID();

                    const shared_ptr<const PrefabAsset> pSource = pPrefabs->loadPrefab( node._prefabPath );
                    string                              baseState;
                    if ( pSource == nullptr || pSource->tryMakeBaseState( baseState ) == false )
                    {
                        SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabCouldNot", "Nested prefab '%#' of '%#' could not be read - instance '%#' is not written to the prefab", node._prefabPath, root.getName().c_str(),
                                           node._name );
                        continue;
                    }
                    const ObjectSaveParams saveParams = ObjectSaveParams::makePrefabAuthoring(); // 부모는 노드의 자리(부모 노드 · attach)가 적는다
                    // 부품 아래 부품(원본이 스폰하는 것)을 고친 것은 노드의 `<Part>` 로 싣는다 — 노드로 담지 않으므로 싣지 않으면 Apply 가 버린다.
                    vector<PrefabPartOverride> listDeepPart;
                    const expected<string>     partState = ObjectStateSerializer::save( pPart, SerializeFormat::XML, saveParams );
                    const expected<void>       overrides = partState.has_value() ? PrefabOverrides::computeOverrides( *partState, baseState, node._overrideXML ) : expected<void>{ unexpected( partState.error() ) };
                    const bool                 bOverridesMade =
                        overrides.has_value() && pPrefabs->collectPartOverrides( *pPart, *pSource, nullptr, listDeepPart ) && PrefabOverrides::appendPartOverrides( node._overrideXML, listDeepPart );
                    if ( bOverridesMade == false )
                    {
                        SW_LOG_WARNING_ID( "PrefabAsset.OverridesNestedPrefabInstance", "Overrides of nested prefab instance '%#' could not be computed (%#) - it is not written to the prefab", node._name,
                                           overrides.has_value() ? string_view{ "its nested part overrides could not be collected" } : overrides.error().message() );
                        continue;
                    }
                    listCaptured.push_back( NestedPartEntry{ pPart, static_cast<int32>( outListNode.size() ) } );
                    outListNode.push_back( std::move( node ) );
                }
            }

            /** @brief 경로 @p path 가 스폰 때 게임 스레드에서 동기로 읽히는 종류(프리팹 · 공유 에셋)인지입니다. 로더를 등록하지 않은 종류(메시 · 머티리얼 · 텍스처)는 비동기 요청이라 아니다. */
            static bool isReadBySpawn( string_view path )
            {
                if ( PathUtil::getExtension( path ).empty() )
                    return false; // 내장 id 는 파일이 아니다
                const AssetTypeRegistry::SuffixMatch match = AssetTypeRegistry::findSuffix( path );
                if ( match.isMatched() == false )
                    return true; // 접미사 대신 경로 규칙으로 가르는 데이터 파일이다
                return match._pType->_name == PrefabAsset::kAssetType._name || match._pType->_loader._pLoadInto != nullptr;
            }

            /** @brief @p object 의 컴포넌트 칸이 가리키는 에셋 가운데 스폰이 읽을 것(`isReadBySpawn`)을 @p inoutListPath 끝에 덧붙입니다. */
            static void appendSpawnAssetPaths( const GameObject& object, vector<string>& inoutListPath )
            {
                for ( Component* pComponent : object.getComponents() )
                {
                    if ( pComponent == nullptr )
                        continue;
                    ComponentAssetPathUtil::forEachAssetPath( *pComponent, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&inoutListPath]( const ComponentAssetPathUtil::Value& value )
                    {
                        const string_view path = value.getPath();
                        if ( isReadBySpawn( path ) )
                            inoutListPath.push_back( PathUtil::normalizeSeparators( path ) );
                    } ) );
                }
            }

            /** @brief 직렬화한 글 @p stateXML 의 값마다 가리키는 에셋 경로를 @p outListPath 에 담습니다(`guid:` 는 경로로 푼다). 에셋이 아닌 글도 섞이므로 부르는 쪽이 고릅니다. */
            static void collectReferencedValues( string_view stateXML, vector<string>& outListPath )
            {
                outListPath.clear();
                vector<string> listText;
                PrefabOverrides::collectValueTexts( stateXML, listText );
                for ( const string& text : listText )
                {
                    expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
                    if ( target.has_value() )
                        outListPath.push_back( std::move( target->_path ) );
                }
            }

            /**
             * @brief 상태 하나를 씬 밖 오브젝트에 @p readState 로 읽고 바이너리로 써 @p outTemplate 에 둡니다. 읽거나 쓰지 못하면 false 입니다.
             *        그 상태가 스폰 때 읽을 에셋은 @p inoutListAssetPath 끝에 덧붙입니다.
             * @details 쓰기 문맥은 `setFromGameObject` 와 같다(저작 목적, 바깥 부모를 적지 않음 — 컴포넌트 핸들은 파일 형태 `{0, 키 해시}`). 모르는 타입은
             *          `MissingComponent` 로 실리고 그 원문 · 맡은 참조 키도 PROPERTY 라 원형을 지나도 남는다. 다 쓰면 매니저를 비운다 — 다음 상태가
             *          같은 이름이면 번호(`X_2`)를 받아 원형에 그 이름이 실린다.
             */
            template <typename ReadStateFunc>
            [[nodiscard]] static bool bakeSpawnTemplate( GameObjectManager& scratch, const string& objectName, ReadStateFunc&& readState, vector<uint8>& outTemplate,
                                                         vector<string>& inoutListAssetPath )
            {
                outTemplate.clear();
                GameObject* pTemp = scratch.createGameObject( hashed_string( objectName.empty() ? kRoot : objectName.c_str() ) );
                const bool  bRead = pTemp != nullptr && readState( pTemp );
                if ( bRead )
                    appendSpawnAssetPaths( *pTemp, inoutListAssetPath );
                const bool bBaked = bRead && ObjectStateSerializer::save( pTemp, outTemplate, ObjectSaveParams::makePrefabAuthoring() );
                scratch.clear( makeKey() );
                return bBaked && outTemplate.empty() == false;
            }

            /** @brief 원형 @p spawnTemplate 를 @p pTarget 에 읽습니다. */
            [[nodiscard]] static bool loadSpawnTemplate( GameObject* pTarget, const vector<uint8>& spawnTemplate )
            {
                return pTarget != nullptr && ObjectStateSerializer::load( pTarget, spawnTemplate.data(), spawnTemplate.size(), ObjectLoadContext::makePrefabSpawn() ) != 0;
            }
        };

        /**
         * @brief 이 스레드가 변형을 읽으며 따라가는 부모 경로입니다(순환 · 깊이 검사, `PrefabAsset::resolveVariant`).
         * @details 재진입하는 호출 사슬(변형의 부모를 읽다 그 부모의 부모를 읽는다)의 기록이라 공유 상태가 아니라 사슬을 도는 스레드의 상태다.
         */
        thread_local PrefabPathStack::List t_variantStack;
    } // namespace

    SW_ASSET_TYPE( Prefab, PrefabAsset::kAssetType );

    string PrefabInstanceNode::makePartKey() const
    {
        return isResolved() ? _partPath : ComponentStableKey::formatKey( _localID );
    }

    PrefabAsset::PrefabAsset()
        : _name{}
        , _stateData{}
        , _basePath{}
        , _variantOverrideXML{}
        , _listNestedInstance{}
        , _listVariantPart{}
        , _listSpawnAssetPath{}
        , _sourceHash{ 0 }
        , _bValid{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    struct PrefabAsset::FileFormat
    {
        bool ( PrefabAsset::*_read )( const AssetID& );
        bool ( PrefabAsset::*_write )( const AbsolutePath& ) const;
        SerializeFormat _format;

        /** @brief @p format 의 줄입니다. 프리팹 파일 형식이 아니면 nullptr 입니다. */
        static const FileFormat* find( SerializeFormat format )
        {
            static constexpr FileFormat kArrFormat[] = {
                {    &PrefabAsset::readXMLAsset,    &PrefabAsset::writeXMLSource,    SerializeFormat::XML},
                {&PrefabAsset::readCookedBinary, &PrefabAsset::writeCookedBinary, SerializeFormat::Binary},
            };
            return VectorUtil::findBy<&FileFormat::_format>( kArrFormat, format );
        }
    };

    bool PrefabAsset::load( const AssetID& assetID, const SerializeFormat format )
    {
        _sourceHash                   = 0;
        const FileFormat* const pFile = FileFormat::find( format );
        if ( pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.JSONNotPrefabFormat", "%# is not a prefab file format (author .prefab.xml): %#", EnumNameCache::getEnumName( format ), assetID.view() );
            return false;
        }
        return ( this->*pFile->_read )( assetID );
    }

    bool PrefabAsset::readXMLAsset( const AssetID& assetID )
    {
        ScopedAssetLoad loadScope( "Prefab", assetID.view() );
        XMLDocument     doc;
        AssetReadOrigin origin;
        const bool      bRead = DataDocumentUtil::loadAsset( doc, assetID, &origin, AssetIO::usesSource() ? &_sourceHash : nullptr );
        return readXMLSource( doc, bRead, origin, loadScope );
    }

    optional<SerializeFormat> PrefabAsset::findFileFormat( string_view path )
    {
        const AssetSuffix* pSuffix = kAssetType.findSuffix( path );
        return pSuffix != nullptr ? optional<SerializeFormat>{ pSuffix->getFormat<SerializeFormat>() } : nullopt;
    }

    bool PrefabAsset::loadFromSourceFile( const AssetID& assetID )
    {
        return load( assetID, SerializeFormat::XML );
    }

    bool PrefabAsset::loadFromFile( const AbsolutePath& diskPath )
    {
        // 형식은 접미사 칸 하나로 정한다 — `saveToFile` · 쿠커와 같은 규칙.
        // 디스크 파일은 부르는 쪽이 이름(`loadFromFile`)으로 고른 것이다 — 에셋 id 읽기가 실패한 뒤 넘어오는 길이 아니다.
        const optional<SerializeFormat> format = findFileFormat( diskPath.str() );
        if ( format == SerializeFormat::XML )
        {
            ScopedAssetLoad loadScope( "Prefab", diskPath.str() );
            XMLDocument     doc;
            const bool      bRead = DataDocumentUtil::loadDataFileAs( doc, diskPath, AssetComposer::forDocument(), nullptr ); // 머리의 조건 · 층 단계는 에셋 읽기와 같은 길을 지난다. 부모(`_base`)는 `resolveVariant` 가 합친다
            return readXMLSource( doc, bRead, AssetReadOrigin::makeLooseFile( diskPath ), loadScope );
        }
        SW_LOG_ERROR_ID( "PrefabAsset.NotPrefabSourceFile", "Not a prefab source file (.prefab.xml): %#", diskPath.str() );
        return false;
    }

    bool PrefabAsset::readXMLSource( XMLDocument& doc, const bool bRead, const AssetReadOrigin& origin, ScopedAssetLoad& loadScope )
    {
        const string sourceName = origin.toString();
        _bValid                 = SW_FALSE;
        if ( bRead == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.PrefabNotLoaded", "Prefab not loaded - %#", doc.getLastError() );
            return false;
        }
        loadScope.beginPhase( AssetLoadPhase::Decode );

        XMLNode root = doc.getRoot( PrefabAssetInternal::kRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.MissingPrefabRoot", "Missing <Prefab> root: %#", sourceName );
            return false;
        }
        if ( AssetXMLFormat::upgradeToCurrentXMLVersion( PrefabAsset::kAssetType, root ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.FormatVersionMismatch", "formatVersion mismatch: %#", sourceName );
            return false;
        }

        // 루트 칸과 배치 노드의 판정은 문맥 하나에 적고 둘을 다 읽은 자리에서 낸다.
        ValidationContext          context( sourceName );
        vector<PrefabInstanceNode> listNode;
        auto [rootParams, bRootRead] = XMLFields::readProperties<PrefabRootParams>( root, context, nullptr, &PrefabAssetInternal::isRootChildName );
        const bool bRootOnce         = root.reportRepeatedChild( PrefabAssetInternal::kGameObject, context ) && root.reportRepeatedChild( PrefabOverrides::kRootName, context );
        const bool bNodesRead        = bRootRead && bRootOnce && PrefabAssetInternal::readNodesFromXML( root, constant::InvalidIndex::kInt32, listNode, context ) &&
                                       PrefabAssetInternal::isEveryNodeWellFormed( listNode, sourceName );
        (void)context.report();
        if ( bNodesRead == false )
            return false;
        if ( rootParams._name.empty() == false )
            _name = rootParams._name;
        if ( _name.empty() )
            _name = PathUtil::removeExtension( PathUtil::getFileNamePart( origin.getItemPath() ) );

        const XMLNode bodyNode = root.findChild( PrefabAssetInternal::kGameObject );
        const string  basePath = DataInheritance::resolveBaseText( rootParams._base );
        if ( basePath.empty() )
        {
            if ( bodyNode.isValid() == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.MissingGameObjectPrefab", "Missing <GameObject> in <Prefab>: %#", sourceName );
                return false;
            }
            _stateData          = bodyNode.toString();
            _listNestedInstance = std::move( listNode );
        }
        else
        {
            if ( bodyNode.isValid() )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.VariantHasBody", "Prefab variant has both %# and <GameObject> - it writes <%#> only: %#", AssetXMLFormat::kBaseAttribute, PrefabOverrides::kRootName, sourceName );
                return false;
            }
            const XMLNode overrides = root.findChild( PrefabOverrides::kRootName );
            if ( resolveVariant( basePath, overrides.isValid() ? overrides.toString() : string{}, std::move( listNode ), sourceName ) == false )
                return false;
        }

        _bValid = SW_TRUE;
        loadScope.setBytes( _stateData.size() );
        loadScope.setSucceeded();
        SW_LOG_INFO_ID( "PrefabAsset.Loaded", "Loaded '%#' from %#", _name, sourceName );
        return true;
    }

    bool PrefabAsset::resolveVariant( const string_view basePath, const string_view overrideXML, vector<PrefabInstanceNode> listOwnNode, const string_view sourceName )
    {
        PrefabPathStack::List& stack = t_variantStack;
        const string           baseID{ basePath };
        const hashed_string    baseKey = PrefabPathStack::makeKey( PrefabCache::makeCacheKey( baseID ) );
        if ( VectorUtil::contains( stack, baseKey ) )
        {
            DataInheritance::reportCycle( basePath, sourceName );
            return false;
        }
        // 깊이 상한은 엔진의 사본이다(로드 워커가 `EngineConfig` 를 직접 읽으면 설정 제자리 덮기와 겹친다). 없으면 대신 읽지 않고 진다.
        const optional<uint32> maxDepth = engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth();
        if ( maxDepth.has_value() == false )
        {
            DataInheritance::reportNoDepthLimit( sourceName );
            return false;
        }
        if ( stack.size() >= *maxDepth )
        {
            DataInheritance::reportTooDeep( basePath, sourceName, *maxDepth );
            return false;
        }
        const PrefabPathStack::ScopedPush scope{ stack, baseKey };

        // 부모는 캐시를 거치지 않고 바로 읽는다 — 자산이 합친 값을 들고 있으므로 부모를 들고 있을 일이 없고, 쿠킹 작업의 입력도 이 읽기로 남는다.
        PrefabAsset base;
        const bool  bLoaded = base.loadFromSourceFile( AssetID{ baseID } );
        if ( bLoaded == false )
        {
            DataInheritance::reportBaseNotFound( basePath, sourceName );
            return false;
        }
        const string& baseState = base.getStateData();

        vector<PrefabPartOverride> listOwnPart;
        if ( PrefabOverrides::validateOverrideTargets( baseState, overrideXML, sourceName ) == false || PrefabOverrides::collectPartOverrides( overrideXML, listOwnPart ) == false )
            return false;
        if ( PrefabOverrides::tryMakeInstanceState( baseState, overrideXML, _name, _stateData ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.VariantStateFailed", "Prefab variant '%#': its differences could not be applied to '%#'", sourceName, basePath );
            return false;
        }
        _basePath           = baseID;
        _variantOverrideXML = string{ overrideXML };
        _listVariantPart    = base.getVariantPartOverrides();
        _listVariantPart.insert( _listVariantPart.end(), listOwnPart.begin(), listOwnPart.end() );

        // 부모 노드가 앞이고 자기 노드의 부모 인덱스는 그만큼 밀린다 — 부품 경로(`<Part>` 의 `2/0`)가 부모와 같은 번호를 유지한다.
        _listNestedInstance            = base.getNestedInstances();
        const int32 inheritedNodeCount = static_cast<int32>( _listNestedInstance.size() );
        for ( PrefabInstanceNode& node : listOwnNode )
        {
            if ( node.hasParentNode() )
                node._parentIndex += inheritedNodeCount;
            _listNestedInstance.push_back( std::move( node ) );
        }
        return true;
    }

    bool PrefabAsset::tryMakeVariantFileProperties( string& outOverrideXML, vector<PrefabInstanceNode>& outListOwnNode ) const
    {
        outOverrideXML.clear();
        PrefabAsset base;
        const bool  bLoaded = base.loadFromSourceFile( AssetID{ _basePath } );
        if ( bLoaded == false )
        {
            DataInheritance::reportBaseNotFound( _basePath, _name );
            return false;
        }
        // 두 쪽 모두 같은 직렬화기로 쓴 글을 맞댄다 — 손으로 쓴 원문과 맞대면 같은 값도 글자가 달라 다른 칸으로 남는다.
        string               selfState;
        string               baseState;
        const bool           bBothStates = this->tryMakeBaseState( selfState ) && base.tryMakeBaseState( baseState );
        const expected<void> overrides   = bBothStates ? PrefabOverrides::computeOverrides( selfState, baseState, outOverrideXML ) : expected<void>{};
        if ( bBothStates == false || overrides.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.VariantDeltaFailed", "Prefab variant '%#': its differences from '%#' could not be made (%#)", _name, _basePath,
                             overrides.has_value() ? string_view{} : overrides.error().message() );
            return false;
        }
        vector<PrefabPartOverride> listPart;
        for ( const PrefabPartOverride& part : _listVariantPart )
        {
            // 부모에게서 물려받은 부품 덮어쓰기는 부모가 적는다.
            const bool bInherited = ContainerUtil::containsIf( base.getVariantPartOverrides(), [&part]( const PrefabPartOverride& basePart )
            { return basePart._partPath == part._partPath && basePart._overrideXML == part._overrideXML; } );
            if ( bInherited == false )
                listPart.push_back( part );
        }
        if ( PrefabAssetInternal::splitVariantNodes( base, _listNestedInstance, _name, outListOwnNode, listPart ) == false )
            return false;
        return PrefabOverrides::appendPartOverrides( outOverrideXML, listPart );
    }

    bool PrefabAsset::setNameAndState( const string_view name, const string_view stateXML )
    {
        _name      = string{ name };
        _stateData = string{ stateXML };
        _bValid    = _stateData.empty() ? SW_FALSE : SW_TRUE;
        discardSpawnTemplate();
        return _bValid == SW_TRUE;
    }

    bool PrefabAsset::readCookedBinary( const AssetID& assetID )
    {
        const string_view assetRelativePath = assetID.view();
        _bValid                             = SW_FALSE;
        // 쿠킹한 프리팹은 팩에 든다 — 디스크 경로로 열지 않고 `AssetIO` 로 읽는다(낱개 파일 허용 정책도 거기서 본다).
        const string  absPath{ assetRelativePath };
        vector<uint8> bytes;
        Archive       arch;
        if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) )
            arch = Archive( bytes.data(), bytes.size() );
        if ( arch.getSize() < PrefabAssetInternal::kMinArchiveBytes )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.BinaryReadFailedToo", "Binary read failed or too small: %#", absPath );
            return false;
        }

        if ( arch.readFormatHeader( kBinFormat, absPath ) == false )
            return false;

        // 노드 하나는 글 여섯의 길이와 부모 번호다 — 파일 크기만큼의 노드(한 개가 수백 바이트)를 잡지 않는다.
        constexpr uint32 kMinBytesPerNode = sizeof( uint32 ) * 6 + sizeof( int32 );
        uint32           nodeCount{ 0 };
        arch >> _name >> _stateData;
        nodeCount = arch.readCount( kMinBytesPerNode );
        if ( arch.isError() )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.BinaryPrefabStreamCorrupted", "Binary prefab stream corrupted in %#", absPath );
            return false;
        }
        vector<PrefabInstanceNode> listNode( nodeCount );
        for ( PrefabInstanceNode& node : listNode )
        {
            arch >> node._name >> node._prefabPath >> node._attachKey >> node._overrideXML >> node._resolvedStateXML >> node._partPath >> node._parentIndex >> node._localID;
        }
        if ( arch.isError() || _stateData.empty() )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.BinaryPrefabStreamCorrupted", "Binary prefab stream corrupted in %#", absPath );
            return false;
        }
        if ( PrefabAssetInternal::isEveryNodeWellFormed( listNode, absPath ) == false )
            return false;
        _listNestedInstance = std::move( listNode );
        _bValid             = SW_TRUE;
        SW_LOG_INFO_ID( "PrefabAsset.LoadedBinary", "Loaded '%#' from binary %#", _name, absPath );
        return true;
    }

    bool PrefabAsset::writeXMLSource( const AbsolutePath& absPath ) const
    {
        if ( hasResolvedNestedInstances() )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.PrefabHoldsCookedResolved", "Prefab '%#' holds cooked (resolved) nested instances and cannot be written as a source file - '%#' is left as it was", _name,
                             absPath.str() );
            return false;
        }

        // 루트 칸(판 · 부모 · 이름)은 저작 문서와 펼친 짝이 같다 — 두 루트에 같은 글을 적는다.
        const auto writeRootHeader = [this]( const XMLNode& node )
        {
            AssetXMLFormat::writeXMLVersion( node, PrefabAsset::kAssetType._formatVersion );
            if ( _basePath.empty() == false )
                node.setAttribute( AssetXMLFormat::kBaseAttribute, string_view( DataInheritance::makeBaseText( _basePath ) ) );
            XMLFields::writeProperties( node, PrefabRootParams{ _name } );
        };
        XMLDocument xmlDoc;
        XMLNode     root = xmlDoc.appendRoot( PrefabAssetInternal::kRoot );
        writeRootHeader( root );

        // 저장 입구에 넘기는 빼지 않은 짝(펼친 한 벌)이다. 루트 칸은 같고 본문 · 노드는 갈래가 채운다.
        XMLDocument   completeDoc;
        const XMLNode completeRoot = completeDoc.appendRoot( PrefabAssetInternal::kRoot );
        writeRootHeader( completeRoot );
        bool bCompleteNodes = true;

        // 변형은 부모와 다른 점만 쓴다. 다른 점을 만들지 못하면 쓰지 않는다 — 모든 칸을 적어 부모를 끊지 않는다.
        if ( _basePath.empty() == false )
        {
            string                     overrideXML;
            vector<PrefabInstanceNode> listOwnNode;
            XMLDocument                overrideDoc;
            const bool                 bProperties   = tryMakeVariantFileProperties( overrideXML, listOwnNode );
            const bool                 bHasOverrides = bProperties && overrideXML.empty() == false;
            if ( bHasOverrides && overrideDoc.parse( overrideXML ) )
                (void)root.appendClone( overrideDoc.getRoot() );
            if ( bProperties == false || PrefabAssetInternal::writeNodesToXML( root, listOwnNode, PrefabInstanceNode::kRootParent ) == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.PrefabVariantNotWritten", "Prefab variant '%#' could not be written - '%#' is left as it was", _name, absPath.str() );
                return false;
            }
            // 변형은 부모와 같은 칸을 뺐다 — 펼친 한 벌(루트 칸 · 펼친 본문 · 모든 노드)을 빼지 않은 짝으로 함께 넘긴다.
            XMLDocument fullBodyDoc;
            if ( _stateData.empty() == false && fullBodyDoc.parse( _stateData ) )
                (void)completeRoot.appendClone( fullBodyDoc.getRoot() );
            bCompleteNodes = PrefabAssetInternal::writeNodesToXML( completeRoot, _listNestedInstance, PrefabInstanceNode::kRootParent );
        }
        else
        {
            const string xmlBody = PrefabAssetInternal::makeBodyWithoutDefaults( *this, _stateData );
            if ( xmlBody.empty() == false )
            {
                XMLDocument bodyDoc;
                const bool  bBodyParsed = bodyDoc.parse( xmlBody );
                XMLNode     bodyRoot    = bBodyParsed ? bodyDoc.getRoot() : XMLNode{};
                if ( bodyRoot.isValid() == false )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.PrefabStateCannotWritten", "Prefab '%#' has a state that cannot be written as XML - '%#' is left as it was", _name, absPath.str() );
                    return false;
                }
                root.appendClone( bodyRoot );
            }
            if ( PrefabAssetInternal::writeNodesToXML( root, _listNestedInstance, PrefabInstanceNode::kRootParent ) == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.PrefabNestedInstancesCannot", "Prefab '%#' has nested instances that cannot be written - '%#' is left as it was", _name, absPath.str() );
                return false;
            }

            // 본문은 형식 기본값과 같은 칸을 뺐다 — 본문만 펼친 글로 바꾼 빼지 않은 짝을 함께 넘긴다(저장 입구가 조건이 정한 칸의 "기본값으로 되돌림" 을 읽는다).
            XMLDocument fullBodyDoc;
            const bool  bFullBody = xmlBody.empty() == false && fullBodyDoc.parse( _stateData );
            bool        bBodyDone = bFullBody == false;
            for ( const XMLNode child : root.children() )
            {
                const bool bBody = bBodyDone == false && string_view( child.getName() ) == string_view( fullBodyDoc.getRoot().getName() );
                (void)completeRoot.appendClone( bBody ? fullBodyDoc.getRoot() : child );
                bBodyDone = bBodyDone || bBody;
            }
        }

        // 상위 폴더는 저장 입구가 만든다. 실패는 로그로 남긴다(SceneDocument::saveToFile 과 같은 형태).
        const string text     = xmlDoc.saveToString();
        const bool   bWritten = bCompleteNodes && text.empty() == false && AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( text, completeDoc.saveToString() ) );
        if ( bWritten == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.FailedWritePrefabXML", "Failed to write prefab XML: %#", absPath.str() );
            return false;
        }
        if ( _basePath.empty() == false )
            SW_LOG_INFO_ID( "PrefabAsset.SavedVariant", "Saved variant '%#' of '%#' -> %#", _name, _basePath, absPath.str() );
        else
            SW_LOG_INFO_ID( "PrefabAsset.Saved", "Saved '%#' -> %#", _name, absPath.str() );
        return true;
    }

    bool PrefabAsset::saveToFile( const AbsolutePath& absPath ) const
    {
        // 형식은 경로가 정한다 — 쿠커(`PrefabCooker::cookAll`)와 로더(`loadPrefab`)가 읽는 규칙과 같다. 프리팹이 아닌 경로(씬 · 머티리얼)는 덮지 않는다.
        const optional<SerializeFormat> format = findFileFormat( absPath.str() );
        if ( format == SerializeFormat::XML )
            return save( absPath, *format );
        SW_LOG_ERROR_ID( "PrefabAsset.NotPrefabSourcePath", "'%#' is not a prefab source path (.prefab.xml) - nothing was written", absPath.str() );
        return false;
    }

    bool PrefabAsset::save( const AbsolutePath& absPath, const SerializeFormat format ) const
    {
        const FileFormat* const pFile = FileFormat::find( format );
        if ( pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.JSONNotPrefabWriteFormat", "%# is not a prefab file format (write .prefab.xml) - nothing was written: %#", EnumNameCache::getEnumName( format ), absPath.str() );
            return false;
        }
        return ( this->*pFile->_write )( absPath );
    }

    bool PrefabAsset::writeCookedBinary( const AbsolutePath& absPath ) const
    {
        Archive arch;
        arch.writeFormatHeader( kBinFormat );
        arch << _name;
        arch << _stateData;
        arch << static_cast<uint32>( _listNestedInstance.size() );
        for ( const PrefabInstanceNode& node : _listNestedInstance )
        {
            arch << node._name << node._prefabPath << node._attachKey << node._overrideXML << node._resolvedStateXML << node._partPath << node._parentIndex << node._localID;
        }

        if ( arch.saveToFile( absPath ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.FailedWritePrefabBinary", "Failed to write prefab binary: %#", absPath.str() );
            return false;
        }
        return true;
    }

    void PrefabAsset::setFromGameObject( const GameObject* pGameObject, PrefabCache* pNestedPrefabs )
    {
        _listNestedInstance.clear();
        _listVariantPart.clear(); // 살아 있는 부품에 이미 얹혀 있다 — 노드의 오버라이드로 다시 담긴다
        _variantOverrideXML.clear();
        discardSpawnTemplate();
        if ( pGameObject == nullptr )
        {
            _bValid = SW_FALSE;
            return;
        }
        // 프리팹 루트에는 부모가 없다 — 자식 인스턴스로 프리팹을 만들어도 원래 부모를 싣지 않는다. 실으면 그 프리팹을 스폰할 때마다
        // 그 이름의 오브젝트에 붙는다(언리얼 · 유니티의 프리팹 루트도 부모를 들지 않는다).
        _name                  = pGameObject->getName().c_str();
        expected<string> state = ObjectStateSerializer::save( pGameObject, SerializeFormat::XML, ObjectSaveParams::makePrefabAuthoring() );
        if ( state.has_value() == false )
            SW_LOG_ERROR_ID( "PrefabAsset.StateNotCaptured", "Prefab '%#' could not capture its object state: %#", _name, state.error() );
        _stateData = state.has_value() ? std::move( *state ) : string{};
        _bValid    = state.has_value() ? SW_TRUE : SW_FALSE;

        PrefabCache* pPrefabs = pNestedPrefabs;
        if ( pPrefabs == nullptr && engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            pPrefabs = &engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
        PrefabAssetInternal::captureNestedParts( *pGameObject, pPrefabs, _listNestedInstance );
    }

    bool PrefabAsset::tryMakeBaseState( string& outStateXML ) const
    {
        outStateXML.clear();
        if ( isValid() == false )
            return false;

        // 원형은 씬 밖에서 짓는다(언리얼 CDO 처럼 월드에 들지 않는다). 매니저마다 엔진 · 모듈의 팩토리가 등록되므로 게임 컴포넌트도 지어진다.
        // 비동기 씬 로드(워커)도 부른다 — 씬 밖 매니저(TransientTag)라 컴포넌트 훅을 부르지 않는다(감사 A-15).
        GameObjectManager scratch( GameObjectManager::TransientTag{} );
        const string&     prefabName = getName();
        GameObject*       pBase      = scratch.createGameObject( hashed_string( prefabName.empty() ? PrefabAssetInternal::kBaseName : prefabName.c_str() ) );
        if ( pBase == nullptr )
            return false;
        if ( StringUtil::trim( getStateData() ).empty() == false && applyStateTo( pBase ) == false )
            return false;

        expected<string> state = ObjectStateSerializer::save( pBase, SerializeFormat::XML, ObjectSaveParams::makePrefabAuthoring() );
        if ( state.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PrefabOverrides.BaseStateNotSaved", "Prefab base state could not be saved: %#", state.error() );
            outStateXML.clear();
            return false;
        }
        outStateXML = std::move( *state );
        return true;
    }

    bool PrefabAsset::applyStateTo( GameObject* pTarget, const ObjectIdentity* pIdentity ) const
    {
        if ( pTarget == nullptr || _stateData.empty() )
            return false;
        // 프리팹 본문에 남은 다른 오브젝트로의 부착은 읽지 않는다(위 `setFromGameObject`). 오브젝트 안의 부착은 그대로 잇는다.
        ObjectLoadContext context = ObjectLoadContext::makePrefabSpawn();
        context._pIdentity        = pIdentity;
        context._sourceName       = _name;
        return ObjectStateSerializer::load( pTarget, _stateData, SerializeFormat::XML, context );
    }

    bool PrefabAsset::applySpawnTemplateTo( GameObject* pTarget ) const
    {
        if ( _spawnTemplate.empty() )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.SpawnTemplateMissing", "Prefab '%#' has no spawn template - only prefabs loaded by PrefabCache can be spawned", _name );
            return false;
        }
        return PrefabAssetInternal::loadSpawnTemplate( pTarget, _spawnTemplate );
    }

    bool PrefabAsset::applyNestedSpawnTemplateTo( GameObject* pTarget, const size_t nodeIndex ) const
    {
        if ( nodeIndex >= _listNestedSpawnTemplate.size() || _listNestedSpawnTemplate[nodeIndex].empty() )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.NestedSpawnTemplateMissing", "Nested node %# of prefab '%#' has no spawn template - only flattened nodes of prefabs loaded or flattened by PrefabCache have one",
                             nodeIndex, _name );
            return false;
        }
        return PrefabAssetInternal::loadSpawnTemplate( pTarget, _listNestedSpawnTemplate[nodeIndex] );
    }

    bool PrefabAsset::createSpawnTemplate()
    {
        _spawnTemplate.clear();
        _listNestedSpawnTemplate.assign( _listNestedInstance.size(), {} );
        _listSpawnAssetPath.clear();
        for ( const PrefabInstanceNode& node : _listNestedInstance )
        {
            if ( node.isResolved() )
                continue;
            _listSpawnAssetPath.push_back( PathUtil::normalizeSeparators( node._prefabPath ) ); // 스폰이 원본을 스폰한다 — 원본이 쓰는 에셋은 그 프리팹이 적는다
            appendStateAssetPaths( node._overrideXML, _listSpawnAssetPath );                    // 덮어쓴 값은 원형에 합쳐지지 않아 글에서 찾는다
        }
        appendStateAssetPaths( _variantOverrideXML, _listSpawnAssetPath );
        VectorUtil::sortUnique( _listSpawnAssetPath );
        const bool bHasState = StringUtil::trim( _stateData ).empty() == false;
        if ( bHasState == false && hasResolvedNestedInstances() == false )
            return true;

        // 원형은 씬 밖에서 짓는다(`PrefabAsset::tryMakeBaseState` 와 같은 방법, 언리얼 CDO 처럼 월드에 들지 않는다). 매니저 하나를 상태마다 비워 쓴다.
        // 캐시는 워커에서도 로드한다 — 씬 밖 매니저(TransientTag)는 훅을 부르지 않아 공유 에셋을 만지지 않는다(감사 A-15). 스폰 때 산 오브젝트에서 훅이 돈다.
        GameObjectManager scratch( GameObjectManager::TransientTag{} );
        if ( bHasState && PrefabAssetInternal::bakeSpawnTemplate( scratch, _name, [&]( GameObject* pTemp )
        { return applyStateTo( pTemp ); }, _spawnTemplate, _listSpawnAssetPath ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.SpawnTemplateNotBuilt", "Prefab '%#' state could not be read into a spawn template - the prefab is not loaded", _name );
            return false;
        }
        for ( size_t index = 0; index < _listNestedInstance.size(); ++index )
        {
            const PrefabInstanceNode& node = _listNestedInstance[index];
            if ( node.isResolved() == false )
                continue;
            const auto readNodeState = [&]( GameObject* pTemp )
            {
                ObjectLoadContext context = ObjectLoadContext::makePrefabSpawn();
                context._sourceName       = _name;
                return ObjectStateSerializer::load( pTemp, node._resolvedStateXML, SerializeFormat::XML, context );
            };
            if ( PrefabAssetInternal::bakeSpawnTemplate( scratch, node._name, readNodeState, _listNestedSpawnTemplate[index], _listSpawnAssetPath ) == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.NestedSpawnTemplateNotBuilt", "Nested instance '%#' of prefab '%#' could not be read into a spawn template - the prefab is not loaded", node._name, _name );
                return false;
            }
        }
        VectorUtil::sortUnique( _listSpawnAssetPath );
        return true;
    }

    void PrefabAsset::appendStateAssetPaths( string_view stateXML, vector<string>& inoutListPath )
    {
        vector<string> listValue;
        PrefabAssetInternal::collectReferencedValues( stateXML, listValue );
        vector<string> listPath;
        for ( string& value : listValue )
        {
            // 데이터 동작(`object.spawn(prefab=…)`)은 부르는 글 안에 경로를 적는다.
            if ( value.find( '(' ) != string::npos )
                ComponentAssetPathUtil::appendActionListPaths( value, listPath );
            else if ( value.find( '/' ) != string::npos ) // 이름 · 수도 섞인다 — 에셋 경로는 도메인 폴더를 적는다
                listPath.push_back( std::move( value ) );
        }
        for ( const string& path : listPath )
        {
            if ( PrefabAssetInternal::isReadBySpawn( path ) )
                inoutListPath.push_back( PathUtil::normalizeSeparators( path ) );
        }
    }

    void PrefabAsset::collectReferencedPrefabPaths( vector<string>& outListPath ) const
    {
        outListPath.clear();
        vector<string> listFound;
        const auto     appendPrefabValues = [&listFound]( string_view stateXML )
        {
            vector<string> listPath;
            PrefabAssetInternal::collectReferencedValues( stateXML, listPath );
            for ( string& path : listPath )
            {
                if ( StringUtil::contains( path, ".prefab", TextCase::IgnoreCase ) )
                    listFound.push_back( std::move( path ) );
            }
        };
        // 중첩 인스턴스의 원본이 먼저다 — 스폰이 바로 읽는다. 펼친 노드는 원본을 읽지 않으므로 그 안에 적힌 경로만 본다.
        for ( const PrefabInstanceNode& node : _listNestedInstance )
        {
            if ( node.isResolved() )
            {
                appendPrefabValues( node._resolvedStateXML );
                continue;
            }
            listFound.push_back( node._prefabPath );
            appendPrefabValues( node._overrideXML );
        }
        appendPrefabValues( _variantOverrideXML ); // 물려받은 부품에 덮어쓴 값(`<Part>`)은 상태에 합쳐지지 않는다
        appendPrefabValues( _stateData );

        vector<string> listKey;
        for ( const string& path : listFound )
        {
            PrefabAssetInternal::appendUniquePath( path, outListPath, listKey );
        }
    }

    bool PrefabAsset::setNestedInstances( vector<PrefabInstanceNode> listNode )
    {
        if ( PrefabAssetInternal::isEveryNodeWellFormed( listNode, _name ) == false )
            return false;
        _listNestedInstance = std::move( listNode );
        discardSpawnTemplate();
        return true;
    }

    void PrefabAsset::discardSpawnTemplate()
    {
        _spawnTemplate.clear();
        _listNestedSpawnTemplate.clear();
        _listSpawnAssetPath.clear();
    }

    bool PrefabAsset::hasResolvedNestedInstances() const
    {
        return ContainerUtil::containsIf( _listNestedInstance, [&]( const PrefabInstanceNode& node )
        { return node.isResolved(); } );
    }

    bool PrefabAsset::hasSourceNestedInstances() const
    {
        return ContainerUtil::containsIf( _listNestedInstance, [&]( const PrefabInstanceNode& node )
        { return node.isResolved() == false; } );
    }

    shared_ptr<const PrefabAsset> AssetRefCache<PrefabAsset>::load( string_view path )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().loadPrefab( path );
    }

    PrefabHandle AssetRefCache<PrefabAsset>::request( string_view path )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().request( path );
    }
} // namespace sw
