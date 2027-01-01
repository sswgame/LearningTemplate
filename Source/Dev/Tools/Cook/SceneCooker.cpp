#include "pch.h"

#include "Dev/Tools/Cook/SceneCooker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"
#include "Dev/Tools/Cook/IShaderCookProvider.h"
#include "Dev/Tools/Cook/Interface/SceneCookProcessor.h"
#include "Dev/Tools/Cook/SceneHLODMeshCooker.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/View/PrimitiveRenderFlags.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/Rendering/Visual/LightShadowSettings.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/ScenePreloadList.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kSceneCookerField{};
        template <>
        constexpr PrivateField<&PostProcessVolumeComponent::_values> kSceneCookerField<struct PostProcessVolumeValues>{};
        template <>
        constexpr PrivateField<&MissingComponent::_originalTypeName> kSceneCookerField<struct OriginalTypeName>{};

        /**
         * @brief 씬 하나의 원본 읽기와 곁 출력용 짓기를 그 씬을 굽는 작업들(씬 · 프리로드 목록 · HLOD 메시 · 쿠킹 변환 곁 출력)이 나눠 쓰는 묶음입니다.
         *        작업마다 같은 파일을 다시 읽고 변환마다 같은 씬을 다시 짓던 것을 씬마다 한 번으로 줄인다.
         * @details 처음 부르는 작업 안에서 읽는다(캐시가 맞으면 아무도 안 불러 읽지 않는다). 읽다가 기록된 입력은 안쪽 작업으로 받아 두었다가 부르는 작업마다 다시 기록한다
         *          (`LocalizationSourceCache` 와 같다) — 첫 작업만 입력을 가지면 나머지 작업은 씬 · 프리팹이 바뀌어도 다시 굽지 않는다. 문서는 고치는 작업이 있어 복사해 준다.
         */
        struct SceneSourceCache
        {
            SceneDocument     _doc{};
            vector<CookInput> _listDocInput{};

            SceneDocument     _transformDoc{}; ///< 묶은 문서. 곁 출력의 오브젝트가 이것으로 지어졌다
            unique_ptr<Scene> _pTransformScene{};
            vector<CookInput> _listTransformInput{};
            bool              _bDocTried{ false };
            bool              _bDocRead{ false };
            CookOutputResult  _transformResult{ CookOutputResult::Failed };
            bool              _bTransformTried{ false };

            /**
             * @brief 훑은 씬 원본 @p scenePath 를 @p outDoc 에 받습니다(처음 한 번만 디스크에서 읽는다). 못 읽으면 오류를 남기고 false 입니다.
             * @details 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다). @p desc 는 부르는 작업의 값이다.
             */
            [[nodiscard]] bool copyDocument( const CookJobDesc& desc, const AbsolutePath& scenePath, SceneDocument& outDoc )
            {
                if ( _bDocTried == false )
                {
                    _bDocTried = true;
                    CookJob readJob{ desc }; // 안쪽 작업이라 읽기가 지금 작업에도 기록된다
                    _bDocRead = _doc.loadFromFile( scenePath );
                    if ( _bDocRead == false )
                        SW_LOG_ERROR_ID( "SceneCooker.SceneNotRead", "Scene cook: '%#' 를 읽지 못했다", scenePath.str() );
                    _listDocInput = readJob.getInputs();
                }
                CookJob::replayInputs( _listDocInput );
                if ( _bDocRead == false )
                    return false;
                outDoc = _doc;
                return true;
            }

            /** @brief 쿠킹 변환 @p transform 의 곁 출력을 @p outputPath 에 씁니다(쿠킹 작업 @p desc 안에서 부른다). 씬 쿠킹과 같은 길(묶기 → 짓기 → 씬 오브젝트 모으기)이고 쓰기 함수는 읽기만 한다. */
            CookOutputResult writeTransform( const SceneEngineSubsystems& services, const CookJobDesc& desc, const SceneCookProcessor& transform, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
            {
                if ( _bTransformTried == false )
                {
                    _bTransformTried = true;
                    CookJob buildJob{ desc };
                    _transformResult    = makeTransformScene( services, desc, scenePath );
                    _listTransformInput = buildJob.getInputs();
                }
                CookJob::replayInputs( _listTransformInput );
                if ( _transformResult != CookOutputResult::Written )
                    return _transformResult;
                vector<SceneCookObject> listObject;
                SceneCookProcessor::collectGameObjects( *_pTransformScene, _transformDoc, listObject );
                return transform._pWrite( listObject, outputPath );
            }

        private:
            /** @brief 곁 출력용 씬을 짓습니다. 짓기까지 마치면 `Written`, 에디터 전용 씬은 `Skipped`, 실패는 `Failed`(까닭은 남겼다)입니다. */
            CookOutputResult makeTransformScene( const SceneEngineSubsystems& services, const CookJobDesc& desc, const AbsolutePath& scenePath )
            {
                if ( copyDocument( desc, scenePath, _transformDoc ) == false )
                    return CookOutputResult::Failed;
                if ( _transformDoc._sceneSettings._bEditorOnly )
                    return CookOutputResult::Skipped;
                if ( SceneCooker::packStaticMeshes( services, _transformDoc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                _pTransformScene = make_unique<Scene>( "SceneCooker.TransformOutput", services );
                if ( _pTransformScene->instantiateAllDataLayers( _transformDoc ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.TransformOutputNotBuilt", "Scene cook transform could not build '%#'.", scenePath.str() );
                    return CookOutputResult::Failed;
                }
                return CookOutputResult::Written;
            }
        };

        struct SceneCookerInternal
        {
            /**
             * @brief 쿠킹 전에 올라와 있어야 하는 쿠킹 변환입니다(엔진 Dev 폴더 · GameFrameworkDev 의 정적 등록). 정적 링크 구성은 등록자 오브젝트를 통째로 링크하지만
             *        (`sw_link_whole_archive_internal` — Engine · 모듈 목록), 빠지면 길 · 물이 굽히지 않은 채 배포에 실려 실행 때 NotBaked 로 멈춘다. 쿠킹에서 먼저 멈춘다.
             */
            static constexpr CookerID kArrRequiredTransform[] = { CookerID::SceneSplineRoad, CookerID::SceneSplineRoadCollision, CookerID::SceneTerrainLayers, CookerID::SceneWaterSurface };

            /** @brief 파일 id → 산 오브젝트 표에서 @p fileID 의 오브젝트입니다. 없으면 nullptr 입니다. */
            static GameObject* findObject( const unordered_map<uint64, GameObject*>& mapObjectByFileID, uint64 fileID )
            {
                const auto objectIt = mapObjectByFileID.find( fileID );
                return objectIt != mapObjectByFileID.end() ? objectIt->second : nullptr;
            }

            /** @brief 오브젝트의 상태를 파일 id 로 적은 XML 입니다. 쿠킹 전 · 쿠킹된 뒤의 상태를 비교하는 기준입니다. */
            [[nodiscard]] static expected<string> makeStateText( Scene& scene, const GameObject* pObject )
            {
                ObjectSavedIDMap mapSavedID;
                scene.collectSavedIDMap( mapSavedID );
                ObjectSaveParams params{ SerializePurpose::Authoring };
                params._pMapSavedID = &mapSavedID;
                return ObjectStateSerializer::save( pObject, SerializeFormat::XML, params );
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
                                         kSceneCookerField<OriginalTypeName>.read( *static_cast<const MissingComponent*>( pComp ) ).c_str() );
                        ++missingCount;
                    }
                }
                return missingCount;
            }

            /** @brief @p listLayerSet 이 @p listTargetLayer 를 모두 품으면 true 입니다. */
            static bool containsLayers( const vector<string>& listLayerSet, const vector<string>& listTargetLayer )
            {
                return VectorUtil::allOf( listTargetLayer, [&listLayerSet]( const string& layer )
                { return VectorUtil::contains( listLayerSet, layer ); } );
            }

            /**
             * @brief 데이터 레이어를 넘는 참조를 찾습니다. 대상의 레이어가 가리키는 쪽의 레이어에 모두 들어 있어야 한다 — 그래야 가리키는 쪽이 오를 때 대상이 늘 올라 있다. 셀을 넘는 참조와 같은 규칙이다.
             * @return 위반이 있으면 씬 오브젝트마다 오류를 남기고 false 입니다. @p placement 는 @p doc 을 모든 레이어로 지은 씬입니다.
             */
            [[nodiscard]] static bool validateDataLayerReferences( Scene& placement, const SceneDocument& doc, string_view scenePath )
            {
                unordered_map<uint64, const SceneDocument::GameObjectNode*> mapNodeByFileID;
                for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._listGameObjectNode )
                {
                    mapNodeByFileID.emplace( gameObjectNode._fileID, &gameObjectNode );
                }
                bool                               bValid = true;
                unordered_map<uint64, GameObject*> mapObjectByFileID;
                forEachReference( placement, doc, mapObjectByFileID, [&]( const SceneDocument::GameObjectNode& gameObjectNode, uint64 targetFileID )
                {
                    const auto targetIt = mapNodeByFileID.find( targetFileID );
                    if ( targetIt == mapNodeByFileID.end() || containsLayers( gameObjectNode._listDataLayer, targetIt->second->_listDataLayer ) )
                        return;
                    SW_LOG_ERROR_ID( "SceneCooker.DataLayerCrossReference", "Scene cook: '%#' - entity '%#' refers to '%#' on a data layer it is not on; put the referrer on that layer too or move the target", scenePath, gameObjectNode._name, targetIt->second->_name );
                    bValid = false;
                } );
                return bValid;
            }

            /**
             * @brief @p doc 의 씬 오브젝트마다, 그 오브젝트가 가리키는 씬 오브젝트(파일 id)를 @p onReference 에 넘깁니다. @p scene 은 @p doc 으로 지은 씬이고 @p outMapObjectByFileID 에 파일 id → 산 오브젝트를 돌려줍니다.
             * @details 레이어 · 셀 · 묶기가 같은 참조 읽기를 쓴다(저장 id → 파일 id 변환 포함). 참조만 모으고 상태는 쓰지 않는다.
             */
            template <typename TOnReference>
            static void forEachReference( Scene& scene, const SceneDocument& doc, unordered_map<uint64, GameObject*>& outMapObjectByFileID, const TOnReference& onReference )
            {
                scene.collectObjectsByFileID( outMapObjectByFileID );
                ObjectSavedIDMap mapSavedID;
                scene.collectSavedIDMap( mapSavedID );
                vector<uint64> listReferencedID;
                for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
                {
                    GameObject* const pObject = findObject( outMapObjectByFileID, node._fileID );
                    if ( pObject == nullptr )
                        continue;
                    listReferencedID.clear();
                    (void)ObjectStateSerializer::collectReferencedIDs( pObject, &mapSavedID, listReferencedID ); // 참조만 모은다
                    for ( const uint64 referencedObjectID : listReferencedID )
                    {
                        const auto targetIt = mapSavedID.find( referencedObjectID );
                        if ( targetIt != mapSavedID.end() )
                            onReference( node, targetIt->second );
                    }
                }
            }

            /**
             * @brief @p placement(@p doc 을 모든 레이어로 지은 씬)가 쓰는 렌더 기능(`SceneCooker::collectRenderFeatures`)을 @p featureCheck 로 대조합니다.
             */
            [[nodiscard]] static bool validateRenderFeatures( Scene& placement, const CookSourceFile& source, const ShippedRenderFeatureCheck& featureCheck )
            {
                if ( placement.getObjectManager() == nullptr )
                    return false;
                vector<RenderPipelineFeature> listFeature;
                SceneCooker::collectRenderFeatures( *placement.getObjectManager(), listFeature );
                return featureCheck.validate( source.getPath().str(), listFeature );
            }

            /**
             * @brief 쿠킹한 씬 @p doc 의 레이어를 넘는 참조와 배포 계열이 그리지 못하는 렌더 기능을 대조합니다. 둘 다 같은 문서를 모든 레이어로 짓는 씬 하나를 쓴다.
             * @return 해당하는 대조가 없으면 씬을 짓지 않고 true 입니다. 위반 · 짓기 실패는 false 입니다.
             */
            [[nodiscard]] static bool validatePlacement( const SceneEngineSubsystems& services, const SceneDocument& doc, const CookSourceFile& source, const ShippedRenderFeatureCheck& featureCheck )
            {
                const bool bCheckLayers   = ContainerUtil::containsIf( doc._listGameObjectNode, []( const SceneDocument::GameObjectNode& gameObjectNode )
                { return gameObjectNode._listDataLayer.empty() == false; } );
                const bool bCheckFeatures = featureCheck.shouldCheck( source.getAssetID() );
                if ( bCheckLayers == false && bCheckFeatures == false )
                    return true;
                Scene placement{ "SceneCooker.Placement", services };
                if ( placement.instantiateAllDataLayers( doc ) == false ) // 끈 레이어도 실행 중에 켤 수 있다
                    return false;
                // 레이어를 넘는 참조도 쿠킹 실패다 — 레이어를 끈 채 오른 쪽의 참조가 조용히 끊긴다.
                if ( bCheckLayers && validateDataLayerReferences( placement, doc, source.getPath().str() ) == false )
                    return false;
                // 배포 계열이 그리지 못하는 씬 기능(모바일의 볼륨 안개 …)도 쿠킹 실패다 — 런타임은 평범한 하늘 · 안개로 조용히 바꿔 그린다.
                return bCheckFeatures == false || validateRenderFeatures( placement, source, featureCheck );
            }

            /** @brief 씬 하나를 쿠킹해 @p outputPath 에 씁니다. 작업 범위 안에서 부릅니다 — 씬 · 프리팹 · 그 밖의 읽기가 모두 입력이 된다. */
            static CookOutputResult cookScene( const SceneEngineSubsystems& services, const CookJobDesc& desc, SceneSourceCache& mount, const CookSourceFile& source, const AbsolutePath& outputPath,
                                               const ShippedRenderFeatureCheck& featureCheck )
            {
                const AbsolutePath& scenePath     = source.getPath();
                const string&       relativeScene = source.getAssetID();
                SceneDocument       doc{};
                if ( mount.copyDocument( desc, scenePath, doc ) == false )
                    return CookOutputResult::Failed;
                // 에디터만 여는 씬은 짓지 않는다(`SceneSettings::_bEditorOnly`). 건너뛴 출력은 요청이 아니라 옛 쿠킹본이 치워지고, 프리로드 · HLOD 도 뒤따르지 않는다.
                if ( doc._sceneSettings._bEditorOnly )
                    return CookOutputResult::Skipped;

                // Packed Level: 묶는 씬을 넣은 앵커의 정적 메시를 인스턴스 메시로 바꾼다(에디터는 원본을 편집한다). 바뀐 씬 오브젝트도 아래에서 바이너리 상태로 쿠킹된다.
                if ( SceneCooker::packStaticMeshes( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                // 쿠킹 전에 "상태가 있는 씬 오브젝트" 수를 세 둔다. 쿠킹하고 나면 XML 이 비워져 셀 수 없다.
                uint32 statefulCount{ 0 };
                for ( const SceneDocument::GameObjectNode& gameObjectNode : doc._listGameObjectNode )
                {
                    if ( gameObjectNode._embeddedXML.empty() == false )
                        ++statefulCount;
                }

                uint32                 missingComponentCount{ 0 };
                const optional<uint32> cookedResult = SceneCooker::cookGameObjectState( services, doc, AssetCookPath::toCookedPath( relativeScene ), &missingComponentCount );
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
                    SW_LOG_WARNING_ID( "SceneCooker.GameObjectsCouldNot", "Scene '%#': %# of %# entities could not be cooked to binary state - they keep XML.", scenePath.str(), statefulCount - cookedCount,
                                       statefulCount );
                }
                if ( validatePlacement( services, doc, source, featureCheck ) == false )
                    return CookOutputResult::Failed;
                // 스트리밍하는 씬은 씬 오브젝트를 셀로 나눈다. 셀을 넘는 참조가 있으면 쿠킹 실패다 — 런타임에 조용히 끊기는 참조를 싣지 않는다.
                if ( SceneCellSplitter::split( services, doc, scenePath.str() ) == false )
                    return CookOutputResult::Failed;
                // 합친 HLOD 대리는 옆에 굽는 메시(`cookHLODMesh`)의 구간을 그린다 — 실행 때 합치지 않는다.
                if ( SceneHLODMeshCooker::replaceMergedProxies( doc, SceneHLODMeshCooker::makeMeshPath( AssetCookPath::toCookedPath( relativeScene ) ) ).has_value() == false )
                    return CookOutputResult::Failed;
                // 쿠킹본은 펼친 결과만 싣는다 — 런타임의 짓는 길이 하나다.
                doc.stripAuthoringInstanceData();
                if ( doc.save( outputPath, SerializeFormat::Binary ) == false )
                {
                    SW_LOG_ERROR_ID( "SceneCooker.SceneCookFailedWrite", "Scene cook failed to write '%#'.", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "SceneCooker.CookedEntitiesBinaryState", "Cooked '%#' -> '%#' (%# entities, %# as binary state)", scenePath.str(), outputPath.str(), static_cast<uint32>( doc.computeTotalGameObjectCount() ),
                                cookedCount );
                return CookOutputResult::Written;
            }

            /**
             * @brief 씬 하나의 합친 HLOD 대리를 메시 하나로 구워 @p outputPath 에 씁니다(`SceneHLODMeshCooker`). 합칠 대리가 없는 씬은 건너뜁니다.
             * @details 대리를 만드는 길은 씬 쿠킹과 같다(묶기 → 셀 나누기) — 입력은 씬이 지어지며 읽은 것과 부품 메시다. 부품 메시를 고치면 이 파일만 다시 굽는다.
             */
            static CookOutputResult cookHLODMesh( const SceneEngineSubsystems& services, const CookJobDesc& desc, SceneSourceCache& mount, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
            {
                SceneDocument doc{};
                if ( mount.copyDocument( desc, scenePath, doc ) == false )
                    return CookOutputResult::Failed;
                // 합치기는 펼친 월드 설정이 정한다(부모 씬에서 물려받은 값 포함). 끈 씬은 세우지 않는다.
                if ( doc._sceneSettings._hlodMergeMaxInstanceCount == 0 )
                    return CookOutputResult::Skipped;
                MeshAssetData data{};
                const bool    bMeshBuilt = SceneCooker::packStaticMeshes( services, doc, scenePath.str() ) && SceneCellSplitter::split( services, doc, scenePath.str() ) &&
                                           SceneHLODMeshCooker::buildMesh( services, doc, scenePath.str(), data );
                if ( bMeshBuilt == false )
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
            static CookOutputResult cookPreloadList( const SceneIterationKey& key, const SceneEngineSubsystems& services, const CookJobDesc& desc, SceneSourceCache& mount, const AbsolutePath& scenePath,
                                                     const AbsolutePath& outputPath )
            {
                SceneDocument doc{};
                if ( mount.copyDocument( desc, scenePath, doc ) == false )
                    return CookOutputResult::Failed;
                Scene source{ "ScenePreload.Source", services };
                if ( source.instantiateAllDataLayers( doc ) == false ) // 끈 레이어의 에셋도 쿠킹본이 켜면 쓴다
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

    optional<uint32> SceneCooker::cookGameObjectState( const SceneEngineSubsystems& services, SceneDocument& inoutDoc, string_view cookedScenePath, uint32* pOutMissingComponentCount )
    {
        if ( pOutMissingComponentCount != nullptr )
            *pOutMissingComponentCount = 0;
        if ( services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookNotCooked", "Scene cook: '%#' is not cooked - the engine services have no type registry", inoutDoc._name );
            return nullopt;
        }
        // 런타임이 읽는 그대로 짓고 쿠킹한다. 씬 오브젝트를 하나씩 따로 읽으면 부모가 문서에서 뒤에 있는 자식이 부모를 찾지 못하고 저장이
        // 그 연결을 지운다(배포본에서 자식이 루트가 된다). 그래서 문서 전체를 `Scene::instantiate`(프리팹 스폰 · 묶음 부착까지 런타임과
        // 같은 길)로 짓고, 쿠킹된 문서를 다시 지어 씬 오브젝트마다 상태 전체를 비교한다(컴포넌트 타입 목록만 보면 값이 어긋나도 통과한다).
        // 씬 오브젝트는 파일 id 로 찾는다 — 쿠킹된 상태의 부착도 파일 id 로만 부모를 가리킨다. id 없는 씬 오브젝트는 읽는 쪽이 받지 않는 문서다.
        for ( const SceneDocument::GameObjectNode& gameObjectNode : inoutDoc._listGameObjectNode )
        {
            if ( gameObjectNode._fileID == 0 )
            {
                SW_LOG_ERROR_ID( "SceneCooker.SceneCookGameObjectNo", "Scene cook: entity '%#' of '%#' has no id - nothing is cooked", gameObjectNode._name, inoutDoc._name );
                return nullopt;
            }
        }

        // 쿠킹 전용 씬이다. 실제 씬 매니저의 것을 쓰면 쿠킹하는 동안 만든 임시 오브젝트가 실제 씬에 남는다.
        Scene source{ "SceneCooker.Source", services };
        if ( source.instantiateAllDataLayers( inoutDoc ) == false ) // 끈 레이어의 씬 오브젝트도 굽는다
            return nullopt;                                         // 짓기가 까닭을 남겼다 — 0 이면 XML 그대로 쓰여 배포본이 그 씬을 열지 못한다
        // 프리팹을 찾지 못했거나 상태를 얹지 못한(읽기 오류 · 겹친 컴포넌트 지역 id) 씬 오브젝트가 있으면 굽지 않는다. 상태를 얹지 못한 오브젝트는 컴포넌트 없이 서 있어,
        // 그대로 구우면 빈 상태가 아래 왕복 검증을 지나 원문 대신 실린다. 스트리밍 셀 나누기 · 정적 메시 묶기와 같은 판정이다.
        const uint32 unresolvedCount = static_cast<uint32>( source.getUnresolvedGameObjectCount() );
        if ( unresolvedCount > 0 )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookEntitiesUnresolved", "씬 쿠킹: '%#' 에 프리팹을 찾지 못했거나 상태를 얹지 못한 씬 오브젝트가 %# 개 있다 - 굽지 않는다(까닭은 짓기가 남겼다)",
                             inoutDoc._name, unresolvedCount );
            return nullopt;
        }
        const uint32 missingComponentCount = SceneCookerInternal::reportMissingComponents( DevSceneIterationAccess::getKey(), source );
        if ( pOutMissingComponentCount != nullptr )
            *pOutMissingComponentCount = missingComponentCount;
        // 쿠킹 변환(구운 길 메시 …)은 산 오브젝트를 고친다. 프리팹 인스턴스 · 중첩 씬 멤버도 덮어쓰기까지 얹힌 오브젝트라 문서 글과 같은 길로 잡히고,
        // 고친 값은 아래 바이너리 상태에 실려 왕복 검증을 받는다.
        vector<SceneCookObject> listCookObject;
        SceneCookProcessor::collectGameObjects( source, inoutDoc, listCookObject );
        if ( SceneCookProcessor::applyToObjects( listCookObject, cookedScenePath ) == false )
            return nullopt;
        unordered_map<uint64, GameObject*> mapSourceByFileID;
        source.collectObjectsByFileID( mapSourceByFileID );

        ObjectSavedIDMap mapSourceSavedID;
        source.collectSavedIDMap( mapSourceSavedID );
        ObjectSaveParams saveParams{ SerializePurpose::Authoring };
        saveParams._pMapSavedID   = &mapSourceSavedID;
        saveParams._bSchemaLayout = SW_TRUE; // 쿠킹 키가 리플렉션 지문을 들어(`cookAllScenes` 의 `CookJobDesc::make`) 배치가 바뀌면 다시 굽는다

        SceneDocument cooked = inoutDoc;
        for ( SceneDocument::GameObjectNode& gameObjectNode : cooked._listGameObjectNode )
        {
            if ( gameObjectNode._embeddedXML.empty() )
                continue;
            GameObject* pSource = SceneCookerInternal::findObject( mapSourceByFileID, gameObjectNode._fileID );
            if ( pSource == nullptr )
                continue;
            vector<uint8> stateBytes;
            if ( ObjectStateSerializer::save( pSource, stateBytes, saveParams ) && stateBytes.empty() == false )
            {
                gameObjectNode._embeddedStateBytes = std::move( stateBytes );
                gameObjectNode._embeddedXML.clear();
            }
        }

        // 쿠킹된 것을 다시 지어 본다. 모르는 컴포넌트 타입 · 값이 바뀌는 필드 · 부모를 잃는 부착이 있으면 그 씬 오브젝트의 상태가 어긋나고, 그
        // 씬 오브젝트는 XML 로 남는다. 쿠킹이 조용히 무언가를 떨어뜨리지 않는다.
        Scene verify{ "SceneCooker.Verify", services };
        if ( verify.instantiateAllDataLayers( cooked ) == false )
            return nullopt;
        unordered_map<uint64, GameObject*> mapVerifyByFileID;
        verify.collectObjectsByFileID( mapVerifyByFileID );

        uint32 cookedCount{ 0 };
        for ( size_t gameObjectIndex = 0; gameObjectIndex < inoutDoc._listGameObjectNode.size(); ++gameObjectIndex )
        {
            SceneDocument::GameObjectNode&       gameObjectNode = inoutDoc._listGameObjectNode[gameObjectIndex];
            const SceneDocument::GameObjectNode& cookedState    = cooked._listGameObjectNode[gameObjectIndex];
            if ( cookedState._embeddedStateBytes.empty() )
            {
                if ( gameObjectNode._embeddedXML.empty() == false )
                    SW_LOG_WARNING_ID( "SceneCooker.GameObjectCouldNotCooked", "Entity '%#' could not be cooked to binary state - keeping XML.", gameObjectNode._name );
                continue;
            }
            const GameObject* pSource = SceneCookerInternal::findObject( mapSourceByFileID, gameObjectNode._fileID );
            const GameObject* pVerify = SceneCookerInternal::findObject( mapVerifyByFileID, gameObjectNode._fileID );
            // 어느 쪽이든 글로 쓰지 못하면 같다고 볼 수 없다 — XML 을 둔다.
            const expected<string> sourceState    = pSource != nullptr ? SceneCookerInternal::makeStateText( source, pSource ) : expected<string>{ unexpected( Error{ Error::Type::NotFound, "no source entity" } ) };
            const expected<string> verifyState    = pVerify != nullptr ? SceneCookerInternal::makeStateText( verify, pVerify ) : expected<string>{ unexpected( Error{ Error::Type::NotFound, "no cooked entity" } ) };
            const bool             bStateMismatch = sourceState.has_value() == false || verifyState.has_value() == false || *sourceState != *verifyState;
            if ( bStateMismatch )
            {
                SW_LOG_WARNING_ID( "SceneCooker.GameObjectChangesWhenCooked", "Entity '%#' changes when its cooked state is read back - keeping XML.", gameObjectNode._name );
                continue;
            }

            gameObjectNode._embeddedStateBytes = cookedState._embeddedStateBytes;
            // 둘 다 실으면 파일만 커진다. 바이너리가 기준이 된 순간 XML 은 뺀다. 인스턴스 덮어쓰기도 이미 얹힌 값이다.
            gameObjectNode._embeddedXML.clear();
            gameObjectNode._listInstanceOverrideXML.clear();
            ++cookedCount;
        }

        return cookedCount;
    }

    CookStageResult SceneCooker::cookAllScenes( const CookStageContext& context )
    {
        const SceneEngineSubsystems&     services         = context._sceneServices;
        const AbsolutePath&              cookedDir        = context._cookedDir;
        const CookCache&                 cookCache        = context._cookCache;
        const uint64                     reflectionDigest = context._reflectionDigest;
        const ShippedRenderFeatureCheck& featureCheck     = context._featureCheck;
        CookStageResult                  stage;
        // 쿠킹하는 것은 씬을 짓는 일이다 — 모든 타입 공급자가 등록을 끝낸 뒤(기동 단계 `ModuleLoadStage`)라야 컴포넌트가 제 타입으로 지어진다.
        if ( services._pTypeRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookNoType", "Scene cook has no type registry in the engine services - nothing is cooked" );
            ++stage._failedCount;
            return stage;
        }
        const TypeRegistry& registry = *services._pTypeRegistry;
        if ( registry.isEveryModuleTypeRegistered() == false )
        {
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookRanBefore", "Scene cook ran before every module registered its types - nothing is cooked (cook after the ModuleLoadStage startup step)" );
            ++stage._failedCount;
            return stage;
        }

        for ( const CookerID transform : SceneCookerInternal::kArrRequiredTransform )
        {
            const utf8* const pTransformName = CookCodeDigest::getName( transform );
            if ( SceneCookProcessorRegistry::find( pTransformName ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "SceneCooker.SceneCookProcessorMissing", "Scene cook: the cook transform '%#' is not registered (its development module or Dev folder was not linked) - nothing is cooked",
                             pTransformName );
            ++stage._failedCount;
        }
        if ( stage._failedCount > 0 )
            return stage;

        // 쿠킹된 상태는 리플렉션 표로 쓴다 — 타입 · 프로퍼티가 바뀌면 같은 XML 이라도 다시 베이크한다.
        const CookJobDesc desc = CookJobDesc::make( CookerID::Scene, reflectionDigest );
        // 프리로드 목록 · HLOD 메시는 씬 작업과 따로 도는 작업이라 키가 따로다. 어느 칸이 경로인지 · 기본값 · 대리를 짓는 값은 타입 표가 정한다(입력 파일만으로는 모른다).
        const CookJobDesc preloadDesc = CookJobDesc::make( CookerID::ScenePreload, reflectionDigest );
        const CookJobDesc meshDesc    = CookJobDesc::make( CookerID::SceneHLODMesh, reflectionDigest );

        // 다시 구운 씬의 시간 합과 가장 느린 씬(요약 로그). 씬은 차례로 굽는다 — 에셋 캐시와 결과가 프로세스 하나의 것이라, 나눈다면 언리얼 멀티프로세스 쿡처럼 프로세스를 가른다.
        int64               cookedNanoseconds  = 0;
        int64               slowestNanoseconds = 0;
        string              slowestScene;
        vector<string_view> listSourceSuffix;
        CookSourceRules::appendSourceSuffixes( SceneDocument::kAssetType, listSourceSuffix );
        const CookCache::PassResult pass = cookCache.cookEachSource( CookPassDesc{ context._contentRoot, cookedDir, listSourceSuffix }, [&]( const CookSourceFile& source, CookCache::PassResult& inoutPass )
        {
            const AbsolutePath& scenePath     = source.getPath();
            const string&       relativeScene = source.getAssetID();

            // 출력은 `<cookedDir>/<Resource 기준 상대 경로>` 에 같은 이름으로, 확장자만 .bin 이다.
            const string       outputID   = AssetCookPath::toCookedPath( relativeScene );
            const AbsolutePath outputPath = cookedDir.join( outputID );

            // 쿠킹 변환의 곁 출력(구운 길 메시 · 깎은 높이장 …)은 씬마다 작업 하나다. 씬 작업보다 먼저 돈다. 씬 작업의 검증 짓기가 쿠킹본이 가리키는 곁 출력을
            // 쿠킹 폴더에서 읽기 때문이다(`CookSession` 이 덮는 층). 그 읽기가 씬 작업의 입력이 되어 곁 출력이 바뀌면 씬도 다시 굽는다. 바꿀 것이 없는 씬은 건너뛴다.
            SceneSourceCache mount; // 이 씬을 굽는 작업들이 원본 읽기와 곁 출력용 짓기를 나눠 쓴다
            for ( const SceneCookProcessor* pTransform : SceneCookProcessor::getTransforms() )
            {
                const string       sideID     = pTransform->makeOutputID( outputID );
                const AbsolutePath sidePath   = cookedDir.join( sideID );
                const CookJobDesc  sideDesc   = CookJobDesc::make( pTransform->_cooker, reflectionDigest );
                const CookResult   sideResult = cookCache.cookFile( sideDesc, sideID, sidePath, [&]
                { return mount.writeTransform( services, sideDesc, *pTransform, scenePath, sidePath ); } );
                inoutPass.addSideOutput( sideResult );
            }

            CookJobDesc sceneDesc   = desc;
            sceneDesc._settingsHash = featureCheck.mixSettingsHash( desc._settingsHash, relativeScene );
            const Stopwatch  sceneStopwatch;
            const CookResult result = cookCache.cookFile( sceneDesc, outputID, outputPath, [&]
            { return SceneCookerInternal::cookScene( services, sceneDesc, mount, source, outputPath, featureCheck ); } );
            inoutPass.addOutput( result );
            const int64 sceneNanoseconds = sceneStopwatch.getElapsed().toNanoseconds();
            if ( result == CookResult::Cooked )
                cookedNanoseconds += sceneNanoseconds;
            if ( result == CookResult::Cooked && sceneNanoseconds > slowestNanoseconds )
            {
                slowestNanoseconds = sceneNanoseconds;
                slowestScene       = relativeScene;
            }

            // 쿠킹한 씬마다 프리로드 목록을 옆에 굽는다(레벨 전환이 `PreloadJob` 으로 연다). 씬 쿠킹이 실패했거나 건너뛴 씬은 목록도 없다.
            const bool bSceneWritten = result == CookResult::Cooked || result == CookResult::Reused;
            if ( bSceneWritten == false )
                return;
            const string       preloadID   = ScenePreloadList::makeListPath( outputID );
            const AbsolutePath preloadPath = cookedDir.join( preloadID );
            inoutPass.addSideOutput( cookCache.cookFile( preloadDesc, preloadID, preloadPath, [&]
            { return SceneCookerInternal::cookPreloadList( DevSceneIterationAccess::getKey(), services, preloadDesc, mount, scenePath, preloadPath ); } ) );

            const string       meshID   = SceneHLODMeshCooker::makeMeshPath( outputID );
            const AbsolutePath meshPath = cookedDir.join( meshID );
            inoutPass.addSideOutput( cookCache.cookFile( meshDesc, meshID, meshPath, [&]
            { return SceneCookerInternal::cookHLODMesh( services, meshDesc, mount, scenePath, meshPath ); } ) );
        } );

        stage._writtenCount = pass.report( "Scene cook", context._contentRoot, stage._failedCount );
        if ( pass._status != CookPassStatus::Ran )
            return stage;
        SW_LOG_INFO_ID( "SceneCooker.SceneCookTime", "Scene cook time: %# ms over %# cooked scenes, slowest %# ms ('%#')", cookedNanoseconds / constant::time::kNanosecondsPerMillisecond,
                        pass._stats._cookedCount, slowestNanoseconds / constant::time::kNanosecondsPerMillisecond, slowestScene );
        return stage;
    }

    SW_STATIC_REGISTRATION( CookStage, scenes, "scenes", 100, SW_TRUE, &SceneCooker::cookAllScenes );

    void SceneCooker::collectRenderFeatures( const GameObjectManager& manager, vector<RenderPipelineFeature>& outList )
    {
        const auto addFeature = [&outList]( RenderPipelineFeature feature )
        { VectorUtil::addUnique( outList, feature ); };
        // 새 씬 기능(그것을 그리는 패스가 계열마다 다를 수 있는 컴포넌트)은 여기 한 줄을 더하고 `RenderPipelineAsset::supportsFeature` · `RenderSettings::isFeatureScaledOff` 에 그 기능을 적는다.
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
            if ( pVolume->isOverridden( SW_PROPERTY_NAME( PostProcessSettings, _screenSpaceReflectionIntensity ) ) && kSceneCookerField<PostProcessVolumeValues>.read( *pVolume )._screenSpaceReflectionIntensity > 0.0f )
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

    ShippedRenderFeatureCheck::ShippedRenderFeatureCheck( vector<SceneRenderFeatureGap> listGap, const unordered_set<string>* pReachedAsset )
        : _listGap{ std::move( listGap ) }
        , _pReachedAsset{ pReachedAsset }
    {
    }

    bool ShippedRenderFeatureCheck::collectShipped( const unordered_set<string>* pReachedAsset )
    {
        _listGap.clear();
        _pReachedAsset = pReachedAsset;
        // 파이프라인 질의는 렌더러의 일이다. 렌더러를 짓지 않는 구성(전용 서버)은 그릴 파이프라인이 없어 자리도 없다(`IShaderCookProvider`).
        IShaderCookProvider* const pService = IShaderCookProvider::find();
        if ( pService == nullptr )
            return true;
        vector<ShippedRenderLayer> listLayer;
        return ShippedRenderLayer::collect( listLayer ) && pService->tryGetMissingRenderFeatures( listLayer, engine::EngineScopeUtil::getSubsystem<PackEngineSettings>()._listRequiredRenderFeature, _listGap );
    }

    bool ShippedRenderFeatureCheck::shouldCheck( string_view assetID ) const
    {
        return _listGap.empty() == false && ( _pReachedAsset == nullptr || ContainerUtil::contains( *_pReachedAsset, string( assetID ) ) );
    }

    uint64 ShippedRenderFeatureCheck::mixSettingsHash( uint64 settingsHash, string_view assetID ) const
    {
        if ( _listGap.empty() )
            return settingsHash; // 자리가 없으면(늘 그래야 한다) 키가 대조 전과 같다
        Hasher hasher;
        hasher.add( settingsHash );
        for ( const SceneRenderFeatureGap& gap : _listGap )
        {
            hasher.add( static_cast<uint64>( gap._feature ) + 1u );
        }
        return hasher.add( shouldCheck( assetID ) ? uint64{ 1 } : uint64{ 2 } ).finish();
    }

    bool ShippedRenderFeatureCheck::validate( string_view sourcePath, const vector<RenderPipelineFeature>& listFeature ) const
    {
        bool bValid = true;
        for ( const SceneRenderFeatureGap& gap : _listGap )
        {
            if ( VectorUtil::contains( listFeature, gap._feature ) == false )
                continue;
            SW_LOG_ERROR_ID( "SceneCooker.RenderFeatureNotDrawn",
                             "Cook: '%#' uses %# but the shipped pipeline '%#' (render layer '%#') has no pass for it - require the feature in the pack (*.gamesettings.xml _listRequiredRenderFeature), add the pass to that pipeline or turn the feature off in that layer (_render._skyClouds / _render._volumetricFog _bVolumetric, _render._bDepthOfField, _render._bMotionBlur); a screen effect with no layer switch (contact shadow, SSR) passes once the pipeline lists it in _listUnsupportedFeature",
                             sourcePath, EnumNameCache::getEnumName( gap._feature ), gap._pipelinePath, gap._layerName );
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
            if ( CookSourceRules::collectFilesToCook( contentRoot, { pSource->_extension }, listSource ) == false )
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
        for ( const SceneDocument::GameObjectNode& node : inoutDoc._listGameObjectNode )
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
        bool       bPropertiesKnown = true;
        const auto findMeshProperty = [pMeshType, &bPropertiesKnown]( const utf8* pKey )
        {
            const PropertyInfo* const pProperty = pMeshType->findProperty( hashed_string( pKey ) );
            bPropertiesKnown                    = bPropertiesKnown && pProperty != nullptr;
            return pProperty;
        };
        const PropertyInfo* const pMeshProp        = findMeshProperty( SceneMeshKeys::kMeshID );
        const PropertyInfo* const pMaterialProp    = findMeshProperty( SceneMeshKeys::kMaterialPath );
        const PropertyInfo* const pSectionProp     = findMeshProperty( SceneMeshKeys::kSectionName );
        const PropertyInfo* const pStaticProp      = findMeshProperty( SceneMeshKeys::kStatic );
        const PropertyInfo* const pCustomData0Prop = findMeshProperty( SceneMeshKeys::kCustomData0 );
        const PropertyInfo* const pCustomData1Prop = findMeshProperty( SceneMeshKeys::kCustomData1 );
        const PropertyInfo* const pPositionProp    = findMeshProperty( SceneMeshKeys::kLocalPosition );
        const PropertyInfo* const pRotationProp    = findMeshProperty( SceneMeshKeys::kLocalRotation );
        const PropertyInfo* const pScaleProp       = findMeshProperty( SceneMeshKeys::kLocalScale );
        // 패스 · 레이어 값은 형식(`PrimitiveRenderFlags`, 코어 층)으로 읽어 묶음 키에 넣고 인스턴스 메시에 그대로 옮긴다. 빠뜨리면 그림자를 끈 정적 메시가 묶인 뒤 그림자를 드리운다.
        const PropertyInfo* const pRenderFlagsProp = pMeshType->findProperty( hashed_string( SceneMeshKeys::kRenderFlags ) );
        const TypeInfo* const     pRenderFlagsType = PrimitiveRenderFlags::StaticType();
        bPropertiesKnown                           = bPropertiesKnown && pRenderFlagsProp != nullptr && pRenderFlagsType != nullptr && services._pTypeRegistry->findType( pRenderFlagsProp->_typeName ) == pRenderFlagsType;
        if ( bPropertiesKnown == false )
        {
            SW_LOG_ERROR_ID( "SceneCooker.PackPropertiesMissing", "Scene cook: '%#' packs static meshes but '%#' lacks a property the packer reads", scenePath, SceneMeshTypeNames::kMesh );
            return false;
        }

        Scene packing{ "SceneCooker.Pack", services };
        if ( packing.instantiateAllDataLayers( inoutDoc ) == false || packing.getUnresolvedGameObjectCount() > 0 )
        {
            SW_LOG_ERROR_ID( "SceneCooker.PackCouldNotBuild", "Scene cook: '%#' could not be built to pack its static meshes", scenePath );
            return false;
        }
        // 가리켜지는 씬 오브젝트는 묶지 않는다 — 묶으면 그 오브젝트가 사라져 참조가 빈다(부착된 자식도 부모를 가리킨다).
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        unordered_set<uint64>              uniqueReferenced;
        SceneCookerInternal::forEachReference( packing, inoutDoc, mapObjectByFileID, [&uniqueReferenced]( const SceneDocument::GameObjectNode& node, uint64 targetFileID )
        {
            if ( targetFileID != node._fileID )
                uniqueReferenced.insert( targetFileID );
        } );

        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        const float4            zeroData{};
        const string            zeroDataText = ValueSerializer::formatValueText( ValueAddress{ &zeroData }, pCustomData0Prop->_typeName, context );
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
        vector<PackGroup>                     listGroup;
        unordered_map<string, vector<size_t>> mapGroupByMesh; ///< 메시 글 → 그 메시의 묶음 번호(처음 나온 차례). 묶음 찾기가 묶음 수 전체를 돌지 않는다
        unordered_set<uint64>                 uniquePackedFileID;
        for ( const SceneDocument::GameObjectNode& node : inoutDoc._listGameObjectNode )
        {
            const bool        bAnchorMember  = node._instanceAnchorFileID != 0 && uniquePackedAnchor.count( node._instanceAnchorFileID ) != 0;
            const bool        bTopGameObject = bPackTop && node._instanceAnchorFileID == 0;
            const GameObject* pObject        = SceneCookerInternal::findObject( mapObjectByFileID, node._fileID );
            const bool        bPackScope     = bAnchorMember || bTopGameObject;
            const bool        bFreeObject    = node._sceneInstance.empty() && uniqueReferenced.count( node._fileID ) == 0 && pObject != nullptr;
            if ( bPackScope == false || bFreeObject == false )
                continue;
            const GameObject* pOwner   = bAnchorMember ? SceneCookerInternal::findObject( mapObjectByFileID, node._instanceAnchorFileID ) : nullptr;
            const bool        bOneMesh = pObject->getComponents().size() == 1 && pObject->getComponents()[0] != nullptr && pObject->getComponents()[0]->getTypeInfo() == pMeshType;
            if ( bOneMesh == false || pObject->getParent() != pOwner )
                continue;
            const Component* pMesh      = pObject->getComponents()[0];
            const auto       formatText = [pMesh, &context]( const PropertyInfo* pProperty )
            { return PropertySerializer::formatPropertyText( *pProperty, ObjectAddress{ pMesh }, context ); };
            // 묶은 인스턴스는 정적 그리기만 싣는다 — 움직이는 메시 · 사용자 값(인스턴스마다 다른 셰이더 값)은 그대로 둔다.
            const bool bStaticPlainDraw = formatText( pStaticProp ) == "true" && formatText( pCustomData0Prop ) == zeroDataText && formatText( pCustomData1Prop ) == zeroDataText;
            if ( bStaticPlainDraw == false )
                continue;
            const string                meshText          = formatText( pMeshProp );
            const string                materialText      = formatText( pMaterialProp );
            const string                sectionText       = formatText( pSectionProp );
            const uint64                ownerFileID       = bAnchorMember ? node._instanceAnchorFileID : 0;
            const PrimitiveRenderFlags& renderFlags       = *static_cast<const PrimitiveRenderFlags*>( pRenderFlagsProp->getRawPointer( pMesh ) ); // 형식은 위에서 맞췄다
            PackGroup*                  pGroup            = nullptr;
            vector<size_t>&             listSameMeshGroup = mapGroupByMesh[meshText];
            for ( const size_t groupIndex : listSameMeshGroup )
            {
                PackGroup& group = listGroup[groupIndex];
                const bool bSame = group._ownerFileID == ownerFileID && group._listDataLayer == node._listDataLayer && group._materialText == materialText &&
                                   group._sectionText == sectionText && group._renderFlags == renderFlags;
                if ( bSame )
                {
                    pGroup = &group;
                    break;
                }
            }
            if ( pGroup == nullptr )
            {
                listSameMeshGroup.push_back( listGroup.size() );
                pGroup = &listGroup.emplace_back( PackGroup{ ownerFileID, node._listDataLayer, meshText, materialText, sectionText, renderFlags, {} } );
            }
            pGroup->_listTransformText.push_back( formatText( pPositionProp ) );
            pGroup->_listTransformText.push_back( formatText( pRotationProp ) );
            pGroup->_listTransformText.push_back( formatText( pScaleProp ) );
            uniquePackedFileID.insert( node._fileID );
        }
        if ( listGroup.empty() )
            return true;

        // 묶은 씬 오브젝트 하나 — 인스턴스 메시 컴포넌트 하나를 가진 오브젝트. 앵커 멤버면 앵커 범위의 넓은 id(내부 파일 id 와 겹치지 않는 높은 자리)로 앵커에 붙는다.
        constexpr uint64                      kPackedInnerIDBase = uint64{ 1 } << 62;
        uint64                                nextTopFileID      = SceneDocument::computeMaxFileID( inoutDoc._listGameObjectNode ) + 1;
        vector<SceneDocument::GameObjectNode> listPacked;
        unordered_map<uint64, string_view>    mapAnchorName; ///< 앵커 파일 id → 이름(묶음마다 문서 전체를 다시 돌지 않는다)
        for ( const SceneDocument::GameObjectNode& anchor : inoutDoc._listGameObjectNode )
        {
            if ( uniquePackedAnchor.count( anchor._fileID ) != 0 )
                mapAnchorName[anchor._fileID] = anchor._name;
        }
        for ( size_t groupIndex = 0; groupIndex < listGroup.size(); ++groupIndex )
        {
            const PackGroup&                         group    = listGroup[groupIndex];
            const auto                               anchorIt = group._ownerFileID != 0 ? mapAnchorName.find( group._ownerFileID ) : mapAnchorName.end();
            StringBuilder<constant::buffer::kMax256> nodeName;
            if ( anchorIt != mapAnchorName.end() )
                nodeName.appendFormat( "%#/", anchorIt->second );
            nodeName.appendFormat( "Packed%#", static_cast<uint64>( groupIndex ) );
            SceneDocument::GameObjectNode node{};
            node._name                 = nodeName.toString();
            node._fileID               = group._ownerFileID != 0 ? ( SceneDocument::computeInstanceIDScope( group._ownerFileID ) ^ ( kPackedInnerIDBase + groupIndex ) ) : nextTopFileID++;
            node._instanceAnchorFileID = group._ownerFileID;
            node._listDataLayer        = group._listDataLayer;

            XMLDocument state;
            XMLNode     root = state.appendRoot( "GameObject" );
            root.setAttribute( kSchemaVersionKey, kObjectReflectedSchemaVersion );
            root.setAttribute( GameObject::kNameKey, string_view( node._name ) );
            root.setAttribute( GameObject::kActiveKey, "true" );
            XMLNode component = root.appendChild( GameObject::kComponentListKey ).appendChild( SceneMeshTypeNames::kInstancedMesh );
            component.setAttribute( SceneMeshKeys::kMeshID, string_view( group._meshText ) );
            component.setAttribute( SceneMeshKeys::kMaterialPath, string_view( group._materialText ) );
            component.setAttribute( SceneMeshKeys::kSectionName, string_view( group._sectionText ) );
            SceneCellSplitter::appendRenderFlags( component, group._renderFlags );
            const XMLNode listInstance = component.appendChild( SceneMeshKeys::kInstanceList );
            for ( size_t textIndex = 0; textIndex + 2 < group._listTransformText.size(); textIndex += 3 )
            {
                const XMLNode instance = listInstance.appendChild( SceneMeshTypeNames::kInstanceTransform );
                instance.setAttribute( SceneMeshKeys::kPosition, string_view( group._listTransformText[textIndex] ) );
                instance.setAttribute( SceneMeshKeys::kRotation, string_view( group._listTransformText[textIndex + 1] ) );
                instance.setAttribute( SceneMeshKeys::kScale, string_view( group._listTransformText[textIndex + 2] ) );
            }
            node._embeddedXML = root.toString();
            listPacked.push_back( std::move( node ) );
        }

        vector<SceneDocument::GameObjectNode> listKept;
        listKept.reserve( inoutDoc._listGameObjectNode.size() + listPacked.size() );
        for ( SceneDocument::GameObjectNode& node : inoutDoc._listGameObjectNode )
        {
            if ( uniquePackedFileID.count( node._fileID ) == 0 )
                listKept.push_back( std::move( node ) );
        }
        for ( SceneDocument::GameObjectNode& node : listPacked )
        {
            listKept.push_back( std::move( node ) );
        }
        inoutDoc._listGameObjectNode = std::move( listKept );
        SW_LOG_INFO_ID( "SceneCooker.PackedStaticMeshes", "Scene cook: '%#' packed %# static mesh entities into %# instanced meshes", scenePath, static_cast<uint32>( uniquePackedFileID.size() ),
                        static_cast<uint32>( listPacked.size() ) );
        return true;
    }
} // namespace sw
