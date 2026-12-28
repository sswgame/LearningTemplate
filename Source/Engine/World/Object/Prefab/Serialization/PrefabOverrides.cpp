#include "pch.h"

#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct PrefabOverridesInternal
        {
            using ComponentListWriteFunction = Delegate<void( XMLNode, const XMLNode& )>;

            static constexpr const utf8* kComponentList = GameObject::kComponentListKey;
            static constexpr const utf8* kComponentName = Component::kComponentNameKey;
            static constexpr const utf8* kObjectName    = GameObject::kNameKey;
            static constexpr const utf8* kObject        = "Object";
            static constexpr const utf8* kRemove        = "Remove";
            static constexpr const utf8* kOverride      = "Override";
            static constexpr const utf8* kAdd           = "Add";
            static constexpr const utf8* kKey           = "key";
            static constexpr const utf8* kAfter         = "after";
            static constexpr const utf8* kPart          = "Part";
            static constexpr const utf8* kPath          = "path";
            static constexpr const utf8* kBaseName      = "PrefabBase";

            static constexpr const utf8* kLocalID = Component::kLocalIDKey;

            /** @brief 컴포넌트 원소 하나와 그 키(지역 id 키 `#<16진>`, `ComponentStableKey`)입니다. */
            struct KeyedComponentNode
            {
                XMLNode _node;
                string  _key;
                bool    _bUsed{ false };

                /** @brief 덮어쓰기 글의 키 @p key 가 이 컴포넌트를 가리키면 true 입니다. */
                bool isKey( string_view key ) const { return key.empty() == false && _key == key; }
            };

            /** @brief 글 @p text 가 프리팹 경로로 보이면(`.prefab` 이 들었으면) @p inoutPaths 에 더합니다. */
            static void appendIfPrefabPath( const utf8* pText, vector<string>& inoutPaths )
            {
                if ( StringUtil::isNullOrEmpty( pText ) == false && StringUtil::contains( pText, ".prefab", TextCase::IgnoreCase ) )
                    inoutPaths.push_back( pText );
            }

            /** @brief 원소 @p node 와 그 아래의 모든 속성 값 · 원소 글에서 프리팹 경로를 모읍니다(`PrefabOverrides::collectPrefabPaths` 의 XML 쪽). */
            static void collectPrefabPathsFromXML( const XMLNode& node, vector<string>& inoutPaths )
            {
                if ( node.isValid() == false )
                    return;
                appendIfPrefabPath( node.getText(), inoutPaths );
                for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    appendIfPrefabPath( attribute.getValue(), inoutPaths );
                }
                for ( const XMLNode child : node.children() )
                {
                    collectPrefabPathsFromXML( child, inoutPaths );
                }
            }

            /** @brief JSON 값 @p value 와 그 아래의 모든 글에서 프리팹 경로를 모읍니다(`PrefabOverrides::collectPrefabPaths` 의 JSON 쪽). */
            static void collectPrefabPathsFromJSON( JSONValue value, vector<string>& inoutPaths )
            {
                if ( value.isValid() == false )
                    return;
                if ( value.isString() )
                {
                    const string text = value.asString();
                    appendIfPrefabPath( text.c_str(), inoutPaths );
                    return;
                }
                if ( value.isObject() )
                {
                    const vector<string> keys = value.getMemberNames();
                    for ( const string& key : keys )
                    {
                        collectPrefabPathsFromJSON( value.get( key ), inoutPaths );
                    }
                    return;
                }
                if ( value.isArray() )
                {
                    const size_t count = value.size();
                    for ( size_t index = 0; index < count; ++index )
                    {
                        collectPrefabPathsFromJSON( value.at( index ), inoutPaths );
                    }
                }
            }

            /** @brief 이름이 정확히 같은 첫 자식 원소입니다. 없으면 무효 노드입니다. */
            static XMLNode findChildElement( const XMLNode& parent, const utf8* pName )
            {
                if ( parent.isValid() == false )
                    return {};
                for ( const XMLNode child : parent.children() )
                {
                    if ( child.isElement() && child.isNamed( pName ) )
                        return child;
                }
                return {};
            }

            /** @brief 첫 자식 원소입니다(`<Override>` · `<Add>` 가 싼 컴포넌트 원소). */
            static XMLNode findFirstElement( const XMLNode& parent )
            {
                for ( const XMLNode child : parent.children() )
                {
                    if ( child.isElement() )
                        return child;
                }
                return {};
            }

            /**
             * @brief 컴포넌트 목록 원소의 컴포넌트마다 키를 붙여 모읍니다. 키는 `ComponentStableKey` 와 같은 규칙입니다 — 적힌 지역 id(`_localID`), 없으면
             *        이름(`_componentName`, 없거나 비었으면 원소 이름(타입))과 같은 이름 가운데 순번에서 정한 id(`ComponentStableKey::resolveLocalIDs`).
             */
            static void collectComponents( const XMLNode& nodes, vector<KeyedComponentNode>& outComponents )
            {
                outComponents.clear();
                if ( nodes.isValid() == false )
                    return;
                vector<ComponentLocalIDSlot> slots;
                for ( const XMLNode child : nodes.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    const utf8*  pLabel   = child.findAttribute( kComponentName );
                    const bool   bNoLabel = StringUtil::isNullOrEmpty( pLabel ) || StringUtil::equals( pLabel, "None" );
                    const string baseName = bNoLabel ? string{ child.getName() } : string{ pLabel };
                    uint64       storedID = 0;
                    const utf8*  pStored  = child.findAttribute( kLocalID );
                    if ( StringUtil::isNullOrEmpty( pStored ) == false && StringUtil::parseUint64( pStored, storedID ) == false )
                        storedID = 0; // 읽지 못한 id 는 적히지 않은 것과 같다 — 상태 읽기도 그 칸을 거절한다
                    slots.push_back( ComponentLocalIDSlot{ baseName, storedID, 0 } );
                    outComponents.push_back( KeyedComponentNode{ child, string{}, false } );
                }
                ComponentStableKey::resolveLocalIDs( slots );
                for ( size_t index = 0; index < slots.size(); ++index )
                {
                    outComponents[index]._key = ComponentStableKey::formatKey( slots[index]._resolved );
                }
            }

            /** @brief 키 · 원소 이름(타입)이 같은 컴포넌트입니다. 없으면 nullptr 입니다. */
            static KeyedComponentNode* findComponent( vector<KeyedComponentNode>& components, string_view key, const utf8* pTypeName )
            {
                return VectorUtil::findIf( components, [&]( KeyedComponentNode& component )
                { return component.isKey( key ) && component._node.isNamed( pTypeName ); } );
            }

            /** @brief `<Override>` · `<Remove>` 항목 @p entry 가 가리키는 컴포넌트가 @p components 에 있으면 true 입니다(`<Override>` 는 타입도 같아야 한다). */
            static bool hasTarget( vector<KeyedComponentNode>& components, const XMLNode& entry )
            {
                const string_view key = entry.getAttributeText( kKey );
                if ( entry.isNamed( kRemove ) )
                {
                    return VectorUtil::findIf( components, [key]( const KeyedComponentNode& component )
                    { return component.isKey( key ); } ) != nullptr;
                }
                const XMLNode partial = findFirstElement( entry );
                return partial.isValid() && findComponent( components, key, partial.getName() ) != nullptr;
            }

            /** @brief @p overrideXML 의 `<PrefabOverrides>` 루트를 @p outDoc 에 엽니다. 비었으면 새로 만들고, 읽지 못하면 무효 노드입니다. */
            static XMLNode openOverrideRoot( XMLDocument& outDoc, string_view overrideXML )
            {
                if ( StringUtil::trim( overrideXML ).empty() )
                    return outDoc.appendRoot( PrefabOverrides::kRootName );
                return outDoc.parse( overrideXML ) ? outDoc.getRoot( PrefabOverrides::kRootName ) : XMLNode{};
            }

            /** @brief 오브젝트 루트에서 덮어쓴 것으로 적지 않는 칸입니다 — 이름은 씬 오브젝트가, 판은 직렬화기가, 컴포넌트는 따로 비교한다. */
            static bool isRootOnlyField( const utf8* pName )
            {
                return XMLNode::isSameName( pName, sw::kSchemaVersionKey ) || XMLNode::isSameName( pName, kObjectName ) || XMLNode::isSameName( pName, kComponentList );
            }

            /**
             * @brief 형식 기본값의 저장 글입니다 — @p scratch 에 새로 만든 오브젝트(@p componentType 이 있으면 그 컴포넌트를 붙인 것)를 저장과 같은 직렬화기로 쓴 글입니다(언리얼 CDO 자리).
             * @details 빈 필수 칸 경고는 남기지 않는다(`_bSkipValidation` — 견본은 형식의 초기값이다). 만들지 못하는 타입이면 오류입니다.
             */
            static expected<string> makeDefaultText( GameObjectManager& scratch, const hashed_string& componentType )
            {
                GameObject* pObject = scratch.createGameObject( hashed_string( kBaseName ) );
                if ( pObject == nullptr )
                    return unexpected( Error{ ErrorType::Unsupported, "the default sample object could not be made" } );
                if ( componentType.empty() == false && scratch.addComponentByName( pObject, componentType, false ) == nullptr )
                    return unexpected( Error{ ErrorType::NotFound, "the component type could not be made", componentType.c_str() } );
                ObjectSaveParams params = ObjectSaveParams::makePrefabAuthoring();
                params._bSkipValidation = SW_TRUE;
                return ObjectStateSerializer::save( pObject, SerializeFormat::XML, params );
            }

            /** @brief 기본값과 같아도 저장이 남기는 칸(필수 칸)입니다. 타입을 모르면 비어 있습니다. */
            static vector<string> collectKeptPropertyNames( const hashed_string& typeName )
            {
                const TypeInfo* pTypeInfo = engine::getSubsystem<TypeRegistry>().findType( typeName );
                return pTypeInfo != nullptr ? DataInheritanceSchema::makeFromType( *pTypeInfo )._keptAttributes : vector<string>{};
            }

            /** @brief 인스턴스 원소에서 기준 원소와 다른 속성 · 자식 원소를 모읍니다. */
            static void collectDifferences( const XMLNode& instance, const XMLNode& base, bool bRoot, vector<XMLAttribute>& outAttributes,
                                            vector<XMLNode>& outChildren )
            {
                outAttributes.clear();
                outChildren.clear();
                for ( XMLAttribute attribute = instance.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    if ( bRoot && isRootOnlyField( attribute.getName() ) )
                        continue;
                    // 지역 id 는 컴포넌트의 정체(키)다 — 값의 다름이 아니다. 옛 프리팹(id 없음)과 굳힌 인스턴스(id 있음)는 같은 규칙으로 같은 id 다.
                    if ( bRoot == false && attribute.isNamed( kLocalID ) )
                        continue;
                    const utf8* pBaseValue = base.findAttribute( attribute.getName() );
                    if ( pBaseValue == nullptr || StringUtil::equals( pBaseValue, attribute.getValue() ) == false )
                        outAttributes.push_back( attribute );
                }
                for ( const XMLNode child : instance.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    if ( bRoot && isRootOnlyField( child.getName() ) )
                        continue;
                    const XMLNode baseChild = findChildElement( base, child.getName() );
                    if ( baseChild.isValid() == false || baseChild.toString() != child.toString() )
                        outChildren.push_back( child );
                }
            }

            /** @brief 모은 속성 · 자식만 든 원소 하나를 @p parent 아래에 씁니다. */
            static void appendPartial( XMLNode parent, const utf8* pName, const vector<XMLAttribute>& attributes, const vector<XMLNode>& childList )
            {
                XMLNode partial = parent.appendChild( pName );
                for ( const XMLAttribute& attribute : attributes )
                {
                    partial.setAttribute( attribute.getName(), attribute.getValue() );
                }
                for ( const XMLNode& child : childList )
                {
                    partial.appendClone( child );
                }
            }

            /** @brief 기준 원소의 속성을 덮어쓴 값(있으면)으로 쓰고, 기준에 없는 덮어쓴 속성을 더합니다. @p pName 이 있으면 `_name` 을 그것으로. */
            static void appendMergedAttributes( XMLNode out, const XMLNode& base, const XMLNode& partial, const utf8* pName )
            {
                for ( XMLAttribute attribute = base.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    const bool  bRenamed = pName != nullptr && attribute.isNamed( kObjectName );
                    const utf8* pValue   = partial.isValid() ? partial.findAttribute( attribute.getName() ) : nullptr;
                    if ( bRenamed )
                        pValue = pName;
                    out.setAttribute( attribute.getName(), pValue != nullptr ? pValue : attribute.getValue() );
                }
                if ( partial.isValid() == false )
                    return;
                for ( XMLAttribute attribute = partial.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    if ( base.findAttribute( attribute.getName() ) == nullptr && attribute.isNamed( kObjectName ) == false )
                        out.setAttribute( attribute.getName(), attribute.getValue() );
                }
            }

            /** @brief 기준 원소의 자식 원소마다 덮어쓴 것이 있으면 그것을, 없으면 기준의 것을 씁니다. 컴포넌트 목록은 @p writers 가 씁니다. */
            static void appendMergedChildren( XMLNode out, const XMLNode& base, const XMLNode& partial, const ComponentListWriteFunction* pListWriter )
            {
                bool bListWritten = false;
                for ( const XMLNode child : base.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    if ( pListWriter != nullptr && child.isNamed( kComponentList ) )
                    {
                        ( *pListWriter )( out, child );
                        bListWritten = true;
                        continue;
                    }
                    const XMLNode replaced = findChildElement( partial, child.getName() );
                    out.appendClone( replaced.isValid() ? replaced : child );
                }
                if ( partial.isValid() )
                {
                    for ( const XMLNode child : partial.children() )
                    {
                        if ( child.isElement() && findChildElement( base, child.getName() ).isValid() == false )
                            out.appendClone( child );
                    }
                }
                if ( pListWriter != nullptr && bListWritten == false )
                    ( *pListWriter )( out, XMLNode{} );
            }

            /** @brief `makeInstanceState` 가 컴포넌트 목록을 쓰는 단계입니다 — 지운 것을 빼고, 덮어쓴 것을 얹고, 더한 것을 `after` 자리에 넣습니다. */
            struct ComponentListWriter
            {
                XMLNode     _overrideRoot;
                string_view _instanceName; ///< 경고에 적을 씬 오브젝트 이름(비면 "?")

                void write( XMLNode outRoot, const XMLNode& baseList ) const
                {
                    vector<KeyedComponentNode> bases;
                    collectComponents( baseList, bases );
                    XMLNode outList = outRoot.appendChild( kComponentList );
                    reportLegacyKeys();

                    vector<string> removedKeys;
                    for ( const XMLNode entry : _overrideRoot.children( kRemove ) )
                    {
                        const utf8* pKey = entry.findAttribute( kKey );
                        if ( StringUtil::isNullOrEmpty( pKey ) == false )
                            removedKeys.push_back( pKey );
                    }

                    // 더한 컴포넌트는 앞에 있던 물려받은 컴포넌트(지운 것 포함) 뒤에 그 자리대로 넣는다 — 순서가 바뀌면 같은 타입의 `타입#n` 키가 바뀐다.
                    appendAddedAfter( outList, nullptr );
                    for ( KeyedComponentNode& component : bases )
                    {
                        const bool bRemoved = ContainerUtil::containsIf( removedKeys, [&component]( const string& removedKey )
                        { return component.isKey( removedKey ); } );
                        if ( bRemoved )
                            component._bUsed = true;
                        else
                            appendBaseComponent( outList, component );
                        appendAddedAfter( outList, &component );
                    }
                    warnUnusedEntries( bases, removedKeys );
                    appendAddedWithLostAnchor( outList, bases );
                }

                /** @brief 프리팹 컴포넌트 하나를 씁니다 — 덮어쓴 것이 있으면 얹어서. */
                void appendBaseComponent( XMLNode outList, KeyedComponentNode& component ) const
                {
                    const XMLNode partial = findOverride( component );
                    if ( partial.isValid() == false )
                    {
                        outList.appendClone( component._node );
                        return;
                    }
                    component._bUsed = true;
                    XMLNode merged   = outList.appendChild( component._node.getName() );
                    appendMergedAttributes( merged, component._node, partial, nullptr );
                    appendMergedChildren( merged, component._node, partial, nullptr );
                }

                /** @brief `after` 가 @p pAnchorKey 인 더한 컴포넌트를 문서 순서대로 씁니다. @p pAnchorKey 가 nullptr 이면 `after` 가 없는 것(맨 앞)입니다. */
                void appendAddedAfter( XMLNode outList, const KeyedComponentNode* pAnchor ) const
                {
                    for ( const XMLNode entry : _overrideRoot.children( kAdd ) )
                    {
                        const utf8* pAfter    = entry.findAttribute( kAfter );
                        const bool  bNoAnchor = StringUtil::isNullOrEmpty( pAfter );
                        const bool  bMatches  = pAnchor == nullptr ? bNoAnchor : ( bNoAnchor == false && pAnchor->isKey( pAfter ) );
                        if ( bMatches == false )
                            continue;
                        const XMLNode added = findFirstElement( entry );
                        if ( added.isValid() )
                            outList.appendClone( added );
                    }
                }

                /** @brief 앞의 물려받은 컴포넌트가 프리팹에서 사라진 더한 컴포넌트를 끝에 씁니다 — 버리지 않는다(다음 저장이 지금 자리로 다시 적는다). */
                void appendAddedWithLostAnchor( XMLNode outList, const vector<KeyedComponentNode>& bases ) const
                {
                    for ( const XMLNode entry : _overrideRoot.children( kAdd ) )
                    {
                        const utf8* pAfter = entry.findAttribute( kAfter );
                        if ( StringUtil::isNullOrEmpty( pAfter ) )
                            continue;
                        const bool    bFound = ContainerUtil::containsIf( bases, [pAfter]( const KeyedComponentNode& component )
                        { return component.isKey( pAfter ); } );
                        const XMLNode added  = findFirstElement( entry );
                        if ( bFound || added.isValid() == false )
                            continue;
                        SW_LOG_TRACE_ID( "PrefabOverrides.AddedComponentFollowsWhich", "Added component follows '%#', which the prefab no longer has - appended at the end", pAfter );
                        outList.appendClone( added );
                    }
                }

                /** @brief 이 컴포넌트를 가리키는 `<Override>` 의 컴포넌트 원소입니다. 원소 이름(타입)이 다르면 무효 노드입니다. */
                XMLNode findOverride( const KeyedComponentNode& component ) const
                {
                    for ( const XMLNode entry : _overrideRoot.children( kOverride ) )
                    {
                        const utf8*   pKey                    = entry.findAttribute( kKey );
                        const XMLNode partial                 = findFirstElement( entry );
                        const bool    bMatchingComponentEntry = pKey != nullptr && component.isKey( pKey ) && partial.isValid() && partial.isNamed( component._node.getName() );
                        if ( bMatchingComponentEntry )
                            return partial;
                    }
                    return {};
                }

                /**
                 * @brief 컴포넌트를 지역 id 키(`#<16진>`)가 아닌 글로 가리키는 항목마다 오류를 남깁니다.
                 * @details 옛 순번 키(`이름#n`)는 받지 않는다 — 저장소의 데이터는 모두 id 키로 옮겼고, 순번은 앞 형제를 지우면 다른 컴포넌트를 가리킨다.
                 */
                void reportLegacyKeys() const
                {
                    const auto reportEntries = [this]( const utf8* pElement, const utf8* pAttribute )
                    {
                        for ( const XMLNode entry : _overrideRoot.children( pElement ) )
                        {
                            const utf8* pKey = entry.findAttribute( pAttribute );
                            if ( StringUtil::isNullOrEmpty( pKey ) || ComponentStableKey::parseKey( pKey ).has_value() )
                                continue;
                            SW_LOG_ERROR_ID( "PrefabOverrides.LegacyComponentKey", "'%#': <%# %#=\"%#\"> is not a component id key (#<16 hex>) - old index keys (Name#n) are no longer read",
                                             _instanceName.empty() ? string_view( "?" ) : _instanceName, pElement, pAttribute, pKey );
                        }
                    };
                    reportEntries( kOverride, kKey );
                    reportEntries( kRemove, kKey );
                    reportEntries( kAdd, kAfter );
                }

                /** @brief 프리팹에서 사라진(또는 타입이 바뀐) 컴포넌트를 가리키는 항목을 알립니다 — 얹지 않는다(씬 저장은 남긴다, `appendUnusedEntries`). */
                void warnUnusedEntries( const vector<KeyedComponentNode>& bases, const vector<string>& removedKeys ) const
                {
                    for ( const XMLNode entry : _overrideRoot.children( kOverride ) )
                    {
                        const utf8* pKey     = entry.findAttribute( kKey );
                        const bool  bMatched = pKey != nullptr && ContainerUtil::containsIf( bases, [pKey]( const KeyedComponentNode& component )
                        { return component.isKey( pKey ) && component._bUsed; } );
                        if ( bMatched == false )
                        {
                            SW_LOG_WARNING_ID( "Prefab.OverrideComponentUnused", "'%#' 의 컴포넌트 '%#' 덮어쓰기를 얹지 않는다 - 프리팹에 그 컴포넌트가 없다(씬 저장은 남긴다)",
                                               _instanceName.empty() ? string_view( "?" ) : _instanceName, pKey != nullptr ? pKey : "" );
                        }
                    }
                    for ( const string& removedKey : removedKeys )
                    {
                        const bool bMatched = ContainerUtil::containsIf( bases, [&removedKey]( const KeyedComponentNode& component )
                        { return component.isKey( removedKey ); } );
                        if ( bMatched == false )
                            SW_LOG_TRACE_ID( "PrefabOverrides.RemovedPrefabComponentAlready", "Removed prefab component '%#' is already gone from the prefab", removedKey );
                    }
                }
            };
        };
    } // namespace

    string PrefabPartOverride::joinPath( string_view parentPath, string_view key )
    {
        string path{ parentPath };
        if ( path.empty() == false )
            path += "/";
        path += key;
        return path;
    }

    expected<void> PrefabOverrides::computeOverrides( string_view instanceStateXML, string_view baseStateXML, string& outOverrideXML )
    {
        outOverrideXML.clear();
        XMLDocument instanceDoc;
        XMLDocument baseDoc;
        if ( instanceDoc.parse( instanceStateXML ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the instance state is not XML", instanceDoc.getLastError() } );
        if ( baseDoc.parse( baseStateXML ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the prefab base state is not XML", baseDoc.getLastError() } );
        const XMLNode instanceRoot = instanceDoc.getRoot();
        const XMLNode baseRoot     = baseDoc.getRoot();
        if ( instanceRoot.isValid() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the instance state has no root element" } );
        if ( baseRoot.isValid() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the prefab base state has no root element" } );

        XMLDocument outDoc;
        XMLNode     outRoot = outDoc.appendRoot( kRootName );
        bool        bAny    = false;

        vector<XMLAttribute> attributes;
        vector<XMLNode>      childList;
        PrefabOverridesInternal::collectDifferences( instanceRoot, baseRoot, true, attributes, childList );
        if ( attributes.empty() == false || childList.empty() == false )
        {
            PrefabOverridesInternal::appendPartial( outRoot, PrefabOverridesInternal::kObject, attributes, childList );
            bAny = true;
        }

        vector<PrefabOverridesInternal::KeyedComponentNode> instances;
        vector<PrefabOverridesInternal::KeyedComponentNode> bases;
        PrefabOverridesInternal::collectComponents( PrefabOverridesInternal::findChildElement( instanceRoot, PrefabOverridesInternal::kComponentList ), instances );
        PrefabOverridesInternal::collectComponents( PrefabOverridesInternal::findChildElement( baseRoot, PrefabOverridesInternal::kComponentList ), bases );

        // 짝: 키와 타입(원소 이름)이 같은 것. 짝이 없는 프리팹 컴포넌트는 지운 것, 짝이 없는 인스턴스 컴포넌트는 더한 것이다.
        for ( PrefabOverridesInternal::KeyedComponentNode& instanceComponent : instances )
        {
            PrefabOverridesInternal::KeyedComponentNode* pBaseComponent =
                PrefabOverridesInternal::findComponent( bases, instanceComponent._key, instanceComponent._node.getName() );
            if ( pBaseComponent != nullptr )
            {
                pBaseComponent->_bUsed   = true;
                instanceComponent._bUsed = true;
            }
        }
        for ( const PrefabOverridesInternal::KeyedComponentNode& baseComponent : bases )
        {
            if ( baseComponent._bUsed )
                continue;
            outRoot.appendChild( PrefabOverridesInternal::kRemove ).setAttribute( PrefabOverridesInternal::kKey, baseComponent._key );
            bAny = true;
        }
        for ( const PrefabOverridesInternal::KeyedComponentNode& instanceComponent : instances )
        {
            if ( instanceComponent._bUsed == false )
                continue;
            PrefabOverridesInternal::KeyedComponentNode* pBaseComponent =
                PrefabOverridesInternal::findComponent( bases, instanceComponent._key, instanceComponent._node.getName() );
            PrefabOverridesInternal::collectDifferences( instanceComponent._node, pBaseComponent->_node, false, attributes, childList );
            if ( attributes.empty() && childList.empty() )
                continue;
            XMLNode entry = outRoot.appendChild( PrefabOverridesInternal::kOverride );
            entry.setAttribute( PrefabOverridesInternal::kKey, instanceComponent._key );
            PrefabOverridesInternal::appendPartial( entry, instanceComponent._node.getName(), attributes, childList );
            bAny = true;
        }
        // 더한 컴포넌트는 바로 앞의 물려받은 컴포넌트 키를 `after` 로 적는다(`makeInstanceState` 가 그 뒤에 넣는다). 앞에 물려받은 것이 없으면 적지 않는다(맨 앞).
        const string* pLastInheritedKey = nullptr;
        for ( const PrefabOverridesInternal::KeyedComponentNode& instanceComponent : instances )
        {
            if ( instanceComponent._bUsed )
            {
                pLastInheritedKey = &instanceComponent._key;
                continue;
            }
            XMLNode entry = outRoot.appendChild( PrefabOverridesInternal::kAdd );
            if ( pLastInheritedKey != nullptr )
                entry.setAttribute( PrefabOverridesInternal::kAfter, *pLastInheritedKey );
            entry.appendClone( instanceComponent._node );
            bAny = true;
        }

        if ( bAny )
            outOverrideXML = outRoot.toString();
        return {};
    }

    bool PrefabOverrides::appendUnusedEntries( string& inoutOverrideXML, string_view baseStateXML, string_view loadedOverrideXML )
    {
        if ( StringUtil::trim( loadedOverrideXML ).empty() )
            return true;
        XMLDocument loadedDoc;
        XMLDocument baseDoc;
        if ( loadedDoc.parse( loadedOverrideXML ) == false || baseDoc.parse( baseStateXML ) == false )
            return false;
        vector<PrefabOverridesInternal::KeyedComponentNode> bases;
        PrefabOverridesInternal::collectComponents( PrefabOverridesInternal::findChildElement( baseDoc.getRoot(), PrefabOverridesInternal::kComponentList ), bases );
        vector<XMLNode> unused;
        for ( const XMLNode entry : loadedDoc.getRoot( kRootName ).children() )
        {
            const bool bTargeted = entry.isNamed( PrefabOverridesInternal::kOverride ) || entry.isNamed( PrefabOverridesInternal::kRemove );
            if ( bTargeted && PrefabOverridesInternal::hasTarget( bases, entry ) == false )
                unused.push_back( entry );
        }
        if ( unused.empty() )
            return true;
        XMLDocument outDoc;
        XMLNode     outRoot = PrefabOverridesInternal::openOverrideRoot( outDoc, inoutOverrideXML );
        if ( outRoot.isValid() == false )
            return false;
        for ( const XMLNode& entry : unused )
        {
            outRoot.appendClone( entry );
        }
        inoutOverrideXML = outRoot.toString();
        return true;
    }

    bool PrefabOverrides::makeInstanceState( string_view baseStateXML, string_view overrideXML, string_view instanceName, string& outStateXML )
    {
        outStateXML.clear();
        XMLDocument baseDoc;
        if ( baseDoc.parse( baseStateXML ) == false )
            return false;
        const XMLNode baseRoot = baseDoc.getRoot();
        if ( baseRoot.isValid() == false )
            return false;

        XMLDocument overrideDoc;
        XMLNode     overrideRoot;
        if ( StringUtil::trim( overrideXML ).empty() == false )
        {
            if ( overrideDoc.parse( overrideXML ) == false )
                return false;
            overrideRoot = overrideDoc.getRoot( kRootName );
            if ( overrideRoot.isValid() == false )
            {
                SW_LOG_WARNING_ID( "PrefabOverrides.PrefabOverridesNoRoot", "Prefab overrides have no <%#> root - the instance is built from the prefab alone", kRootName );
                return false;
            }
        }

        const XMLNode                                             objectOverride = PrefabOverridesInternal::findChildElement( overrideRoot, PrefabOverridesInternal::kObject );
        const PrefabOverridesInternal::ComponentListWriter        writers{ overrideRoot, instanceName };
        const PrefabOverridesInternal::ComponentListWriteFunction writeList =
            SW_DELEGATE_METHOD( PrefabOverridesInternal::ComponentListWriteFunction, &PrefabOverridesInternal::ComponentListWriter::write, &writers );
        const string name( instanceName );

        XMLDocument outDoc;
        XMLNode     outRoot = outDoc.appendRoot( baseRoot.getName() );
        PrefabOverridesInternal::appendMergedAttributes( outRoot, baseRoot, objectOverride, name.empty() ? nullptr : name.c_str() );
        PrefabOverridesInternal::appendMergedChildren( outRoot, baseRoot, objectOverride, &writeList );
        outStateXML = outRoot.toString();
        return outStateXML.empty() == false;
    }

    bool PrefabOverrides::validateOverrideTargets( string_view baseStateXML, string_view overrideXML, string_view sourceName )
    {
        if ( StringUtil::trim( overrideXML ).empty() )
            return true;
        XMLDocument baseDoc;
        XMLDocument overrideDoc;
        const bool  bBothParsed = baseDoc.parse( baseStateXML ) && overrideDoc.parse( overrideXML );
        if ( bBothParsed == false || overrideDoc.getRoot( kRootName ).isValid() == false )
        {
            SW_LOG_ERROR_ID( "PrefabOverrides.VariantNotParsed", "'%#': its <%#> or its base state could not be parsed", sourceName, kRootName );
            return false;
        }
        vector<PrefabOverridesInternal::KeyedComponentNode> bases;
        PrefabOverridesInternal::collectComponents( PrefabOverridesInternal::findChildElement( baseDoc.getRoot(), PrefabOverridesInternal::kComponentList ), bases );
        const auto hasKey = [&bases]( const utf8* pKey )
        {
            return pKey != nullptr && ContainerUtil::containsIf( bases, [pKey]( const PrefabOverridesInternal::KeyedComponentNode& component )
            { return component.isKey( pKey ); } );
        };
        const XMLNode overrideRoot = overrideDoc.getRoot( kRootName );
        bool          bAllFound    = true;
        const auto    check        = [&]( const utf8* pElement, const utf8* pAttribute, Requirement requirement )
        {
            for ( const XMLNode entry : overrideRoot.children( pElement ) )
            {
                const utf8* pKey            = entry.findAttribute( pAttribute );
                const bool  bOptionalAbsent = requirement == Requirement::Optional && pKey == nullptr;
                if ( bOptionalAbsent || hasKey( pKey ) )
                    continue;
                SW_LOG_ERROR_ID( "PrefabOverrides.VariantTargetMissing", "'%#': <%# %#=\"%#\"> names a component its base does not have", sourceName, pElement, pAttribute, pKey != nullptr ? pKey : "" );
                bAllFound = false;
            }
        };
        check( PrefabOverridesInternal::kOverride, PrefabOverridesInternal::kKey, Requirement::Required );
        check( PrefabOverridesInternal::kRemove, PrefabOverridesInternal::kKey, Requirement::Required );
        check( PrefabOverridesInternal::kAdd, PrefabOverridesInternal::kAfter, Requirement::Optional );
        return bAllFound;
    }

    bool PrefabOverrides::writesField( string_view overrideXML, string_view componentKey, string_view fieldName )
    {
        XMLDocument doc;
        if ( StringUtil::trim( overrideXML ).empty() || doc.parse( overrideXML ) == false )
            return false;
        const XMLNode root = doc.getRoot( kRootName );
        const string  fieldText{ fieldName };
        const auto    hasField = [&fieldText]( const XMLNode& element )
        {
            return element.isValid() && ( element.hasAttribute( fieldText.c_str() ) || element.findChild( fieldText.c_str() ).isValid() );
        };
        if ( componentKey.empty() )
            return hasField( PrefabOverridesInternal::findChildElement( root, PrefabOverridesInternal::kObject ) );
        for ( const XMLNode entry : root.children( PrefabOverridesInternal::kOverride ) )
        {
            if ( entry.getAttributeText( PrefabOverridesInternal::kKey ) == componentKey && hasField( PrefabOverridesInternal::findFirstElement( entry ) ) )
                return true;
        }
        for ( const XMLNode entry : root.children( PrefabOverridesInternal::kAdd ) )
        {
            // 더한 컴포넌트는 자기 지역 id(`_localID`)가 키다.
            const XMLNode added    = PrefabOverridesInternal::findFirstElement( entry );
            uint64        storedID = 0;
            const bool    bKeyed   = added.isValid() && StringUtil::parseUint64( added.getAttributeText( PrefabOverridesInternal::kLocalID ), storedID ) && storedID != 0;
            const bool    bSameKey = bKeyed && ComponentStableKey::formatKey( storedID ) == componentKey;
            if ( bSameKey && hasField( added ) )
                return true;
        }
        return false;
    }

    bool PrefabOverrides::omitDefaultValues( string_view stateXML, string& outStateXML )
    {
        outStateXML.clear();
        XMLDocument stateDoc;
        if ( stateDoc.parse( stateXML ) == false )
            return false;
        const XMLNode stateRoot = stateDoc.getRoot();

        GameObjectManager      scratch;
        XMLDocument            defaultDoc;
        const expected<string> defaultState   = PrefabOverridesInternal::makeDefaultText( scratch, hashed_string{} );
        const bool             bDefaultParsed = defaultState.has_value() && defaultDoc.parse( *defaultState );
        if ( bDefaultParsed == false )
            return false;

        XMLDocument   outDoc;
        const XMLNode outRoot = outDoc.appendRoot( stateRoot.getName() );
        // 판 · 이름은 늘 쓴다(읽기가 찾는다). 컴포넌트 목록은 아래에서 원소마다 줄인다.
        for ( const utf8* pRootField : { sw::kSchemaVersionKey, PrefabOverridesInternal::kObjectName } )
        {
            const utf8* pValue = stateRoot.findAttribute( pRootField );
            if ( pValue != nullptr )
                outRoot.setAttribute( pRootField, pValue );
        }
        vector<XMLAttribute> attributes;
        vector<XMLNode>      childList;
        PrefabOverridesInternal::collectDifferences( stateRoot, defaultDoc.getRoot(), true, attributes, childList );
        for ( const XMLAttribute& attribute : attributes )
        {
            outRoot.setAttribute( attribute.getName(), attribute.getValue() );
        }
        for ( const XMLNode& child : childList )
        {
            (void)outRoot.appendClone( child );
        }

        const XMLNode                 outList = outRoot.appendChild( PrefabOverridesInternal::kComponentList );
        const XMLNode                 list    = PrefabOverridesInternal::findChildElement( stateRoot, PrefabOverridesInternal::kComponentList );
        unordered_map<string, string> defaultTextMap;
        for ( const XMLNode component : list.children() )
        {
            if ( component.isElement() == false )
                continue;
            const hashed_string typeName( component.getName() );
            // 같은 타입의 컴포넌트마다 견본 오브젝트를 새로 짓고 저장하지 않는다 — 타입마다 한 번 구한 글(만들지 못한 타입은 빈 글)을 되쓴다.
            auto holderIt = ContainerUtil::find( defaultTextMap, string_view{ component.getName() } );
            if ( holderIt == defaultTextMap.end() )
            {
                expected<string> holderText = PrefabOverridesInternal::makeDefaultText( scratch, typeName );
                holderIt                    = defaultTextMap.emplace( string{ component.getName() }, holderText.has_value() ? std::move( *holderText ) : string{} ).first;
            }
            XMLDocument   holderDoc;
            const XMLNode defaultElement = holderIt->second.empty() == false && holderDoc.parse( holderIt->second )
                                             ? PrefabOverridesInternal::findChildElement( PrefabOverridesInternal::findChildElement( holderDoc.getRoot(), PrefabOverridesInternal::kComponentList ), component.getName() )
                                             : XMLNode{};
            if ( defaultElement.isValid() == false )
            {
                (void)outList.appendClone( component ); // 만들지 못한 타입 — 기본값을 모른다
                continue;
            }
            PrefabOverridesInternal::collectDifferences( component, defaultElement, false, attributes, childList );
            const XMLNode element = outList.appendChild( component.getName() );
            // 지역 id 는 기본값과 견줄 칸이 아니라 컴포넌트의 정체다 — 덮어쓰기 비교(collectDifferences)는 빼지만 저장 글에는 늘 남긴다.
            // 빼면 다시 읽은 컴포넌트의 id 가 0 이라 부착 키(#16진)를 찾지 못해 기본값 빼기 대조가 늘 졌다(PrefabAsset.DefaultOmitMismatch).
            const utf8* pLocalID = component.findAttribute( PrefabOverridesInternal::kLocalID );
            if ( pLocalID != nullptr )
                element.setAttribute( PrefabOverridesInternal::kLocalID, pLocalID );
            for ( const string& required : PrefabOverridesInternal::collectKeptPropertyNames( typeName ) )
            {
                const utf8* pValue       = component.findAttribute( required.c_str() );
                const utf8* pDefault     = defaultElement.findAttribute( required.c_str() );
                const bool  bBothWritten = pValue != nullptr && pDefault != nullptr;
                if ( bBothWritten && StringUtil::equals( pValue, pDefault ) )
                    element.setAttribute( required.c_str(), pValue );
            }
            for ( const XMLAttribute& attribute : attributes )
            {
                element.setAttribute( attribute.getName(), attribute.getValue() );
            }
            for ( const XMLNode& child : childList )
            {
                (void)element.appendClone( child );
            }
        }
        outStateXML = outRoot.toString();
        return outStateXML.empty() == false;
    }

    bool PrefabOverrides::appendPartOverrides( string& inoutOverrideXML, const vector<PrefabPartOverride>& partOverrides )
    {
        if ( partOverrides.empty() )
            return true;
        XMLDocument outDoc;
        XMLNode     outRoot = PrefabOverridesInternal::openOverrideRoot( outDoc, inoutOverrideXML );
        if ( outRoot.isValid() == false )
            return false;

        for ( const PrefabPartOverride& part : partOverrides )
        {
            XMLDocument partDoc;
            if ( part._partPath.empty() || partDoc.parse( part._overrideXML ) == false )
                return false;
            const XMLNode partRoot = partDoc.getRoot( kRootName );
            if ( partRoot.isValid() == false )
                return false;
            XMLNode entry = outRoot.appendChild( PrefabOverridesInternal::kPart );
            entry.setAttribute( PrefabOverridesInternal::kPath, part._partPath );
            entry.appendClone( partRoot );
        }
        inoutOverrideXML = outRoot.toString();
        return true;
    }

    bool PrefabOverrides::collectPartOverrides( string_view overrideXML, vector<PrefabPartOverride>& outPartOverrides )
    {
        outPartOverrides.clear();
        if ( StringUtil::trim( overrideXML ).empty() )
            return true;
        XMLDocument doc;
        if ( doc.parse( overrideXML ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabOverrides.PrefabOverridesCouldNot", "Prefab overrides could not be parsed - nested part overrides are not read" );
            return false;
        }
        const XMLNode root = doc.getRoot( kRootName );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PrefabOverrides.PrefabOverridesNoRoot2", "Prefab overrides have no <%#> root - nested part overrides are not read", kRootName );
            return false;
        }
        for ( const XMLNode entry : root.children( PrefabOverridesInternal::kPart ) )
        {
            const utf8*   pPath = entry.findAttribute( PrefabOverridesInternal::kPath );
            const XMLNode body  = PrefabOverridesInternal::findChildElement( entry, kRootName );
            if ( StringUtil::isNullOrEmpty( pPath ) || body.isValid() == false )
            {
                SW_LOG_ERROR_ID( "PrefabOverrides.NestedPartOverrideNo", "A nested part override has no path or no <%#> body - nested part overrides are not read", kRootName );
                outPartOverrides.clear();
                return false;
            }
            outPartOverrides.push_back( PrefabPartOverride{ string{ pPath }, body.toString() } );
        }
        return true;
    }

    void PrefabOverrides::collectPrefabPaths( string_view stateText, SerializeFormat format, vector<string>& inoutPaths )
    {
        const string_view trimmed = StringUtil::trim( stateText );
        if ( trimmed.empty() )
            return;
        if ( format == SerializeFormat::JSON )
        {
            JSONDocument doc;
            if ( doc.parse( trimmed ) )
                PrefabOverridesInternal::collectPrefabPathsFromJSON( doc.getRoot(), inoutPaths );
            return;
        }
        XMLDocument doc;
        if ( doc.parse( trimmed ) )
            PrefabOverridesInternal::collectPrefabPathsFromXML( doc.getRoot(), inoutPaths );
    }
} // namespace sw
