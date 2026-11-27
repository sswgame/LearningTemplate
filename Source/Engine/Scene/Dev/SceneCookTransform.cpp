#include "pch.h"

#include "Engine/Scene/Dev/SceneCookTransform.h"

#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"

namespace sw
{
    namespace
    {
        struct SceneCookTransformInternal
        {
            static constexpr string_view kBin = ".bin";

            /** @brief 이름순이다 — 쿠커가 도는 차례가 모듈 로드 순서에 달리지 않게. */
            static SW_DEFINE_REGISTRATION_LIST( getEntries, const SceneCookTransform, "SceneCookTransform", RegistrationOrder::ByOrderThenName, true )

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
            static bool mayApply( const PrefabAsset& asset )
            {
                for ( size_t partIndex = 0; partIndex <= asset.getNestedInstances().size(); ++partIndex )
                {
                    const string_view state = getPartState( asset, partIndex );
                    for ( const SceneCookTransform* pEntry : SceneCookTransform::getTransforms() )
                    {
                        if ( state.empty() == false && state.find( pEntry->_componentTypeName ) != string_view::npos )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 부품 오브젝트를 상태 글로 다시 씁니다(스폰이 읽는 꼴). 바깥 부모는 적지 않는다(스폰이 노드의 붙는 자리로 붙인다). */
            static expected<string> savePart( const GameObject* pObject )
            {
                ObjectSaveOptions options{ SerializePurpose::Authoring };
                options._bOmitExternalParent = SW_TRUE;
                return ObjectStateSerializer::saveToXMLString( pObject, options );
            }
        };
    } // namespace

    string SceneCookTransform::makeOutputID( string_view cookedPath ) const
    {
        using Internal = SceneCookTransformInternal;
        if ( StringUtil::endsWith( cookedPath, Internal::kBin, true ) == false )
            return {};
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", cookedPath.substr( 0, cookedPath.size() - Internal::kBin.size() ), _outputSuffix );
        return string( builder.view() );
    }

    CookJobDesc SceneCookTransform::makeCookJobDesc( uint64 reflectionDigest ) const
    {
        CookJobDesc desc;
        desc._cookerName   = _name;
        desc._codeDigest   = CookCodeDigest::find( _name );
        desc._target       = "Any";
        desc._settingsHash = reflectionDigest;
        return desc;
    }

    void SceneCookTransform::collectSceneObjects( const Scene& scene, const SceneDocument& doc, vector<SceneCookObject>& outListObject )
    {
        outListObject.clear();
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        scene.collectObjectsByFileID( mapObjectByFileID );
        // 상태 글이 없는 엔티티(펼치기만 하는 자리)는 쿠킹이 굽지 않는다. 그 오브젝트는 실행 때 쿠킹된 프리팹 · 씬에서 다시 선다.
        for ( const SceneDocument::SceneObjectNode& entity : doc._listSceneObjectNode )
        {
            const auto objectIt = mapObjectByFileID.find( entity._fileID );
            if ( entity._embeddedXML.empty() || objectIt == mapObjectByFileID.end() || objectIt->second == nullptr )
                continue;
            outListObject.push_back( SceneCookObject{ objectIt->second, entity._fileID } );
        }
    }

    bool SceneCookTransform::collectPrefabObjects( Scene& scene, const PrefabAsset& asset, vector<SceneCookObject>& outListObject )
    {
        outListObject.clear();
        GameObjectManager* const pManager = scene.getObjectManager();
        GameObject* const        pRoot    = pManager != nullptr ? pManager->createGameObject() : nullptr;
        if ( pRoot == nullptr || asset.applyStateTo( pRoot ) == false )
        {
            SW_LOG_ERROR_ID( "SceneCookTransform.PrefabRootUnreadable", "Cook transform: the root of prefab '%#' could not be built", asset.getName() );
            return false;
        }
        // 실행 때 스폰과 같은 길이다. 노드는 부모 부품의 붙는 자리에 붙어 부품끼리의 자리(길이 덮는 지형 …)가 실행 때와 같다.
        PrefabCache nestedPrefabs;
        (void)nestedPrefabs.spawnNestedInstances( pRoot, asset, {}, nullptr, 0 );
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
            SW_LOG_ERROR_ID( "SceneCookTransform.PrefabPartsMissing", "Cook transform: prefab '%#' spawned %# of %# parts", asset.getName(), static_cast<uint64>( outListObject.size() ),
                             static_cast<uint64>( listNode.size() + 1 ) );
            return false;
        }
        return true;
    }

    bool SceneCookTransform::applyToObjects( const vector<SceneCookObject>& listObject, string_view cookedPath )
    {
        for ( const SceneCookTransform* pTransform : getTransforms() )
        {
            const string outputID = pTransform->makeOutputID( cookedPath );
            for ( const SceneCookObject& object : listObject )
            {
                if ( pTransform->_pTransform( *object._pObject, object._key, outputID ) == SceneCookTransformResult::Failed )
                    return false; // 까닭은 변환이 남겼다
            }
        }
        return true;
    }

    bool SceneCookTransform::applyToPrefab( PrefabAsset& inoutAsset, string_view cookedPrefabPath )
    {
        using Internal = SceneCookTransformInternal;
        if ( getTransforms().empty() || Internal::mayApply( inoutAsset ) == false )
            return true;
        Scene                   scene{ "SceneCookTransform.Prefab" };
        vector<SceneCookObject> listObject;
        if ( collectPrefabObjects( scene, inoutAsset, listObject ) == false )
            return false;
        // 고치기 전 상태를 적어 두고 고친 뒤와 견준다. 한 부품의 변환이 다른 부품을 고칠 수 있다(길이 덮는 지형).
        vector<string> listBefore( listObject.size() );
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            expected<string> state = Internal::savePart( listObject[index]._pObject );
            listBefore[index]      = state.has_value() ? std::move( *state ) : string{};
        }
        if ( applyToObjects( listObject, cookedPrefabPath ) == false )
            return false;

        vector<PrefabInstanceNode> listNode    = inoutAsset.getNestedInstances();
        bool                       bNodeChange = false;
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            expected<string> state = Internal::savePart( listObject[index]._pObject );
            if ( state.has_value() == false )
            {
                SW_LOG_ERROR_ID( "SceneCookTransform.PrefabPartNotSaved", "Cook transform: part %# of prefab '%#' could not be saved: %#", listObject[index]._key, inoutAsset.getName(),
                                 state.error().message() );
                return false;
            }
            if ( *state == listBefore[index] )
                continue;
            const uint64 partIndex = listObject[index]._key;
            if ( partIndex == 0 )
            {
                if ( inoutAsset.setNameAndState( inoutAsset.getName(), *state, PrefabStateFormat::XML ) == false )
                    return false;
                continue;
            }
            listNode[partIndex - 1]._resolvedStateXML = std::move( *state );
            bNodeChange                               = true;
        }
        return bNodeChange == false || inoutAsset.setNestedInstances( std::move( listNode ) );
    }

    SceneCookOutputResult SceneCookTransform::writePrefabOutput( const PrefabAsset& asset, const AbsolutePath& outputPath ) const
    {
        using Internal = SceneCookTransformInternal;
        if ( Internal::mayApply( asset ) == false )
            return SceneCookOutputResult::Skipped;
        Scene                   scene{ "SceneCookTransform.PrefabOutput" };
        vector<SceneCookObject> listObject;
        if ( collectPrefabObjects( scene, asset, listObject ) == false )
            return SceneCookOutputResult::Failed;
        return _pWrite( listObject, outputPath );
    }

    bool SceneCookTransform::registerTransform( const SceneCookTransform& transform )
    {
        if ( transform._name.empty() || transform._outputSuffix.empty() || transform._componentTypeName.empty() || transform._pTransform == nullptr || transform._pWrite == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCookTransform.EntryIncomplete", "SceneCookTransform: a transform needs a name, an output suffix, a component type and both functions ('%#')", transform._name );
            return false;
        }
        const RegistrationResult result = SceneCookTransformInternal::getEntries().addLogged( &transform, "Scene cook transform", transform._name );
        return result == RegistrationResult::Added || result == RegistrationResult::AlreadyPresent;
    }

    bool SceneCookTransform::unregisterTransform( const SceneCookTransform& transform )
    {
        return SceneCookTransformInternal::getEntries().remove( &transform );
    }

    const vector<const SceneCookTransform*>& SceneCookTransform::getTransforms()
    {
        return SceneCookTransformInternal::getEntries().getItems();
    }

    const SceneCookTransform* SceneCookTransform::findTransform( string_view name )
    {
        return SceneCookTransformInternal::getEntries().findByName( name );
    }
} // namespace sw
