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

            /** @brief 부품 상태 글에 변환 @p pTransform(nullptr 면 아무 변환)의 대상 타입 이름이 있으면 true 입니다(짓지 않고 글만 본다). */
            static bool mayApply( string_view state, const SceneCookTransform* pTransform )
            {
                if ( state.empty() )
                    return false;
                if ( pTransform != nullptr )
                    return state.find( pTransform->_componentTypeName ) != string_view::npos;
                for ( const SceneCookTransform* pEntry : SceneCookTransform::getTransforms() )
                {
                    if ( state.find( pEntry->_componentTypeName ) != string_view::npos )
                        return true;
                }
                return false;
            }

            /**
             * @brief 프리팹 부품 @p partIndex 를 @p manager 의 새 오브젝트로 짓습니다. 스폰과 같은 읽기 문맥이다(부모는 스폰 자리가 정한다).
             * @details 씬 밖 매니저가 아니라 훅을 부르는 매니저에 짓는다 — 스플라인 곡선처럼 읽은 뒤(`onPostLoad`) 채우는 값이 있어야 곁 출력이 같은 기하를 짓는다.
             */
            static GameObject* buildPart( GameObjectManager& manager, const PrefabAsset& asset, size_t partIndex )
            {
                GameObject* const pObject = manager.createGameObject();
                if ( pObject == nullptr )
                    return nullptr;
                if ( partIndex == 0 )
                    return asset.applyStateTo( pObject ) ? pObject : nullptr;
                ObjectLoadContext context{ SerializePurpose::Authoring };
                context._bExternalParentAllowed = false;
                return ObjectStateSerializer::loadFromXMLString( pObject, getPartState( asset, partIndex ), context ) ? pObject : nullptr;
            }

            /** @brief 부품 오브젝트를 상태 글로 다시 씁니다(스폰이 읽는 꼴). 바깥 부모는 적지 않는다. */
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
        if ( getTransforms().empty() )
            return true;
        GameObjectManager          scratch;
        vector<PrefabInstanceNode> listNode    = inoutAsset.getNestedInstances();
        bool                       bNodeChange = false;
        for ( size_t partIndex = 0; partIndex <= listNode.size(); ++partIndex )
        {
            if ( Internal::mayApply( Internal::getPartState( inoutAsset, partIndex ), nullptr ) == false )
                continue;
            GameObject* const pPart = Internal::buildPart( scratch, inoutAsset, partIndex );
            if ( pPart == nullptr )
            {
                SW_LOG_ERROR_ID( "SceneCookTransform.PrefabPartUnreadable", "Cook transform: part %# of prefab '%#' could not be read", static_cast<uint64>( partIndex ), inoutAsset.getName() );
                return false;
            }
            bool bChanged = false;
            for ( const SceneCookTransform* pTransform : getTransforms() )
            {
                const SceneCookTransformResult result = pTransform->_pTransform( *pPart, partIndex, pTransform->makeOutputID( cookedPrefabPath ) );
                if ( result == SceneCookTransformResult::Failed )
                    return false; // 까닭은 변환이 남겼다
                bChanged = bChanged || result == SceneCookTransformResult::Changed;
            }
            if ( bChanged == false )
                continue;
            expected<string> state = Internal::savePart( pPart );
            if ( state.has_value() == false )
            {
                SW_LOG_ERROR_ID( "SceneCookTransform.PrefabPartNotSaved", "Cook transform: part %# of prefab '%#' could not be saved: %#", static_cast<uint64>( partIndex ), inoutAsset.getName(),
                                 state.error().message() );
                return false;
            }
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
        GameObjectManager       scratch;
        vector<SceneCookObject> listObject;
        for ( size_t partIndex = 0; partIndex <= asset.getNestedInstances().size(); ++partIndex )
        {
            if ( Internal::mayApply( Internal::getPartState( asset, partIndex ), this ) == false )
                continue;
            GameObject* const pPart = Internal::buildPart( scratch, asset, partIndex );
            if ( pPart == nullptr )
            {
                SW_LOG_ERROR_ID( "SceneCookTransform.PrefabPartUnreadable2", "Cook transform '%#': part %# of prefab '%#' could not be read", _name, static_cast<uint64>( partIndex ), asset.getName() );
                return SceneCookOutputResult::Failed;
            }
            listObject.push_back( SceneCookObject{ pPart, partIndex } );
        }
        if ( listObject.empty() )
            return SceneCookOutputResult::Skipped;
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
