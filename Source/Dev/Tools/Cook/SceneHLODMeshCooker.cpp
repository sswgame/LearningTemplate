#include "pch.h"

#include "Dev/Tools/Cook/SceneHLODMeshCooker.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kSceneHLODMeshField{};
        template <>
        constexpr PrivateField<&InstancedMeshComponent::_listPart> kSceneHLODMeshField<struct InstancedMeshParts>{};

        struct SceneHLODMeshCookerInternal
        {
            static constexpr string_view kMeshSuffix = ".hlod.mesh";

            /** @brief 조각의 HLOD 대리 파일 id 들입니다. */
            static unordered_set<uint64> collectProxyFileIDs( const SceneDocument& doc )
            {
                unordered_set<uint64> uniqueProxyID;
                for ( const SceneDocument::StreamingCell& cell : doc._listStreamingCell )
                {
                    if ( cell._hlodFileID != 0 )
                        uniqueProxyID.insert( cell._hlodFileID );
                }
                return uniqueProxyID;
            }

            /** @brief 합친 대리 컴포넌트 하나의 부품을 합쳐 구간 하나로 더합니다. */
            [[nodiscard]] static bool appendSection( const InstancedMeshComponent& component, const hashed_string& sectionName, string_view scenePath, MeshAssetData& inoutData )
            {
                const uint32 firstIndex = static_cast<uint32>( inoutData._listIndex.size() );
                for ( const HLODMeshPart& part : kSceneHLODMeshField<InstancedMeshParts>.read( component ) )
                {
                    const string&          meshID = part._meshID.path();
                    const shared_ptr<Mesh> mesh   = MeshCache::loadAssetOrPrimitive( meshID, MeshCPUAccess::Keep );
                    if ( mesh == nullptr || InstancedMeshComponent::appendPart( part, *mesh, inoutData._listVertex, inoutData._listIndex ) == false )
                    {
                        SW_LOG_ERROR_ID( "SceneHLODMeshCooker.PartNotMerged", "Scene HLOD mesh cook: '%#' - part '%#' (section '%#') could not be merged", scenePath, meshID, part._sectionName.c_str() );
                        return false;
                    }
                }
                MeshSection section;
                section._name       = sectionName;
                section._firstIndex = firstIndex;
                section._indexCount = static_cast<uint32>( inoutData._listIndex.size() ) - firstIndex;
                inoutData._listSection.push_back( section );
                return true;
            }

            /** @brief 대리 @p proxyFileID 의 컴포넌트 @p localID 가 그리는 구간 이름입니다(파일 안에서 하나뿐이다). */
            static hashed_string makeSectionName( uint64 proxyFileID, uint64 localID )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.appendFormat( "HLOD_%#_%#", proxyFileID, localID );
                return hashed_string( builder.view() );
            }
        };
    } // namespace

    string SceneHLODMeshCooker::makeMeshPath( string_view cookedScenePath )
    {
        return SceneDocument::kAssetType.makeCompanionPath( cookedScenePath, { AssetSuffixRole::Cooked }, SceneHLODMeshCookerInternal::kMeshSuffix );
    }

    optional<uint32> SceneHLODMeshCooker::replaceMergedProxies( SceneDocument& inoutDoc, string_view meshID )
    {
        using Internal                             = SceneHLODMeshCookerInternal;
        const unordered_set<uint64>  uniqueProxyID = Internal::collectProxyFileIDs( inoutDoc );
        uint32                       replacedCount = 0;
        vector<pair<size_t, string>> listState;
        for ( size_t nodeIndex = 0; nodeIndex < inoutDoc._listGameObjectNode.size(); ++nodeIndex )
        {
            const SceneDocument::GameObjectNode& node = inoutDoc._listGameObjectNode[nodeIndex];
            if ( uniqueProxyID.count( node._fileID ) == 0 || node._embeddedXML.find( SceneMeshKeys::kPartList ) == string::npos ) // 부품은 합친 대리만 가진다(`InstancedMeshComponent::isMerged`)
                continue;
            XMLDocument state;
            if ( state.parse( node._embeddedXML ) == false )
            {
                SW_LOG_ERROR_ID( "SceneHLODMeshCooker.ProxyUnreadable", "Scene HLOD mesh cook: the state of proxy '%#' could not be read back", node._name );
                return nullopt;
            }
            const XMLNode listComponent = state.getRoot().findChild( GameObject::kComponentListKey );
            for ( const XMLNode component : listComponent.children( SceneMeshTypeNames::kInstancedMesh ) )
            {
                const XMLNode listPart = component.findChild( SceneMeshKeys::kPartList );
                if ( listPart.isValid() == false )
                    continue; // 인스턴스로 둔 묶음이다
                ValidationContext context( node._name );
                optional<uint32>  localID;
                if ( component.readAttribute( Component::kLocalIDKey, Requirement::Required, localID, context ) == false )
                {
                    (void)context.report();
                    return nullopt;
                }
                component.setAttribute( SceneMeshKeys::kMeshID, meshID );
                component.setAttribute( SceneMeshKeys::kSectionName, SceneHLODMeshCookerInternal::makeSectionName( node._fileID, *localID ).view() );
                (void)component.removeChild( listPart );
                ++replacedCount;
            }
            listState.push_back( { nodeIndex, state.getRoot().toString() } );
        }
        for ( pair<size_t, string>& replaced : listState )
        {
            inoutDoc._listGameObjectNode[replaced.first]._embeddedXML = std::move( replaced.second );
        }
        return replacedCount;
    }

    bool SceneHLODMeshCooker::buildMesh( const SceneEngineSubsystems& services, const SceneDocument& doc, string_view scenePath, MeshAssetData& outData )
    {
        using Internal                            = SceneHLODMeshCookerInternal;
        outData                                   = MeshAssetData{};
        const unordered_set<uint64> uniqueProxyID = Internal::collectProxyFileIDs( doc );
        // 대리만 짓는다. 원점의 씬 컴포넌트와 그 아래 컴포넌트뿐이라 다른 씬 오브젝트가 필요 없다. 합친 대리 컴포넌트는 지은 오브젝트에서 부품을 가진 인스턴스 메시로 고른다(글은 보지 않는다).
        SceneDocument proxyDoc{};
        proxyDoc._name = doc._name;
        for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
        {
            if ( uniqueProxyID.count( node._fileID ) != 0 )
                proxyDoc._listGameObjectNode.push_back( node );
        }
        if ( proxyDoc._listGameObjectNode.empty() )
            return true;
        Scene scene{ "SceneHLODMeshCooker", services };
        if ( scene.instantiateAllDataLayers( proxyDoc ) == false )
        {
            SW_LOG_ERROR_ID( "SceneHLODMeshCooker.ProxiesNotBuilt", "Scene HLOD mesh cook: the HLOD proxies of '%#' could not be built", scenePath );
            return false;
        }
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        scene.collectObjectsByFileID( mapObjectByFileID );
        for ( const SceneDocument::GameObjectNode& node : proxyDoc._listGameObjectNode )
        {
            const auto objectIt = mapObjectByFileID.find( node._fileID );
            if ( objectIt == mapObjectByFileID.end() )
            {
                SW_LOG_ERROR_ID( "SceneHLODMeshCooker.ProxyMissing", "Scene HLOD mesh cook: proxy '%#' of '%#' was not built", node._name, scenePath );
                return false;
            }
            for ( const Component* pComponent : objectIt->second->getComponents() )
            {
                const InstancedMeshComponent* pMerged = TypeCastUtil::castTo<InstancedMeshComponent>( pComponent );
                if ( pMerged == nullptr || pMerged->isMerged() == false )
                    continue;
                const hashed_string sectionName = SceneHLODMeshCookerInternal::makeSectionName( node._fileID, pComponent->getStoredLocalID() );
                if ( Internal::appendSection( *pMerged, sectionName, scenePath, outData ) == false )
                    return false;
            }
        }
        return true;
    }
} // namespace sw
