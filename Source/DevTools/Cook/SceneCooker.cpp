#include "pch.h"

#include "DevTools/Cook/SceneCooker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/HashUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/Cook/CookStore.h"
#include "DevTools/Cook/SceneHLODMeshCooker.h"
#include "DevTools/Cook/ShippedRenderLayer.h"
#include "DevTools/Diagnostics/DevSceneIterationAccess.h"

#include "Engine/Asset/AssetCookPath.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Environment/Fog/FogComponent.h"
#include "Engine/Environment/Sky/SkyComponent.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/Component/MissingComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Scene/Dev/SceneCookTransform.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneCellSplitter.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Scene/ScenePreloadList.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Visual/Component/DecalComponent.h"
#include "Engine/Visual/Component/LightComponent.h"
#include "Engine/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/Visual/LightShadowSettings.h"

namespace sw
{
    namespace
    {
        struct SceneCookerInternal
        {
            /**
             * @brief 쿠킹 전에 올라와 있어야 하는 쿠킹 변환입니다(엔진 Dev 폴더 · GameFrameworkDev 의 정적 등록). 정적 링크 구성은 등록자 오브젝트를 통째로 링크하지만
             *        (`sw_link_whole_archive` — Engine · 모듈 목록), 빠지면 길 · 물이 굽히지 않은 채 배포에 실려 실행 때 NotBaked 로 멈춘다. 쿠킹에서 먼저 멈춘다.
             */
            static constexpr const utf8* kArrRequiredTransform[] = { "SceneSplineRoad", "SceneTerrainLayers", "SceneWaterSurface" };

            /** @brief 오브젝트의 상태를 파일 id 로 적은 XML 입니다. 쿠킹 전 · 쿠킹된 뒤의 상태를 비교하는 기준입니다. */
            [[nodiscard]] static expected<string> makeStateText( const Scene& scene, const GameObject* pObject )
            {
                ObjectSavedIDMap mapSavedID;
                scene.collectSavedIDMap( mapSavedID );
                ObjectSaveOptions options{ SerializePurpose::Authoring };
                options._pSavedIDMap = &mapSavedID;
                return ObjectStateSerializer::saveToXMLString( pObject, options );
            }

            /**
             * @brief 씬에서 모르는 타입으로 지어진 컴포넌트(`MissingComponent`)를 오브젝트 · 원래 타입 이름과 함께 오류로 알리고 그 수를 돌려줍니다.
             * @details 그 컴포넌트는 원문 그대로 쿠킹돼 배포본에서도 `MissingComponent` 로 읽힌다 — 동작하지 않는 컴포넌트가 실린다.
             */
            static uint32 reportMissingComponents( const SceneIterationKey& key, const Scene& scene )
            {
                const GameObjectManager* pManager = scene.getObjectManager();
                if ( pManager == nullptr )
                    return 0;
                uint32              missingCount{ 0 };
                vector<GameObject*> listObject;
                pManager->getAllGameObjects( key, listObject );
                for ( const GameObject* pObject : listObject )
                {
                    if ( pObject == nullptr )
                        continue;
                    for ( const Component* pComp : pObject->getComponents() )
                    {
                        if ( pComp == nullptr || pComp->getTypeInfo() != MissingComponent::StaticType() )
                            continue;
                        SW_LOG_ERROR_ID( "SceneCooker.SceneCookComponentType", "Scene cook: '%#' has a component of type '%#' that no loaded module registers", pObject->getName().c_str(),
                                         static_cast<const MissingComponent*>( pComp )->getOriginalTypeName().c_str() );
                        ++missingCount;
                    }
                }
                return missingCount;
            }

            /** @brief @p layerSet 이 @p targetLayers 를 모두 품으면 true 입니다(둘 다 정렬돼 있다). */
            static bool containsLayers( const vector<string>& layerSet, const vector<string>& targetLayers )
            {
                for ( const string& layer : targetLayers )
                {
                    bool bFound = false;
                    for ( const string& owned : layerSet )
                    {
                        bFound = bFound || owned == layer;
                    }
                    if ( bFound == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 데이터 레이어를 넘는 참조를 찾습니다. 대상의 레이어가 가리키는 쪽의 레이어에 모두 들어 있어야 한다 — 그래야 가리키는 쪽이 오를 때 대상이 늘 올라 있다. 셀을 넘는 참조와 같은 규칙이다.
             * @return 위반이 있으면 엔티티마다 오류를 남기고 false 입니다. 레이어를 쓰지 않는 씬은 짓지 않고 true 입니다.
             */
            [[nodiscard]] static bool validateDataLayerReferences( const SceneEngineSubsystems& services, const SceneDocument& doc, string_view scenePath )
            {
                bool                                                         bHasLayered = false;
                unordered_map<uint64, const SceneDocument::SceneObjectNode*> mapNodeByFileID;
                for ( const SceneDocument::SceneObjectNode& entity : doc._listSceneObjectNode )
                {
                    bHasLayered = bHasLayered || entity._listDataLayer.empty() == false;
                    mapNodeByFileID.emplace( entity._fileID, &entity );
                }
                if ( bHasLayered == false )
                    return true;

                Scene placement{ "SceneCooker.DataLayers", services };
                placement.setBuildAllDataLayers();
                if ( placement.instantiate( doc ) == false )
                    return false;
                unordered_map<uint64, GameObject*> mapObjectByFileID;
                placement.collectObjectsByFileID( mapObjectByFileID );
                ObjectSavedIDMap mapSavedID;
                placement.collectSavedIDMap( mapSavedID );

                bool           bValid = true;
                vector<uint64> listReferencedID;
                for ( const SceneDocument::SceneObjectNode& entity : doc._listSceneObjectNode )
                {
                    const auto objectIt = mapObjectByFileID.find( entity._fileID );
                    if ( objectIt == mapObjectByFileID.end() )
                        continue;
                    listReferencedID.clear();
                    ObjectSaveOptions options{ SerializePurpose::Authoring };
                    options._pSavedIDMap          = &mapSavedID;
                    options._pOutListReferencedID = &listReferencedID;
                    vector<uint8> stateBytes;
                    (void)ObjectStateSerializer::saveToBinaryBuffer( objectIt->second, stateBytes, options ); // 참조만 모은다 — 바이트는 버린다
                    for ( const uint64 referencedObjectID : listReferencedID )
                    {
                        const auto targetIDIt = mapSavedID.find( referencedObjectID );
                        const auto targetIt   = targetIDIt != mapSavedID.end() ? mapNodeByFileID.find( targetIDIt->second ) : mapNodeByFileID.end();
                        if ( targetIt == mapNodeByFileID.end() || containsLayers( entity._listDataLayer, targetIt->second->_listDataLayer ) )
                            continue;
                        SW_LOG_ERROR_ID( "SceneCooker.DataLayerCrossReference", "Scene cook: '%#' - entity '%#' refers to '%#' on a data layer it is not on; put the referrer on that layer too or move the target", scenePath, entity._name, targetIt->second->_name );
                        bValid = false;
                    }
                }
                return bValid;
            }

            /**
             * @brief 씬 @p source 가 쓰는 렌더 기능(`SceneCooker::collectRenderFeatures`)을 @p featureCheck 로 대조합니다. 대조 밖(자리 없음 · 팩이 담지 않음)이면 씬을 짓지 않고 true 입니다.
             */
            [[nodiscard]] static bool validateRenderFeatures( const SceneEngineSubsystems& services, const SceneDocument& doc, const CookSourceFile& source, const ShippedRenderFeatureCheck& featureCheck )
            {
                if ( featureCheck.shouldCheck( source.getAssetID() ) == false )
                    return true;
                Scene placement{ "SceneCooker.RenderFeatures", services };
                placement.setBuildAllDataLayers(); // 끈 레이어도 실행 중에 켤 수 있다
                if ( placement.instantiate( doc ) == false || placement.getObjectManager() == nullptr )
                    return false;
                vector<RenderPipelineFeature> listFeature;
                SceneCooker::collectRenderFeatures( *placement.getObjectManager(), listFeature );
                return featureCheck.validate( source.getPath().str(), listFeature );
            }

            /**
             * @brief 쿠킹 변환 @p transform 의 곁 출력을 @p outputPath 에 씁니다. 씬 쿠킹과 같은 길(읽기 → 묶기 → 짓기 → 엔티티 오브젝트 모으기)로 같은 오브젝트를 넘긴다.
             * @details 작업 안에서 원본 씬과 그 프리팹을 읽으므로 씬 글 · 프리팹이 바뀌면 다시 굽는다.
             */
            static CookOutputResult cookTransformOutput( const SceneEngineSubsystems& services, const SceneCookTransform& transform, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
            {
                SceneDocument doc{};
                if ( doc.loadXMLFromDiskFile( scenePath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.TransformOutputFailedRead", "Scene cook transform '%#' failed to read '%#'.", transform._name, scenePath.str() );
                    return CookOutputResult::Failed;
                }
                if ( SceneCooker::packStaticMeshes( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                Scene source{ "SceneCooker.TransformOutput", services };
                source.setBuildAllDataLayers();
                if ( source.instantiate( doc ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.TransformOutputNotBuilt", "Scene cook transform '%#' could not build '%#'.", transform._name, scenePath.str() );
                    return CookOutputResult::Failed;
                }
                vector<SceneCookObject> listObject;
                SceneCookTransform::collectSceneObjects( source, doc, listObject );
                return transform._pWrite( listObject, outputPath );
            }

            /** @brief 씬 하나를 쿠킹해 @p outputPath 에 씁니다. 작업 범위 안에서 부릅니다 — 씬 · 프리팹 · 그 밖의 읽기가 모두 입력이 된다. */
            static CookOutputResult cookScene( const SceneEngineSubsystems& services, const CookSourceFile& source, const AbsolutePath& outputPath, const ShippedRenderFeatureCheck& featureCheck )
            {
                const AbsolutePath& scenePath     = source.getPath();
                const string&       relativeScene = source.getAssetID();
                SceneDocument       doc{};
                // 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다).
                if ( doc.loadXMLFromDiskFile( scenePath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneCookFailedRead", "Scene cook failed to read '%#'.", scenePath.str() );
                    return CookOutputResult::Failed;
                }
                // 다른 게임 팩의 씬은 훑기(`AssetCookPath::collectFilesToCook`)가 이미 뺐다. 여기 오는 씬의 모르는 타입은 아래에서 실패로 센다.

                // Packed Level: 묶는 씬을 넣은 앵커의 정적 메시를 인스턴스 메시로 바꾼다(에디터는 원본을 편집한다). 바뀐 엔티티도 아래에서 바이너리 상태로 쿠킹된다.
                if ( SceneCooker::packStaticMeshes( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                // 쿠킹 전에 "상태가 있는 엔티티" 수를 세 둔다. 쿠킹하고 나면 XML 이 비워져 셀 수 없다.
                uint32 statefulCount{ 0 };
                for ( const SceneDocument::SceneObjectNode& entity : doc._listSceneObjectNode )
                {
                    if ( entity._embeddedXML.empty() == false )
                        ++statefulCount;
                }

                uint32                 missingComponentCount{ 0 };
                const optional<uint32> cookedResult = SceneCooker::cookEntityState( services, doc, AssetCookPath::toCookedPath( relativeScene ), &missingComponentCount );
                // 쿠킹 변환이 실패하면(까닭은 변환이 남겼다) 씬을 쓰지 않는다. 쓰면 배포가 굽지 않은 길을 싣는다.
                if ( cookedResult.has_value() == false )
                    return CookOutputResult::Failed;
                const uint32 cookedCount = *cookedResult;
                // 모르는 타입의 컴포넌트는 원문 그대로 쿠킹돼 배포본에서도 동작하지 않는다. 그 씬은 쓰지 않고 실패로 센다 — 빌드가 선다.
                if ( missingComponentCount > 0 )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneCookComponentsUnknown", "Scene cook: '%#' has %# components of unknown type - not cooked", scenePath.str(), missingComponentCount );
                    return CookOutputResult::Failed;
                }
                // 이 비교는 모든 빌드에서 돌아야 한다. 아래 요약은 `SW_LOG_INFO` 라 Shipping 에서
                // 통째로 사라지는데, "쿠킹했다고 했지만 실은 XML 그대로" 는 그때도 알아야 할 일이다.
                if ( cookedCount < statefulCount )
                {
                    SW_LOG_WARNING_ID( "SceneCooker.SceneEntitiesCouldNot", "Scene '%#': %# of %# entities could not be cooked to binary state - they keep XML.", scenePath.str(), statefulCount - cookedCount,
                                       statefulCount );
                }
                // 레이어를 넘는 참조도 쿠킹 실패다 — 레이어를 끈 채 오른 쪽의 참조가 조용히 끊긴다.
                if ( validateDataLayerReferences( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                // 배포 계열이 그리지 못하는 씬 기능(모바일의 볼륨 안개 …)도 쿠킹 실패다 — 런타임은 평범한 하늘 · 안개로 조용히 바꿔 그린다.
                if ( validateRenderFeatures( services, doc, source, featureCheck ) == false )
                    return CookOutputResult::Failed;
                // 스트리밍하는 씬은 엔티티를 셀로 나눈다. 셀을 넘는 참조가 있으면 쿠킹 실패다 — 런타임에 조용히 끊기는 참조를 싣지 않는다.
                if ( SceneCellSplitter::split( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                // 합친 HLOD 대리는 옆에 굽는 메시(`cookHLODMesh`)의 구간을 그린다 — 실행 때 합치지 않는다.
                if ( SceneHLODMeshCooker::replaceMergedProxies( doc, SceneHLODMeshCooker::makeMeshPath( AssetCookPath::toCookedPath( relativeScene ) ) ).has_value() == false )
                    return CookOutputResult::Failed;
                // 쿠킹본은 펼친 결과만 싣는다 — 런타임의 짓는 길이 하나다.
                doc.stripAuthoringInstanceData();
                if ( doc.saveBinary( outputPath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneCookFailedWrite", "Scene cook failed to write '%#'.", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SceneCooker.CookedEntitiesBinaryState", "Cooked '%#' -> '%#' (%# entities, %# as binary state)", scenePath.str(), outputPath.str(), static_cast<uint32>( doc.computeTotalEntityCount() ),
                                cookedCount );
                return CookOutputResult::Written;
            }

            /**
             * @brief 씬 하나의 합친 HLOD 대리를 메시 하나로 구워 @p outputPath 에 씁니다(`SceneHLODMeshCooker`). 합칠 대리가 없는 씬은 건너뜁니다.
             * @details 대리를 만드는 길은 씬 쿠킹과 같다(묶기 → 셀 나누기) — 입력은 씬이 지어지며 읽은 것과 부품 메시다. 부품 메시를 고치면 이 파일만 다시 굽는다.
             */
            static CookOutputResult cookHLODMesh( const SceneEngineSubsystems& services, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
            {
                // 합치기를 켜지 않은 씬은 세우지 않는다 — 글에 설정 칸이 없으면 넘긴다. 작업 안에서 읽어 씬이 이 작업의 입력이 된다.
                string text;
                if ( AssetIO::readTextFile( scenePath, text ) == false || text.find( SceneHLODMeshCooker::kSettingMarker.data() ) == string::npos )
                    return CookOutputResult::Skipped;
                SceneDocument doc{};
                if ( doc.loadXMLFromDiskFile( scenePath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneHLODMeshCookFailedRead", "Scene HLOD mesh cook failed to read '%#'.", scenePath.str() );
                    return CookOutputResult::Failed;
                }
                MeshAssetData data{};
                if ( SceneCooker::packStaticMeshes( services, doc, scenePath.str() ) == false || SceneCellSplitter::split( services, doc, scenePath.str() ) == false ||
                     SceneHLODMeshCooker::buildMesh( services, doc, scenePath.str(), data ) == false )
                    return CookOutputResult::Failed;
                if ( data._listSection.empty() )
                    return CookOutputResult::Skipped;
                if ( MeshAssetFormat::saveToFile( outputPath, data ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneHLODMeshCookFailedWrite", "Scene HLOD mesh cook failed to write '%#'.", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SceneCooker.CookedHLODMesh", "Cooked HLOD mesh '%#' (%# merged proxies, %# triangles)", outputPath.str(), static_cast<uint32>( data._listSection.size() ),
                                static_cast<uint32>( data._listIndex.size() / 3 ) );
                return CookOutputResult::Written;
            }

            /**
             * @brief 씬 하나의 프리로드 목록(`ScenePreloadList`)을 만들어 @p outputPath 에 씁니다. 씬을 런타임과 같은 길로 지어 컴포넌트의 에셋 경로 프로퍼티를 모은다.
             * @details 씬 쿠킹과 따로 도는 작업이다(쿠킹 기록은 작업 하나에 출력 하나). 입력은 씬이 지어지며 읽은 모든 것이라, 프리팹을 고치면 목록도 다시 구워진다.
             */
            static CookOutputResult cookPreloadList( const SceneIterationKey& key, const SceneEngineSubsystems& services, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
            {
                SceneDocument doc{};
                if ( doc.loadXMLFromDiskFile( scenePath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.ScenePreloadCookFailed", "Scene preload cook failed to read '%#'.", scenePath.str() );
                    return CookOutputResult::Failed;
                }
                Scene source{ "ScenePreload.Source", services };
                source.setBuildAllDataLayers(); // 끈 레이어의 에셋도 쿠킹본이 켜면 쓴다
                if ( source.instantiate( doc ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.ScenePreloadCookCould", "Scene preload cook could not build '%#'.", scenePath.str() );
                    return CookOutputResult::Failed;
                }
                vector<string> listPath;
                ScenePreloadList::collect( key, *source.getObjectManager(), listPath );
                if ( ScenePreloadList::write( outputPath, listPath ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.ScenePreloadCookFailed2", "Scene preload cook failed to write '%#'.", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                return CookOutputResult::Written;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    optional<uint32> SceneCooker::cookEntityState( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view cookedScenePath, uint32* pOutMissingComponentCount )
    {
        if ( pOutMissingComponentCount != nullptr )
            *pOutMissingComponentCount = 0;
        if ( services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookNotCooked", "Scene cook: '%#' is not cooked - the engine services have no type registry", inoutDoc._name );
            return 0;
        }
        // 런타임이 읽는 그대로 짓고 쿠킹한다. 엔티티를 하나씩 따로 읽으면 부모가 문서에서 뒤에 있는 자식이 부모를 찾지 못하고 저장이
        // 그 연결을 지운다(배포본에서 자식이 루트가 된다). 그래서 문서 전체를 `Scene::instantiate`(프리팹 스폰 · 묶음 부착까지 런타임과
        // 같은 길)로 짓고, 쿠킹된 문서를 다시 지어 엔티티마다 상태 전체를 비교한다(컴포넌트 타입 목록만 보면 값이 어긋나도 통과한다).
        // 엔티티는 파일 id 로 찾는다 — 쿠킹된 상태의 부착도 파일 id 로만 부모를 가리킨다. id 없는 엔티티는 읽는 쪽이 받지 않는 문서다.
        for ( const SceneDocument::SceneObjectNode& entity : inoutDoc._listSceneObjectNode )
        {
            if ( entity._fileID == 0 )
            {
                SW_LOG_ERROR_ID( "SceneCooker.SceneCookEntityNo", "Scene cook: entity '%#' of '%#' has no id - nothing is cooked", entity._name, inoutDoc._name );
                return 0;
            }
        }

        // 쿠킹 전용 씬이다. 실제 씬 매니저의 것을 쓰면 쿠킹하는 동안 만든 임시 오브젝트가 실제 씬에 남는다.
        Scene source{ "SceneCooker.Source", services };
        source.setBuildAllDataLayers(); // 끈 레이어의 엔티티도 굽는다
        if ( source.instantiate( inoutDoc ) == false )
            return 0;
        const uint32 missingComponentCount = SceneCookerInternal::reportMissingComponents( DevSceneIterationAccess::getKey(), source );
        if ( pOutMissingComponentCount != nullptr )
            *pOutMissingComponentCount = missingComponentCount;
        // 쿠킹 변환(구운 길 메시 …)은 산 오브젝트를 고친다. 프리팹 인스턴스 · 중첩 씬 멤버도 덮어쓰기까지 얹힌 오브젝트라 문서 글과 같은 길로 잡히고,
        // 고친 값은 아래 바이너리 상태에 실려 왕복 검증을 받는다.
        vector<SceneCookObject> listCookObject;
        SceneCookTransform::collectSceneObjects( source, inoutDoc, listCookObject );
        if ( SceneCookTransform::applyToObjects( listCookObject, cookedScenePath ) == false )
            return nullopt;
        unordered_map<uint64, GameObject*> mapSourceByFileID;
        source.collectObjectsByFileID( mapSourceByFileID );

        ObjectSavedIDMap mapSourceSavedID;
        source.collectSavedIDMap( mapSourceSavedID );
        ObjectSaveOptions saveOptions{ SerializePurpose::Authoring };
        saveOptions._pSavedIDMap   = &mapSourceSavedID;
        saveOptions._bSchemaLayout = SW_TRUE; // 쿠킹 키가 리플렉션 지문을 들어(`makeCookJobDesc`) 배치가 바뀌면 다시 굽는다

        SceneDocument cooked = inoutDoc;
        for ( SceneDocument::SceneObjectNode& entity : cooked._listSceneObjectNode )
        {
            if ( entity._embeddedXML.empty() )
                continue;
            const auto  sourceIt = mapSourceByFileID.find( entity._fileID );
            GameObject* pSource  = ( sourceIt != mapSourceByFileID.end() ) ? sourceIt->second : nullptr;
            if ( pSource == nullptr )
                continue;
            vector<uint8> stateBytes;
            if ( ObjectStateSerializer::saveToBinaryBuffer( pSource, stateBytes, saveOptions ) && stateBytes.empty() == false )
            {
                entity._embeddedStateBytes = std::move( stateBytes );
                entity._embeddedXML.clear();
            }
        }

        // 쿠킹된 것을 다시 지어 본다. 모르는 컴포넌트 타입 · 값이 바뀌는 필드 · 부모를 잃는 부착이 있으면 그 엔티티의 상태가 어긋나고, 그
        // 엔티티는 XML 로 남는다. 쿠킹이 조용히 무언가를 떨어뜨리지 않는다.
        Scene verify{ "SceneCooker.Verify", services };
        verify.setBuildAllDataLayers();
        if ( verify.instantiate( cooked ) == false )
            return 0;
        unordered_map<uint64, GameObject*> mapVerifyByFileID;
        verify.collectObjectsByFileID( mapVerifyByFileID );

        uint32 cookedCount{ 0 };
        for ( size_t entityIndex = 0; entityIndex < inoutDoc._listSceneObjectNode.size(); ++entityIndex )
        {
            SceneDocument::SceneObjectNode&       entity      = inoutDoc._listSceneObjectNode[entityIndex];
            const SceneDocument::SceneObjectNode& cookedState = cooked._listSceneObjectNode[entityIndex];
            if ( cookedState._embeddedStateBytes.empty() )
            {
                if ( entity._embeddedXML.empty() == false )
                    SW_LOG_WARNING_ID( "SceneCooker.EntityCouldNotCooked", "Entity '%#' could not be cooked to binary state - keeping XML.", entity._name );
                continue;
            }
            const auto        sourceIt = mapSourceByFileID.find( entity._fileID );
            const auto        verifyIt = mapVerifyByFileID.find( entity._fileID );
            const GameObject* pSource  = ( sourceIt != mapSourceByFileID.end() ) ? sourceIt->second : nullptr;
            const GameObject* pVerify  = ( verifyIt != mapVerifyByFileID.end() ) ? verifyIt->second : nullptr;
            // 어느 쪽이든 글로 쓰지 못하면 같다고 볼 수 없다 — XML 을 둔다.
            const expected<string> sourceState    = pSource != nullptr ? SceneCookerInternal::makeStateText( source, pSource ) : expected<string>{ unexpected( Error{ ErrorKind::NotFound, "no source entity" } ) };
            const expected<string> verifyState    = pVerify != nullptr ? SceneCookerInternal::makeStateText( verify, pVerify ) : expected<string>{ unexpected( Error{ ErrorKind::NotFound, "no cooked entity" } ) };
            const bool             bStateMismatch = sourceState.has_value() == false || verifyState.has_value() == false || *sourceState != *verifyState;
            if ( bStateMismatch )
            {
                SW_LOG_WARNING_ID( "SceneCooker.EntityChangesWhenCooked", "Entity '%#' changes when its cooked state is read back - keeping XML.", entity._name );
                continue;
            }

            entity._embeddedStateBytes = cookedState._embeddedStateBytes;
            // 둘 다 실으면 파일만 커진다. 바이너리가 기준이 된 순간 XML 은 뺀다. 인스턴스 덮어쓰기도 이미 얹힌 값이다.
            entity._embeddedXML.clear();
            entity._listInstanceOverrideXML.clear();
            ++cookedCount;
        }

        return cookedCount;
    }

    uint32 SceneCooker::cookAllScenes( const SceneEngineSubsystems& services, const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookStore& store,
                                       const uint64 reflectionDigest, const ShippedRenderFeatureCheck& featureCheck, uint32& outFailedCount )
    {
        outFailedCount = 0;
        if ( cookedDir.empty() )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookNeedsOutput", "Scene cook needs an output directory (--cooked-dir)." );
            ++outFailedCount;
            return 0;
        }

        const AbsolutePath contentRoot( sourceRoot );
        if ( contentRoot.empty() )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookCouldNot2", "Scene cook could not resolve the content root." );
            ++outFailedCount;
            return 0;
        }

        // 쿠킹하는 것은 씬을 짓는 일이다 — 모든 타입 공급자가 등록을 끝낸 뒤(기동 단계 `ModuleLoadStage`)라야 컴포넌트가 제 타입으로 지어진다.
        if ( services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookNoType", "Scene cook has no type registry in the engine services - nothing is cooked" );
            ++outFailedCount;
            return 0;
        }
        const TypeRegistry& registry = *services._pTypeRegistry;
        if ( registry.areAllModuleTypesRegistered() == false )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookRanBefore", "Scene cook ran before every module registered its types - nothing is cooked (cook after the ModuleLoadStage startup step)" );
            ++outFailedCount;
            return 0;
        }

        for ( const utf8* pTransformName : SceneCookerInternal::kArrRequiredTransform )
        {
            if ( SceneCookTransformRegistry::find( pTransformName ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookTransformMissing", "Scene cook: the cook transform '%#' is not registered (its development module or Dev folder was not linked) - nothing is cooked",
                             pTransformName );
            ++outFailedCount;
        }
        if ( outFailedCount > 0 )
            return 0;

        vector<CookSourceFile> listSource;
        if ( AssetCookPath::collectFilesToCook( contentRoot, engine::getSubsystem<GameConfig>()._packRoot.get(), { ".scene.xml" }, listSource ) == false )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookCouldNot3", "Scene cook could not list '%#' - nothing is cooked", contentRoot.str() );
            ++outFailedCount;
            return 0;
        }

        const CookJobDesc desc        = makeCookJobDesc( reflectionDigest );
        const CookJobDesc preloadDesc = makePreloadCookJobDesc( reflectionDigest );
        const CookJobDesc meshDesc    = makeHLODMeshCookJobDesc( reflectionDigest );

        // 다시 구운 씬의 시간 합과 가장 느린 씬(요약 로그). 씬은 차례로 굽는다 — 에셋 캐시와 결과가 프로세스 하나의 것이라, 나눈다면 언리얼 멀티프로세스 쿡처럼 프로세스를 가른다.
        CookStats stats;
        int64     cookedNanoseconds  = 0;
        int64     slowestNanoseconds = 0;
        string    slowestScene;
        for ( const CookSourceFile& source : listSource )
        {
            const AbsolutePath& scenePath     = source.getPath();
            const string&       relativeScene = source.getAssetID();
            if ( isEditorOnlyScene( relativeScene ) )
                continue;

            // 출력은 `<cookedDir>/<Resource 기준 상대 경로>` 에 같은 이름으로, 확장자만 .bin 이다.
            const string       outputID   = AssetCookPath::toCookedPath( relativeScene );
            const AbsolutePath outputPath = cookedDir.join( outputID );

            // 쿠킹 변환의 곁 출력(구운 길 메시 · 깎은 높이장 …)은 씬마다 작업 하나다. 씬 작업보다 먼저 돈다. 씬 작업의 검증 짓기가 쿠킹본이 가리키는 곁 출력을
            // 쿠킹 폴더에서 읽기 때문이다(`CookSession` 이 덮는 층). 그 읽기가 씬 작업의 입력이 되어 곁 출력이 바뀌면 씬도 다시 굽는다. 바꿀 것이 없는 씬은 건너뛴다.
            for ( const SceneCookTransform* pTransform : SceneCookTransform::getTransforms() )
            {
                const string       sideID     = pTransform->makeOutputID( outputID );
                const AbsolutePath sidePath   = cookedDir.join( sideID );
                const CookResult   sideResult = store.cookFile( pTransform->makeCookJobDesc( reflectionDigest ), sideID, sidePath, [&]()
                  { return SceneCookerInternal::cookTransformOutput( services, *pTransform, scenePath, sidePath ); } );
                outFailedCount += sideResult == CookResult::Failed ? 1u : 0u;
            }

            CookJobDesc sceneDesc   = desc;
            sceneDesc._settingsHash = featureCheck.mixSettingsHash( desc._settingsHash, relativeScene );
            const Stopwatch  sceneStopwatch;
            const CookResult result = store.cookFile( sceneDesc, outputID, outputPath, [&]()
            { return SceneCookerInternal::cookScene( services, source, outputPath, featureCheck ); } );
            outFailedCount += result == CookResult::Failed ? 1u : 0u;
            stats.add( result );
            const int64 sceneNanoseconds = sceneStopwatch.getElapsedNanoseconds();
            if ( result == CookResult::Cooked )
                cookedNanoseconds += sceneNanoseconds;
            if ( result == CookResult::Cooked && sceneNanoseconds > slowestNanoseconds )
            {
                slowestNanoseconds = sceneNanoseconds;
                slowestScene       = relativeScene;
            }

            // 쿠킹한 씬마다 프리로드 목록을 옆에 굽는다(레벨 전환이 `PreloadSet` 으로 연다). 씬 쿠킹이 실패했거나 건너뛴 씬은 목록도 없다.
            const bool bSceneWritten = result == CookResult::Cooked || result == CookResult::Reused;
            if ( bSceneWritten == false )
                continue;
            const string       preloadID     = ScenePreloadList::makeListPath( outputID );
            const AbsolutePath preloadPath   = cookedDir.join( preloadID );
            const CookResult   preloadResult = store.cookFile( preloadDesc, preloadID, preloadPath, [&]()
              { return SceneCookerInternal::cookPreloadList( DevSceneIterationAccess::getKey(), services, scenePath, preloadPath ); } );
            outFailedCount += preloadResult == CookResult::Failed ? 1u : 0u;

            const string     meshID     = SceneHLODMeshCooker::makeMeshPath( outputID );
            const CookResult meshResult = store.cookFile( meshDesc, meshID, cookedDir.join( meshID ), [&]()
            { return SceneCookerInternal::cookHLODMesh( services, scenePath, cookedDir.join( meshID ) ); } );
            outFailedCount += meshResult == CookResult::Failed ? 1u : 0u;
        }

        SW_LOG_INFO_ID( "SceneCooker.SceneCookReusedDDC", "Scene cook: %# reused from the DDC, %# cooked", stats._reusedCount, stats._cookedCount );
        SW_LOG_INFO_ID( "SceneCooker.SceneCookTime", "Scene cook time: %# ms over %# cooked scenes, slowest %# ms ('%#')", cookedNanoseconds / constant::time::kNanosecondsPerMillisecond,
                        stats._cookedCount, slowestNanoseconds / constant::time::kNanosecondsPerMillisecond, slowestScene );
        return stats.getWrittenCount();
    }

    void SceneCooker::collectRenderFeatures( const GameObjectManager& manager, vector<RenderPipelineFeature>& outList )
    {
        const auto addFeature = [&outList]( RenderPipelineFeature feature )
        {
            if ( VectorUtil::contains( outList, feature ) == false )
                outList.push_back( feature );
        };
        // 새 씬 기능(그것을 그리는 패스가 계열마다 다를 수 있는 컴포넌트)은 여기 한 줄을 더하고 `RenderPipelineAsset::supportsFeature` · `RenderConfig::isFeatureScaledOff` 에 그 기능을 적는다.
        manager.forEachComponentOfType<SkyComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const SkyComponent* pSky )
        {
            if ( pSky->getCloudMode() == SkyCloudMode::Volumetric )
                addFeature( RenderPipelineFeature::VolumetricClouds );
        } );
        manager.forEachComponentOfType<FogComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const FogComponent* pFog )
        {
            if ( pFog->makeSettings()._bVolumetric )
                addFeature( RenderPipelineFeature::VolumetricFog );
        } );
        manager.forEachComponentOfType<DecalComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const DecalComponent* )
        { addFeature( RenderPipelineFeature::DBufferDecal ); } );
        // 접촉 그림자는 빛마다 길이가 켠다(`FrameShadowData::populateContactShadows` 가 길이 0 인 빛을 건너뛰는 것과 같다). 그림자 값이 없는 종류는 nullptr 이다.
        manager.forEachComponentOfType<LightComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const LightComponent* pLight )
        {
            const LightShadowSettings* pShadowSettings = pLight->findShadowSettings();
            if ( pShadowSettings != nullptr && pShadowSettings->_contactShadowLength > 0.0f )
                addFeature( RenderPipelineFeature::ContactShadow );
        } );
        // 화면 공간 반사는 카메라 값이나 그 칸을 덮어쓴 후처리 볼륨의 세기가 켠다(세기 0 이면 패스를 그리지 않는다).
        manager.forEachComponentOfType<PostProcessVolumeComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const PostProcessVolumeComponent* pVolume )
        {
            if ( pVolume->getOverrides()._bScreenSpaceReflectionIntensity && pVolume->getValues()._screenSpaceReflectionIntensity > 0.0f )
                addFeature( RenderPipelineFeature::ScreenSpaceReflection );
        } );
        // 모션 블러는 카메라마다 사용자 설정(graphics.motionBlur, 기본 켬)이 켠다. 피사계 심도는 렌즈 조리개가 켜고 직교 카메라는 꺼진다(`FrameViewResources` 의 패스 판정과 같다).
        // 실행 중에 렌즈를 쓰는 카메라 프리셋(`CameraPose::applyLensToCamera`)은 데이터 파일 출처(`RenderFeatureSource`)가 같은 판정으로 낸다.
        manager.forEachComponentOfType<CameraComponent>( DevSceneIterationAccess::getKey(), [&addFeature]( const CameraComponent* pCamera )
        {
            addFeature( RenderPipelineFeature::MotionBlur );
            if ( pCamera->getDepthOfField().hasDepthOfField() && pCamera->isOrthographic() == false )
                addFeature( RenderPipelineFeature::DepthOfField );
            if ( pCamera->getPostProcess()._screenSpaceReflectionIntensity > 0.0f )
                addFeature( RenderPipelineFeature::ScreenSpaceReflection );
        } );
    }

    bool SceneCooker::findMissingRenderFeatures( const vector<ShippedRenderLayer>& listLayer, span<const RenderPipelineFeature> listRequired, vector<SceneRenderFeatureGap>& outListGap )
    {
        static constexpr RenderPipelineFeature                 kArrSceneFeature[] = { RenderPipelineFeature::VolumetricClouds, RenderPipelineFeature::VolumetricFog,
                                                                                      RenderPipelineFeature::DBufferDecal, RenderPipelineFeature::DepthOfField,
                                                                                      RenderPipelineFeature::MotionBlur, RenderPipelineFeature::ContactShadow,
                                                                                      RenderPipelineFeature::ScreenSpaceReflection }; // `collectRenderFeatures` 가 내는 기능
        unordered_map<string, unique_ptr<RenderPipelineAsset>> mapPipeline;                                                           // 층마다 같은 파일이 되풀이되어 한 번만 읽는다
        for ( const ShippedRenderLayer& layer : listLayer )
        {
            const RenderPipelineAsset* pChosen = nullptr;
            string                     chosenPath;
            for ( const DataPath& path : layer._render._listRenderPipeline )
            {
                auto pipelineIt = mapPipeline.find( path.get() );
                if ( pipelineIt == mapPipeline.end() )
                {
                    unique_ptr<RenderPipelineAsset> pPipeline = make_unique<RenderPipelineAsset>();
                    if ( pPipeline->loadFromXMLFile( AssetID{ string_view( path.get() ) } ) == false )
                    {
                        SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineUnreadable", "Scene cook: shipped pipeline '%#' (render layer '%#') could not be read", path.get(), layer._sourceName );
                        return false;
                    }
                    pipelineIt = mapPipeline.emplace( path.get(), std::move( pPipeline ) ).first;
                }
                bool bSupportsAll = true;
                for ( const RenderPipelineFeature feature : listRequired )
                    bSupportsAll = bSupportsAll && pipelineIt->second->supportsFeature( feature );
                if ( bSupportsAll )
                {
                    pChosen    = pipelineIt->second.get();
                    chosenPath = path.get();
                    break;
                }
            }
            if ( pChosen == nullptr )
            {
                SW_LOG_ERROR_ID( "SceneCooker.ShippedPipelineMissesPackFeatures", "Scene cook: no pipeline in the family of render layer '%#' provides every feature the pack requires (_listRequiredRenderFeature)", layer._sourceName );
                return false;
            }
            for ( const RenderPipelineFeature feature : kArrSceneFeature )
            {
                // 층에 켜고 끄는 칸이 있는 기능은 층이 꺼야 하고(설정 메뉴가 그리지 않는 효과를 켜게 두지 않는다), 칸이 없는 화면 효과는 파일이 뺐다고 적으면 된다(언리얼 모바일이 SSR · 접촉 그림자를 조용히 빼는 자리).
                const bool bOmitted = layer._render.findFeatureEnabledFlag( feature ) == nullptr && pChosen->isDeclaredUnsupported( feature );
                if ( layer._render.isFeatureScaledOff( feature ) || pChosen->supportsFeature( feature ) || bOmitted )
                    continue;
                outListGap.push_back( SceneRenderFeatureGap{ feature, layer._sourceName, chosenPath } );
            }
        }
        return true;
    }

    bool SceneCooker::findShippedMissingRenderFeatures( vector<SceneRenderFeatureGap>& outListGap )
    {
        vector<ShippedRenderLayer> listLayer;
        return ShippedRenderLayer::collect( listLayer ) && findMissingRenderFeatures( listLayer, engine::getSubsystem<PackEngineSettings>()._listRequiredRenderFeature, outListGap );
    }

    ShippedRenderFeatureCheck::ShippedRenderFeatureCheck( vector<SceneRenderFeatureGap> listGap, const unordered_set<string>* pReachedAsset )
        : _listGap{ std::move( listGap ) }
        , _pReachedAsset{ pReachedAsset }
    {
    }

    bool ShippedRenderFeatureCheck::collectShipped( const unordered_set<string>* pReachedAsset )
    {
        _listGap.clear();
        _pReachedAsset = pReachedAsset;
        return SceneCooker::findShippedMissingRenderFeatures( _listGap );
    }

    bool ShippedRenderFeatureCheck::shouldCheck( string_view assetID ) const
    {
        return _listGap.empty() == false && ( _pReachedAsset == nullptr || _pReachedAsset->find( string( assetID ) ) != _pReachedAsset->end() );
    }

    uint64 ShippedRenderFeatureCheck::mixSettingsHash( uint64 settingsHash, string_view assetID ) const
    {
        if ( _listGap.empty() )
            return settingsHash; // 자리가 없으면(늘 그래야 한다) 키가 대조 전과 같다
        for ( const SceneRenderFeatureGap& gap : _listGap )
            settingsHash = HashUtil::combine( settingsHash, static_cast<uint64>( gap._feature ) + 1u );
        return HashUtil::combine( settingsHash, shouldCheck( assetID ) ? uint64{ 1 } : uint64{ 2 } );
    }

    bool ShippedRenderFeatureCheck::validate( string_view sourcePath, const vector<RenderPipelineFeature>& listFeature ) const
    {
        bool bValid = true;
        for ( const SceneRenderFeatureGap& gap : _listGap )
        {
            if ( VectorUtil::contains( listFeature, gap._feature ) == false )
                continue;
            SW_LOG_ERROR_ID( "SceneCooker.RenderFeatureNotDrawn",
                             "Cook: '%#' uses %# but the shipped pipeline '%#' (render layer '%#') has no pass for it - require the feature in the pack (gamesettings.xml _listRequiredRenderFeature), add the pass to that pipeline or turn the feature off in that layer (_render._skyClouds / _render._volumetricFog _bVolumetric, _render._bDepthOfField, _render._bMotionBlur); a screen effect with no layer switch (contact shadow, SSR) passes once the pipeline lists it in _listUnsupportedFeature",
                             sourcePath, getEnumName( gap._feature ), gap._pipelinePath, gap._layerName );
            bValid = false;
        }
        return bValid;
    }

    bool ShippedRenderFeatureCheck::validateDataSources( const AbsolutePath& contentRoot ) const
    {
        if ( _listGap.empty() )
            return true;
        bool                          bValid = true;
        vector<RenderPipelineFeature> listFeature;
        for ( const RenderFeatureSource* pSource : RenderFeatureSource::getEntries().getItems() )
        {
            vector<CookSourceFile> listSource;
            if ( AssetCookPath::collectFilesToCook( contentRoot, engine::getSubsystem<GameConfig>()._packRoot.get(), { string_view( pSource->_pExtension ) }, listSource ) == false )
            {
                SW_LOG_ERROR_ID( "SceneCooker.RenderFeatureSourceNotListed", "Cook: render feature source '%#' could not list '%#'", pSource->_pName, contentRoot.str() );
                return false;
            }
            for ( const CookSourceFile& source : listSource )
            {
                if ( shouldCheck( source.getAssetID() ) == false )
                    continue;
                listFeature.clear();
                if ( pSource->_pCollect( source.getAssetID(), listFeature ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.RenderFeatureSourceUnreadable", "Cook: '%#' could not be read to check its render features (source '%#')", source.getPath().str(), pSource->_pName );
                    bValid = false;
                    continue;
                }
                bValid = validate( source.getPath().str(), listFeature ) && bValid;
            }
        }
        return bValid;
    }

    bool SceneCooker::packStaticMeshes( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view scenePath )
    {
        // 묶을 주인: 묶는 씬을 넣은 앵커(파일 id)와, 문서 자신이 묶는 씬이면 맨 위(0).
        unordered_set<uint64> uniquePackedAnchor;
        for ( const SceneDocument::SceneObjectNode& node : inoutDoc._listSceneObjectNode )
        {
            if ( node._instancePacking == SceneInstancePacking::StaticMeshes )
                uniquePackedAnchor.insert( node._fileID );
        }
        const bool bPackTop = inoutDoc._sceneSettings.usesStaticMeshPacking();
        if ( bPackTop == false && uniquePackedAnchor.empty() )
            return true;

        // 층: 메시 형식은 위 층(Visual)이라 타입 표로 찾는다. 이름이 바뀌면 여기서 멈춘다(묶지 않고 넘어가지 않는다).
        const TypeInfo* const pMeshType      = services._pTypeRegistry != nullptr ? services._pTypeRegistry->findType( hashed_string( SceneMeshTypeNames::kMesh ) ) : nullptr;
        const TypeInfo* const pInstancedType = services._pTypeRegistry != nullptr ? services._pTypeRegistry->findType( hashed_string( SceneMeshTypeNames::kInstancedMesh ) ) : nullptr;
        if ( pMeshType == nullptr || pInstancedType == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCooker.PackTypesMissing", "Scene cook: '%#' packs static meshes but '%#' or '%#' is not in the type table", scenePath, SceneMeshTypeNames::kMesh, SceneMeshTypeNames::kInstancedMesh );
            return false;
        }
        // 읽는 칸의 차례: 메시 · 머티리얼 · 구간 · 정적 · 사용자 값 둘 · 로컬 위치 · 회전 · 스케일.
        constexpr uint32             kMesh                      = 0;
        constexpr uint32             kMaterial                  = 1;
        constexpr uint32             kSection                   = 2;
        constexpr uint32             kStatic                    = 3;
        constexpr uint32             kCustomData0               = 4;
        constexpr uint32             kCustomData1               = 5;
        constexpr uint32             kPosition                  = 6;
        constexpr uint32             kRotation                  = 7;
        constexpr uint32             kScale                     = 8;
        constexpr uint32             kMeshKeyCount              = 9;
        static constexpr const utf8* kArrMeshKey[kMeshKeyCount] = { "_meshID", "_materialPath", "_sectionName", "_bStatic", "_customData0", "_customData1", "_localPosition", "_localRotation", "_localScale" };
        const PropertyInfo*          arrMeshProp[kMeshKeyCount] = {};
        bool                         bPropertiesKnown           = true;
        for ( uint32 keyIndex = 0; keyIndex < kMeshKeyCount; ++keyIndex )
        {
            arrMeshProp[keyIndex] = pMeshType->findPropertyInHierarchy( hashed_string( kArrMeshKey[keyIndex] ) );
            bPropertiesKnown      = bPropertiesKnown && arrMeshProp[keyIndex] != nullptr;
        }
        // 패스 · 레이어 값은 형식(`PrimitiveRenderFlags`, 코어 층)으로 읽어 묶음 키에 넣고 인스턴스 메시에 그대로 옮긴다. 빠뜨리면 그림자를 끈 정적 메시가 묶인 뒤 그림자를 드리운다.
        const PropertyInfo* const pRenderFlagsProp = pMeshType->findPropertyInHierarchy( hashed_string( "_renderFlags" ) );
        const TypeInfo* const     pRenderFlagsType = PrimitiveRenderFlags::StaticType();
        bPropertiesKnown                           = bPropertiesKnown && pRenderFlagsProp != nullptr && pRenderFlagsType != nullptr && services._pTypeRegistry->findType( pRenderFlagsProp->_typeName ) == pRenderFlagsType;
        if ( bPropertiesKnown == false )
        {
            SW_LOG_ERROR_ID( "SceneCooker.PackPropertiesMissing", "Scene cook: '%#' packs static meshes but '%#' lacks a property the packer reads", scenePath, SceneMeshTypeNames::kMesh );
            return false;
        }

        Scene packing{ "SceneCooker.Pack", services };
        packing.setBuildAllDataLayers();
        if ( packing.instantiate( inoutDoc ) == false || packing.getUnresolvedEntityCount() > 0 )
        {
            SW_LOG_ERROR_ID( "SceneCooker.PackCouldNotBuild", "Scene cook: '%#' could not be built to pack its static meshes", scenePath );
            return false;
        }
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        packing.collectObjectsByFileID( mapObjectByFileID );
        ObjectSavedIDMap mapSavedID;
        packing.collectSavedIDMap( mapSavedID );

        // 가리켜지는 엔티티는 묶지 않는다 — 묶으면 그 오브젝트가 사라져 참조가 빈다(부착된 자식도 부모를 가리킨다).
        unordered_set<uint64> uniqueReferenced;
        vector<uint64>        listReferencedID;
        for ( const SceneDocument::SceneObjectNode& node : inoutDoc._listSceneObjectNode )
        {
            const auto objectIt = mapObjectByFileID.find( node._fileID );
            if ( objectIt == mapObjectByFileID.end() )
                continue;
            listReferencedID.clear();
            ObjectSaveOptions options{ SerializePurpose::Authoring };
            options._pSavedIDMap          = &mapSavedID;
            options._pOutListReferencedID = &listReferencedID;
            vector<uint8> stateBytes;
            (void)ObjectStateSerializer::saveToBinaryBuffer( objectIt->second, stateBytes, options ); // 참조만 모은다
            for ( const uint64 referencedObjectID : listReferencedID )
            {
                const auto targetIt = mapSavedID.find( referencedObjectID );
                if ( targetIt != mapSavedID.end() && targetIt->second != node._fileID )
                    uniqueReferenced.insert( targetIt->second );
            }
        }

        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        const float4            zeroData{};
        const string            zeroDataText = ValueSerializer::formatValueText( ValueAddress{ &zeroData }, arrMeshProp[kCustomData0]->_typeName, context );
        struct PackGroup
        {
            uint64               _ownerFileID{ 0 };
            vector<string>       _listDataLayer;
            string               _meshText;
            string               _materialText;
            string               _sectionText;
            PrimitiveRenderFlags _renderFlags;
            vector<string>       _listTransformText; ///< 인스턴스마다 위치 · 회전 · 스케일 글 셋
        };
        vector<PackGroup>     listGroup;
        unordered_set<uint64> uniquePackedFileID;
        string                arrText[kMeshKeyCount];
        for ( const SceneDocument::SceneObjectNode& node : inoutDoc._listSceneObjectNode )
        {
            const bool bAnchorMember = node._instanceAnchorFileID != 0 && uniquePackedAnchor.count( node._instanceAnchorFileID ) != 0;
            const bool bTopEntity    = bPackTop && node._instanceAnchorFileID == 0;
            const auto objectIt      = mapObjectByFileID.find( node._fileID );
            if ( ( bAnchorMember == false && bTopEntity == false ) || node._sceneInstance.empty() == false || uniqueReferenced.count( node._fileID ) != 0 || objectIt == mapObjectByFileID.end() )
                continue;
            const GameObject* pObject  = objectIt->second;
            const auto        ownerIt  = mapObjectByFileID.find( node._instanceAnchorFileID );
            const GameObject* pOwner   = bAnchorMember && ownerIt != mapObjectByFileID.end() ? ownerIt->second : nullptr;
            const bool        bOneMesh = pObject->getComponents().size() == 1 && pObject->getComponents()[0] != nullptr && pObject->getComponents()[0]->getTypeInfo() == pMeshType;
            if ( bOneMesh == false || pObject->getParent() != pOwner )
                continue;
            const Component* pMesh = pObject->getComponents()[0];
            for ( uint32 keyIndex = 0; keyIndex < kMeshKeyCount; ++keyIndex )
            {
                arrText[keyIndex] = PropertySerializer::formatPropertyText( *arrMeshProp[keyIndex], ObjectAddress{ pMesh }, context );
            }
            // 묶은 인스턴스는 정적 그리기만 싣는다 — 움직이는 메시 · 사용자 값(인스턴스마다 다른 셰이더 값)은 그대로 둔다.
            if ( arrText[kStatic] != "true" || arrText[kCustomData0] != zeroDataText || arrText[kCustomData1] != zeroDataText )
                continue;
            const uint64                ownerFileID = bAnchorMember ? node._instanceAnchorFileID : 0;
            const PrimitiveRenderFlags& renderFlags = *static_cast<const PrimitiveRenderFlags*>( pRenderFlagsProp->getRawPtr( pMesh ) ); // 형식은 위에서 맞췄다
            PackGroup*                  pGroup      = nullptr;
            for ( PackGroup& group : listGroup )
            {
                const bool bSame = group._ownerFileID == ownerFileID && group._listDataLayer == node._listDataLayer && group._meshText == arrText[kMesh] && group._materialText == arrText[kMaterial] &&
                                   group._sectionText == arrText[kSection] && group._renderFlags == renderFlags;
                pGroup = pGroup == nullptr && bSame ? &group : pGroup;
            }
            if ( pGroup == nullptr )
                pGroup = &listGroup.emplace_back( PackGroup{ ownerFileID, node._listDataLayer, arrText[kMesh], arrText[kMaterial], arrText[kSection], renderFlags, {} } );
            pGroup->_listTransformText.push_back( arrText[kPosition] );
            pGroup->_listTransformText.push_back( arrText[kRotation] );
            pGroup->_listTransformText.push_back( arrText[kScale] );
            uniquePackedFileID.insert( node._fileID );
        }
        if ( listGroup.empty() )
            return true;

        // 묶은 엔티티 하나 — 인스턴스 메시 컴포넌트 하나를 가진 오브젝트. 앵커 멤버면 앵커 범위의 넓은 id(내부 파일 id 와 겹치지 않는 높은 자리)로 앵커에 붙는다.
        constexpr uint64                       kPackedInnerIDBase = uint64{ 1 } << 62;
        uint64                                 nextTopFileID      = SceneDocument::computeMaxFileID( inoutDoc._listSceneObjectNode ) + 1;
        vector<SceneDocument::SceneObjectNode> listPacked;
        for ( size_t groupIndex = 0; groupIndex < listGroup.size(); ++groupIndex )
        {
            const PackGroup& group = listGroup[groupIndex];
            string_view      anchorName;
            bool             bHasAnchor = false;
            for ( const SceneDocument::SceneObjectNode& anchor : inoutDoc._listSceneObjectNode )
            {
                if ( group._ownerFileID != 0 && anchor._fileID == group._ownerFileID )
                {
                    anchorName = anchor._name;
                    bHasAnchor = true;
                }
            }
            StringBuilder<constant::buffer::kMax256> nodeName;
            if ( bHasAnchor )
                nodeName.appendFormat( "%#/", anchorName );
            nodeName.appendFormat( "Packed%#", static_cast<uint64>( groupIndex ) );
            SceneDocument::SceneObjectNode node{};
            node._name                 = string( nodeName.view() );
            node._fileID               = group._ownerFileID != 0 ? ( SceneDocument::computeInstanceIDScope( group._ownerFileID ) ^ ( kPackedInnerIDBase + groupIndex ) ) : nextTopFileID++;
            node._instanceAnchorFileID = group._ownerFileID;
            node._listDataLayer        = group._listDataLayer;

            XMLDocument state;
            XMLNode     root = state.appendRoot( "GameObject" );
            root.setAttribute( "_schemaVersion", "0" );
            root.setAttribute( "_name", string_view( node._name ) );
            root.setAttribute( "_bActive", "true" );
            XMLNode component = root.appendChild( "_listComponent" ).appendChild( SceneMeshTypeNames::kInstancedMesh );
            component.setAttribute( "_meshID", string_view( group._meshText ) );
            component.setAttribute( "_materialPath", string_view( group._materialText ) );
            component.setAttribute( "_sectionName", string_view( group._sectionText ) );
            const XMLNode renderFlags = component.appendChild( "_renderFlags" );
            for ( const PropertyInfo& flagProp : pRenderFlagsType->getPropertiesWithBase() )
            {
                const string flagText = PropertySerializer::formatPropertyText( flagProp, ObjectAddress{ &group._renderFlags }, context );
                renderFlags.setAttribute( flagProp._name.c_str(), string_view( flagText ) );
            }
            const XMLNode listInstance = component.appendChild( "_listInstance" );
            for ( size_t textIndex = 0; textIndex + 2 < group._listTransformText.size(); textIndex += 3 )
            {
                const XMLNode instance = listInstance.appendChild( SceneMeshTypeNames::kInstanceTransform );
                instance.setAttribute( "_position", string_view( group._listTransformText[textIndex] ) );
                instance.setAttribute( "_rotation", string_view( group._listTransformText[textIndex + 1] ) );
                instance.setAttribute( "_scale", string_view( group._listTransformText[textIndex + 2] ) );
            }
            node._embeddedXML = root.toString();
            listPacked.push_back( std::move( node ) );
        }

        vector<SceneDocument::SceneObjectNode> listKept;
        listKept.reserve( inoutDoc._listSceneObjectNode.size() + listPacked.size() );
        for ( SceneDocument::SceneObjectNode& node : inoutDoc._listSceneObjectNode )
        {
            if ( uniquePackedFileID.count( node._fileID ) == 0 )
                listKept.push_back( std::move( node ) );
        }
        for ( SceneDocument::SceneObjectNode& node : listPacked )
        {
            listKept.push_back( std::move( node ) );
        }
        inoutDoc._listSceneObjectNode = std::move( listKept );
        SW_LOG_INFO_ID( "SceneCooker.PackedStaticMeshes", "Scene cook: '%#' packed %# static mesh entities into %# instanced meshes", scenePath, static_cast<uint32>( uniquePackedFileID.size() ),
                        static_cast<uint32>( listPacked.size() ) );
        return true;
    }

    CookJobDesc SceneCooker::makePreloadCookJobDesc( const uint64 reflectionDigest )
    {
        CookJobDesc desc;
        desc._cookerName   = "ScenePreload";
        desc._codeDigest   = CookCodeDigest::find( "ScenePreload" );
        desc._target       = "Any";
        desc._settingsHash = reflectionDigest; // 어느 칸이 경로인지 · 파일에 없는 칸의 기본값은 타입 표가 정한다 — 입력 파일만으로는 모른다
        return desc;
    }

    CookJobDesc SceneCooker::makeHLODMeshCookJobDesc( const uint64 reflectionDigest )
    {
        CookJobDesc desc;
        desc._cookerName   = "SceneHLODMesh";
        desc._codeDigest   = CookCodeDigest::find( "SceneHLODMesh" );
        desc._target       = "Any";
        desc._settingsHash = reflectionDigest; // 대리를 짓는 씬의 값이 타입 표에서 온다(씬 쿠킹과 같다)
        return desc;
    }

    bool SceneCooker::isEditorOnlyScene( string_view relativePath )
    {
        return StringUtil::startsWith( relativePath, "editor/", true ) || relativePath.find( "/automation/editor/" ) != string_view::npos;
    }

    CookJobDesc SceneCooker::makeCookJobDesc( const uint64 reflectionDigest )
    {
        CookJobDesc desc;
        desc._cookerName = "Scene";
        desc._codeDigest = CookCodeDigest::find( "Scene" );
        desc._target     = "Any";
        // 쿠킹된 상태는 리플렉션 표로 쓴다 — 타입 · 프로퍼티가 바뀌면 같은 XML 이라도 다시 베이크한다.
        desc._settingsHash = reflectionDigest;
        return desc;
    }

} // namespace sw
