#include "pch.h"

#include "Dev/Engine/World/Scene/SceneCookProcessor.h"

#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

namespace sw
{
    namespace
    {
        struct SceneCookProcessorInternal
        {
            static constexpr string_view kBin = ".bin";

            /** @brief 프리팹 부품 @p partIndex(0 루트, i + 1 노드 i)의 상태 글입니다. 저작본 노드(펼치지 않음)는 빈 글입니다. */
            static string_view getPartState( const PrefabAsset& asset, size_t partIndex )
            {
                if ( partIndex == 0 )
                    return asset.getStateData();
                const PrefabInstanceNode& node = asset.getNestedInstances()[partIndex - 1];
                return node.isResolved() ? string_view( node._resolvedStateXML ) : string_view{};
            }

            /**
             * @brief 펼친 프리팹 @p asset 의 어느 부품 상태 글에 올라온 변환의 대상 타입 이름이 있으면 true 입니다(짓지 않고 글만 본다).
             * @details 펼친 상태라 중첩 원본 · 덮어쓰기가 모두 얹힌 글이다. 프리팹을 통째로 지을지만 가르고, 대상 오브젝트는 지은 결과에서 고른다.
             */
            static bool containsTransformedType( const PrefabAsset& asset )
            {
                for ( size_t partIndex = 0; partIndex <= asset.getNestedInstances().size(); ++partIndex )
                {
                    const string_view state = getPartState( asset, partIndex );
                    if ( state.empty() )
                        continue;
                    for ( const SceneCookProcessor* pEntry : SceneCookProcessor::getTransforms() )
                    {
                        if ( state.find( pEntry->_componentTypeName ) != string_view::npos )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 부품 오브젝트를 상태 글로 다시 씁니다(스폰이 읽는 꼴). 바깥 부모는 적지 않는다(스폰이 노드의 붙는 자리로 붙인다). 못 쓰면 까닭을 남기고 빈 값입니다. */
            static optional<string> savePart( const SceneCookObject& object, const PrefabAsset& asset )
            {
                const ObjectSaveParams params = ObjectSaveParams::makePrefabAuthoring();
                expected<string>       state  = ObjectStateSerializer::save( object._pObject, SerializeFormat::XML, params );
                if ( state.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "SceneCookProcessor.PrefabPartNotSaved", "Cook transform: part %# of prefab '%#' could not be saved: %#", object._key, asset.getName(), state.error() );
                    return nullopt;
                }
                return std::move( *state );
            }

            /**
             * @brief 펼친 프리팹 @p asset 을 실행 때 스폰과 같은 길로 @p scene 에 통째로 짓고(루트 상태, 중첩 노드는 부모 부품의 붙는 자리에 스폰) 부품을 부품 번호 키로 모읍니다.
             * @details `collectGameObjects` 의 짝이다. 변환(`applyToObjects`)과 곁 출력(`_pWrite`)은 씬과 프리팹이 같은 함수를 쓰고 모으기만 다르다.
             *          부품끼리의 자리가 실행 때와 같아 한 부품의 변환이 다른 부품을 본다(길이 덮는 지형).
             * @return 루트를 짓지 못했거나 스폰한 부품 수가 노드 수와 다르면 오류를 남기고 false 입니다.
             */
            static bool collectPrefabObjects( Scene& scene, const PrefabAsset& asset, vector<SceneCookObject>& outListObject )
            {
                outListObject.clear();
                GameObjectManager* const pManager = scene.getObjectManager();
                GameObject* const        pRoot    = pManager != nullptr ? pManager->createGameObject( hashed_string( GameObject::kDefaultName ) ) : nullptr;
                if ( pRoot == nullptr || asset.applyStateTo( pRoot ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCookProcessor.PrefabRootUnreadable", "Cook transform: the root of prefab '%#' could not be built", asset.getName() );
                    return false;
                }
                // 실행 때 스폰과 같은 길이다. 노드는 부모 부품의 붙는 자리에 붙어 부품끼리의 자리(길이 덮는 지형 …)가 실행 때와 같다.
                PrefabCache nestedPrefabs;
                if ( nestedPrefabs.spawnNestedInstances( pRoot, asset, {}, nullptr, 0 ).validateComplete( asset.getName() ) == false )
                    return false;
                outListObject.push_back( SceneCookObject{ pRoot, 0 } );

                const vector<PrefabInstanceNode>& listNode = asset.getNestedInstances();
                unordered_map<string, uint64>     mapKeyByPart;
                for ( size_t nodeIndex = 0; nodeIndex < listNode.size(); ++nodeIndex )
                {
                    mapKeyByPart.emplace( listNode[nodeIndex].makePartKey(), static_cast<uint64>( nodeIndex + 1 ) );
                }
                const PrefabInstanceRegistrySubsystem& registry = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
                vector<uint64>                         listPartID;
                registry.collectNestedPartsOf( pRoot->getObjectID(), listPartID );
                for ( const uint64 partID : listPartID )
                {
                    const PrefabNestedPart* const pPart   = registry.findNestedPart( partID );
                    const auto                    keyIt   = pPart != nullptr ? mapKeyByPart.find( pPart->_partKey ) : mapKeyByPart.end();
                    GameObject* const             pObject = pManager->findGameObjectByID( partID );
                    if ( keyIt == mapKeyByPart.end() || pObject == nullptr )
                        continue;
                    outListObject.push_back( SceneCookObject{ pObject, keyIt->second } );
                }
                if ( outListObject.size() != listNode.size() + 1 )
                {
                    SW_LOG_ERROR_ID( "SceneCookProcessor.PrefabPartsMissing", "Cook transform: prefab '%#' spawned %# of %# parts", asset.getName(), static_cast<uint64>( outListObject.size() ),
                                     static_cast<uint64>( listNode.size() + 1 ) );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( SceneCookProcessor::getEntries, const SceneCookProcessor, "SceneCookProcessor", RegistrationOrder::ByOrderThenName )
    SW_DEFINE_REGISTRATION_LIST( RenderFeatureSource::getEntries, const RenderFeatureSource, "RenderFeatureSource", RegistrationOrder::ByOrderThenName )

    string SceneCookProcessor::makeOutputID( string_view cookedPath ) const
    {
        using Internal = SceneCookProcessorInternal;
        if ( StringUtil::endsWith( cookedPath, Internal::kBin, TextCase::IgnoreCase ) == false )
            return {};
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", cookedPath.substr( 0, cookedPath.size() - Internal::kBin.size() ), _outputSuffix );
        return builder.toString();
    }

    void SceneCookProcessor::collectGameObjects( Scene& scene, const SceneDocument& doc, vector<SceneCookObject>& outListObject )
    {
        outListObject.clear();
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        scene.collectObjectsByFileID( mapObjectByFileID );
        // 상태 글이 없는 씬 오브젝트(펼치기만 하는 자리)는 쿠킹이 굽지 않는다. 그 오브젝트는 실행 때 쿠킹된 프리팹 · 씬에서 다시 선다.
        for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._listGameObjectNode )
        {
            const auto objectIt      = mapObjectByFileID.find( gameObjectNode._fileID );
            const bool bLoadedObject = objectIt != mapObjectByFileID.end() && objectIt->second != nullptr;
            if ( gameObjectNode._embeddedXML.empty() || bLoadedObject == false )
                continue;
            outListObject.push_back( SceneCookObject{ objectIt->second, gameObjectNode._fileID } );
        }
    }

    bool SceneCookProcessor::applyToObjects( const vector<SceneCookObject>& listObject, string_view cookedPath )
    {
        for ( const SceneCookProcessor* pTransform : getTransforms() )
        {
            const string outputID = pTransform->makeOutputID( cookedPath );
            for ( const SceneCookObject& object : listObject )
            {
                if ( pTransform->_pTransform( *object._pObject, object._key, outputID ) == ChangeResult::Failed )
                    return false; // 까닭은 변환이 남겼다
            }
        }
        return true;
    }

    bool SceneCookProcessor::applyToPrefab( PrefabAsset& inoutAsset, string_view cookedPrefabPath )
    {
        using Internal = SceneCookProcessorInternal;
        if ( getTransforms().empty() || Internal::containsTransformedType( inoutAsset ) == false )
            return true;
        Scene                   scene{ "SceneCookProcessor.Prefab" };
        vector<SceneCookObject> listObject;
        if ( SceneCookProcessorInternal::collectPrefabObjects( scene, inoutAsset, listObject ) == false )
            return false;
        // 고치기 전 상태를 적어 두고 고친 뒤와 견준다. 한 부품의 변환이 다른 부품을 고칠 수 있다(길이 덮는 지형).
        vector<string> listBefore( listObject.size() );
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            optional<string> state = Internal::savePart( listObject[index], inoutAsset );
            if ( state.has_value() == false )
                return false;
            listBefore[index] = std::move( *state );
        }
        if ( applyToObjects( listObject, cookedPrefabPath ) == false )
            return false;

        vector<PrefabInstanceNode> listNode    = inoutAsset.getNestedInstances();
        bool                       bNodeChange = false;
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            optional<string> state = Internal::savePart( listObject[index], inoutAsset );
            if ( state.has_value() == false )
                return false;
            if ( *state == listBefore[index] )
                continue;
            const uint64 partIndex = listObject[index]._key;
            if ( partIndex == 0 )
            {
                if ( inoutAsset.setNameAndState( inoutAsset.getName(), *state, SerializeFormat::XML ) == false )
                    return false;
                continue;
            }
            listNode[partIndex - 1]._resolvedStateXML = std::move( *state );
            bNodeChange                               = true;
        }
        return bNodeChange == false || inoutAsset.setNestedInstances( std::move( listNode ) );
    }

    CookOutputResult SceneCookProcessor::writePrefabOutput( const PrefabAsset& asset, const AbsolutePath& outputPath ) const
    {
        using Internal = SceneCookProcessorInternal;
        if ( Internal::containsTransformedType( asset ) == false )
            return CookOutputResult::Skipped;
        Scene                   scene{ "SceneCookProcessor.PrefabOutput" };
        vector<SceneCookObject> listObject;
        if ( SceneCookProcessorInternal::collectPrefabObjects( scene, asset, listObject ) == false )
            return CookOutputResult::Failed;
        return _pWrite( listObject, outputPath );
    }
} // namespace sw
