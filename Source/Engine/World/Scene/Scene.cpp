#include "pch.h"

#include "Engine/World/Scene/Scene.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/unordered_set.h"
#include "Core/Diagnostics/ScopedTimer.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/GlobalAssetPath.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/ScenePreloadList.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief `-gv_defaultMaterial=<guid:… 나 에셋 경로>` 는 씬 기본 머티리얼을 EngineDefaultAssets 대신 이 머티리얼로 정합니다.
     * @details 벤치와 시각 검증용입니다(예: engine/materials/default/bench_textured.material 로 텍스처 샘플링 경로를 봅니다).
     *          비어 있으면 EngineDefaultAssets._defaultMaterial 을 씁니다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_defaultMaterial, "", "씬 기본 머티리얼 덮어쓰기 (guid: 참조나 에셋 경로, 비면 EngineDefaultAssets)" );

    namespace
    {
        struct SceneInternal
        {
            static constexpr float32 kDefaultCameraHeight   = 1.2f; ///< 카메라 없는 씬에 세우는 기본 카메라의 자리
            static constexpr float32 kDefaultCameraDistance = 3.2f;

            /**
             * @brief 기본 머티리얼 경로를 반환합니다(-gv_defaultMaterial 이 있으면 그것, 없으면 엔진 데이터 설정, 그것도 없으면 빈 문자열).
             */
            static string resolveDefaultMaterialPath( const EngineDefaultAssets* pDefaultAssets )
            {
                // -gv_defaultMaterial 이 있으면 그것이 먼저다(선언은 이 파일 위쪽).
                string overridePath = gv_defaultMaterial.getPath();
                if ( overridePath.empty() == false )
                    return overridePath;
                return pDefaultAssets != nullptr ? pDefaultAssets->_defaultMaterial.get() : string{};
            }

            /**
             * @brief 프리팹의 원형 상태(`PrefabAsset::tryMakeBaseState`)입니다. 한 번의 로드나 저장 안에서 프리팹마다 한 번 만듭니다. 읽지 못하면 nullptr 입니다.
             * @details 프리팹 캐시(`PrefabCache`)가 아니라 부른 쪽의 테이블에 둔다. 원형은 현재 로드된 컴포넌트 타입으로 만드는 것이라 모듈 리로드를 넘겨
             *          보관하면 낡는다.
             */
            static const string* findPrefabBaseState( AssetManager& assetManager, unordered_map<string, string>& inoutMapBaseState, const string& prefabPath )
            {
                const auto cachedIt = inoutMapBaseState.find( prefabPath );
                if ( cachedIt != inoutMapBaseState.end() )
                    return cachedIt->second.empty() ? nullptr : &cachedIt->second;

                string                              baseState;
                const shared_ptr<const PrefabAsset> pPrefab = assetManager.getAssetCache<PrefabCache>().loadPrefab( prefabPath );
                if ( pPrefab != nullptr && pPrefab->tryMakeBaseState( baseState ) == false )
                {
                    SW_LOG_WARNING_ID( "Scene.PrefabCouldNotBuilt", "Prefab '%#' could not be built as a base state", prefabPath );
                    baseState.clear();
                }
                const string& stored = inoutMapBaseState.emplace( prefabPath, std::move( baseState ) ).first->second;
                return stored.empty() ? nullptr : &stored;
            }

            /**
             * @brief 프리팹의 판(`PrefabAsset::getSourceHash`)입니다. 원형 상태와 함께 한 번만 묻는다 — 셀을 여러 프레임에 나눠 짓는 사이 프리팹을 다시 읽으면, 원형은 옛 판인데 새 판으로 적힌다.
             * @return 읽지 못했거나 판을 모르면 0 입니다.
             */
            static uint64 findPrefabSourceHash( AssetManager* pAssetManager, unordered_map<string, uint64>& inoutMapSourceHash, const string& prefabPath )
            {
                if ( pAssetManager == nullptr )
                    return 0;
                const auto knownIt = inoutMapSourceHash.find( prefabPath );
                if ( knownIt != inoutMapSourceHash.end() )
                    return knownIt->second;
                const shared_ptr<const PrefabAsset> pPrefab    = pAssetManager->getAssetCache<PrefabCache>().loadPrefab( prefabPath );
                const uint64                        sourceHash = pPrefab != nullptr ? pPrefab->getSourceHash() : 0;
                inoutMapSourceHash.emplace( prefabPath, sourceHash );
                return sourceHash;
            }

            /** @brief 로드에서 만든 프리팹 씬 오브젝트와 그 프리팹 경로 · 덮어쓴 것(문서의 것을 빌린다)입니다 — 씬 오브젝트를 모두 만든 뒤 중첩 인스턴스를 스폰한다. */
            struct PrefabGameObject
            {
                GameObject*                          _pObject;
                const SceneDocument::GameObjectNode* _pGameObject; ///< 프리팹 경로 · 부품에 덮어쓴 것(`<Part>`)을 여기서 읽는다
            };

            /**
             * @brief 씬 인스턴스의 덮어쓰기(`GameObjectNode::_listInstanceOverrideXML`)를 상태 위에 차례로 얹습니다. 이름은 @p name 이 됩니다.
             * @return 얹지 못하면 false 입니다(@p inoutStateXML 은 그대로).
             */
            [[nodiscard]] static bool applyInstanceOverrides( const vector<string>& listOverrideXML, string_view name, string& inoutStateXML )
            {
                string composed;
                for ( const string& overrideXML : listOverrideXML )
                {
                    if ( PrefabOverrides::tryMakeInstanceState( inoutStateXML, overrideXML, name, composed ) == false )
                        return false;
                    inoutStateXML = std::move( composed );
                }
                return true;
            }

            /**
             * @brief 바깥 인스턴스가 로드할 때 다시 스폰하는 중첩 부품이면 true 입니다. 그런 부품은 파일에 씬 오브젝트가 없어 파일 id 를 받지 않는다.
             * @details 저장의 부품 분류(`classifyNestedParts`) · 파일 id 주기(`Scene::collectSavedIDMap`) · 참조 만들기(`Scene::getOrAssignFileID`)가 이 판정 하나를 쓴다.
             *          판정이 갈리면 연결을 끊은 인스턴스의 부품처럼 저장은 씬 오브젝트로 적는데 참조는 0 을 받아 끊긴다.
             */
            static bool isRespawnedNestedPart( const PrefabInstanceRegistrySubsystem& registry, const unordered_map<uint64, Scene::PlacedPrefab>& mapPrefabSource, const GameObject& go )
            {
                const PrefabNestedPart* pPart = registry.findNestedPart( go.getObjectID() );
                if ( pPart == nullptr )
                    return false;
                const bool bOwnerRespawns = ContainerUtil::contains( mapPrefabSource, pPart->_ownerObjectID ) || registry.findNestedPart( pPart->_ownerObjectID ) != nullptr;
                return bOwnerRespawns && registry.isAttachedNestedPart( &go );
            }

            /**
             * @brief 중첩 프리팹 부품(`PrefabInstanceRegistrySubsystem`)을 저장 방법으로 나눕니다.
             * @details 바깥 인스턴스가 로드할 때 다시 스폰하는 부품은 @p outUniqueRespawned 에 담고 적지 않는다. 바깥 인스턴스는 씬의 프리팹 씬 오브젝트이거나
             *          그 자신이 부품이다(부품은 다시 스폰되거나 자기 프리팹의 씬 오브젝트로 적히므로 어느 쪽이든 자기 부품을 다시 스폰한다). 인스턴스 밖으로 옮긴 부품과
             *          다시 스폰할 인스턴스가 없는 부품(연결을 끊은 인스턴스의 부품)은 @p outMapDetachedPrefab 에 원본 경로와 함께 담고, 그 프리팹의 인스턴스로 적는다.
             */
            static void classifyNestedParts( const SceneIterationKey& key, const GameObjectManager& objects, const unordered_map<uint64, Scene::PlacedPrefab>& mapPrefabSource,
                                             unordered_set<uint64>& outUniqueRespawned, unordered_map<uint64, Scene::PlacedPrefab>& outMapDetachedPrefab )
            {
                outUniqueRespawned.clear();
                outMapDetachedPrefab.clear();
                const PrefabInstanceRegistrySubsystem& registry = objects.getSubsystem<PrefabInstanceRegistrySubsystem>();
                if ( registry.getNestedPartCount() == 0 )
                    return;
                vector<GameObject*> listObject;
                objects.getAllGameObjects( key, listObject );
                for ( const GameObject* pGo : listObject )
                {
                    const PrefabNestedPart* pPart = pGo != nullptr ? registry.findNestedPart( pGo->getObjectID() ) : nullptr;
                    if ( pPart == nullptr )
                        continue;
                    if ( isRespawnedNestedPart( registry, mapPrefabSource, *pGo ) )
                        outUniqueRespawned.insert( pGo->getObjectID() );
                    else if ( ContainerUtil::contains( mapPrefabSource, pGo->getObjectID() ) == false )
                        outMapDetachedPrefab[pGo->getObjectID()] = Scene::PlacedPrefab{ pPart->_prefabPath, pPart->_sourceHash };
                }
            }

            /**
             * @brief 씬에 적는 프리팹 인스턴스(@p mapInstancePrefab: 오브젝트 id → 프리팹)마다 부품에 덮어쓴 것을 @p inoutMapPartOverride 에 담습니다.
             * @details 덮어쓴 것이 없는 인스턴스는 담지 않는다. 프리팹을 읽지 못한 인스턴스는 전체 상태로 적히므로(부품은 다시 스폰되지 않는다) 건너뛴다.
             *          씬 인스턴스의 멤버(@p uniqueMember)도 건너뛴다 — 멤버의 부품은 프리팹 원형이 아니라 내부 씬과 견준다(`collectSceneInstanceParts`).
             */
            static void collectInstancePartOverrides( const GameObjectManager& objects, PrefabCache& prefabs, const unordered_map<uint64, Scene::PlacedPrefab>& mapInstancePrefab, const ObjectSavedIDMap& mapSavedID,
                                                      const unordered_set<uint64>& uniqueMember, unordered_map<uint64, vector<PrefabPartOverride>>& inoutMapPartOverride )
            {
                vector<PrefabPartOverride> listLoadedPart;
                for ( const auto& [objectID, placed] : mapInstancePrefab )
                {
                    const GameObject* pInstance = objects.findGameObjectByID( objectID );
                    if ( pInstance == nullptr || ContainerUtil::contains( uniqueMember, objectID ) )
                        continue;
                    const shared_ptr<const PrefabAsset> pPrefab = prefabs.loadPrefab( placed._path );
                    if ( pPrefab == nullptr )
                        continue;
                    vector<PrefabPartOverride> listPartOverride; // 표로 옮겨 넣으므로 인스턴스마다 새로 둔다
                    if ( PrefabOverrides::collectPartOverrides( placed._loadedOverrideXML, listLoadedPart ) == false ||
                         prefabs.collectPartOverrides( *pInstance, *pPrefab, &mapSavedID, listPartOverride, listLoadedPart ) == false )
                    {
                        SW_LOG_ERROR_ID( "Scene.NestedPartOverridesCould", "Nested part overrides of '%#' could not be computed - the ones it was loaded with are written back", pInstance->getName().c_str() );
                        listPartOverride = listLoadedPart;
                    }
                    if ( listPartOverride.empty() == false )
                        inoutMapPartOverride[objectID] = std::move( listPartOverride );
                }
            }

            /**
             * @brief 씬 오브젝트 하나의 오브젝트를 만듭니다. 프리팹 씬 오브젝트는 원형에 덮어쓴 것을 얹은 상태로 한 번에 만든다(@p outPrefabInstanceState). 프리팹을 고치면 놓인 인스턴스에 퍼진다(언리얼과 유니티의
             *        프리팹 인스턴스). 전체 상태가 실린 씬 오브젝트는 그 상태가 기준이라 원형을 만들지 않는다(원형은 버려지고, 만드는 동안 컴포넌트가 한 벌 더 생긴다) — 프리팹이 있는지만 본다.
             * @return 만든 오브젝트입니다. 프리팹을 찾지 못하면 nullptr 이고, 버리지 않는다 — 버리면 다음 저장이 파일에서 지운다(덮어쓴 값과 프리팹 경로까지).
             *         문서 그대로 @p inoutListUnresolved 에 보관했다가 저장할 때 다시 써 넣는다(유니티의 "Missing Prefab" 과 같다). 스트리밍 셀의 씬 오브젝트는 보관하지 않는다.
             *         인스턴스 멤버의 글 상태도 여기서 덮어쓰기를 얹어 @p outPrefabInstanceState 에 담는다 — 이름이 상태에 적혀 있어 앵커가 붙은 이름으로 바꿔야 한다. 쿠킹된 바이너리 상태는 이미 얹힌 값이다.
             *         덮어쓰기를 얹지 못하면 오브젝트는 내부 씬의 상태로 만들고 @p outbStateHeld 를 켠다(부르는 쪽이 원문을 보관한다).
             */
            static GameObject* createGameObjectFromNode( GameObjectManager& objects, AssetManager* pAssetManager, unordered_map<string, string>& inoutMapBaseState,
                                                         const SceneDocument::GameObjectNode& gameObjectNode, bool bHoldUnresolved, vector<SceneDocument::GameObjectNode>& inoutListUnresolved,
                                                         string& outPrefabInstanceState, bool& outbStateHeld )
            {
                outbStateHeld = false;
                if ( gameObjectNode._prefab.empty() )
                {
                    const bool bComposeState = gameObjectNode._embeddedStateBytes.empty() && gameObjectNode._embeddedXML.empty() == false && ( gameObjectNode._instanceAnchorFileID != 0 || gameObjectNode._listInstanceOverrideXML.empty() == false );
                    if ( bComposeState )
                    {
                        // 이름을 바꾸는 일이므로 덮어쓰기가 없어도 한 번은 지난다.
                        const bool bComposed = PrefabOverrides::tryMakeInstanceState( gameObjectNode._embeddedXML, {}, gameObjectNode._name, outPrefabInstanceState ) &&
                                               applyInstanceOverrides( gameObjectNode._listInstanceOverrideXML, gameObjectNode._name, outPrefabInstanceState );
                        if ( bComposed == false )
                        {
                            SW_LOG_WARNING_ID( "Scene.InstanceOverridesNotApplied", "Scene instance overrides of '%#' could not be applied - it keeps the state of its scene and its overrides are written back on save",
                                               gameObjectNode._name );
                            outPrefabInstanceState.clear();
                            outbStateHeld = true;
                        }
                    }
                    return objects.createGameObject( hashed_string( gameObjectNode._name.c_str() ) );
                }

                const bool bHasSavedState = gameObjectNode._embeddedStateBytes.empty() == false || gameObjectNode._embeddedXML.empty() == false;
                // 에셋 매니저가 없으면 프리팹을 찾을 곳이 없다 — 둘 다 건너뛰어 아래의 "Missing Prefab" 으로 보관한다.
                const bool bHasPrefabCache = pAssetManager != nullptr;
                bool       bStateMade      = false;
                if ( bHasPrefabCache && bHasSavedState )
                {
                    bStateMade = pAssetManager->getAssetCache<PrefabCache>().loadPrefab( gameObjectNode._prefab ) != nullptr;
                }
                else if ( bHasPrefabCache )
                {
                    const string* pBaseState = findPrefabBaseState( *pAssetManager, inoutMapBaseState, gameObjectNode._prefab );
                    bStateMade               = pBaseState != nullptr && PrefabOverrides::tryMakeInstanceState( *pBaseState, gameObjectNode._prefabOverrideXML, gameObjectNode._name, outPrefabInstanceState ) &&
                                               applyInstanceOverrides( gameObjectNode._listInstanceOverrideXML, gameObjectNode._name, outPrefabInstanceState );
                }
                GameObject* pGo = bStateMade ? objects.createGameObject( hashed_string( gameObjectNode._name.c_str() ) ) : nullptr;
                if ( pGo == nullptr )
                {
                    SW_LOG_WARNING_ID( "Scene.PrefabSpawnFailedEntity", "Prefab spawn failed for entity '%#' (%#) - kept as-is and written back on save", gameObjectNode._name, gameObjectNode._prefab );
                    bool bHeld = false;
                    for ( const SceneDocument::GameObjectNode& held : inoutListUnresolved )
                    {
                        bHeld = bHeld || held._fileID == gameObjectNode._fileID; // 레이어 묶음은 다시 지어질 때마다 여기로 온다
                    }
                    if ( bHoldUnresolved && bHeld == false )
                        inoutListUnresolved.push_back( gameObjectNode );
                }
                return pGo;
            }

            /** @brief `applyGameObjectState` 의 결과입니다. */
            ENUM()
            enum class StateApply : uint8
            {
                Applied,
                Held,   ///< 글 상태를 얹지 못했다 — 저작 파일을 에디터에서 고칠 수 있게 오브젝트는 남기고, 저장은 읽은 원문을 다시 쓴다
                Failed, ///< 바이너리 상태를 읽지 못했다(쿠킹본의 배치가 이 빌드와 다름 · 깨짐) — 로드가 실패한다
            };

            /**
             * @brief 씬 오브젝트의 상태를 오브젝트에 얹습니다. 쿠킹된 바이너리 상태가 있으면 그것이 기준이다. 쿠커가 왕복 검증에 성공한 씬 오브젝트만 이쪽에 담고 XML 을 비우므로, 둘 다 차 있는 문서는 없다.
             *        상태가 없으면 빈 씬 오브젝트라 다른 씬 오브젝트가 파일 id 로 가리킬 수 있게 배치에 기록만 한다.
             */
            [[nodiscard]] static StateApply applyGameObjectState( GameObject* pGo, const SceneDocument::GameObjectNode& gameObjectNode, const string& prefabInstanceState, string_view sourceName,
                                                                  ObjectStateBatch& batch )
            {
                ObjectLoadContext context{ gameObjectNode._statePurpose }; // 파일의 씬 오브젝트는 저작, 스트리밍이 떠 둔 씬 오브젝트는 스냅숏(런타임 칸이 실렸다)
                context._pBatch     = &batch;
                context._savedID    = gameObjectNode._fileID;
                context._sourceName = sourceName;
                if ( gameObjectNode._embeddedStateBytes.empty() == false )
                {
                    // 쿠킹된 상태의 참조는 이미 평평한 파일 id 다(`GameObjectNode::_idScope`). 런타임 하위 레벨만 자기 범위로 한 번 더 옮긴다.
                    context._savedIDScope = gameObjectNode._cookedStateIDScope;
                    if ( ObjectStateSerializer::load( pGo, gameObjectNode._embeddedStateBytes.data(), gameObjectNode._embeddedStateBytes.size(), context ) != 0 )
                        return StateApply::Applied;
                    SW_LOG_ERROR_ID( "Scene.EmbeddedBinaryStateApply", "Embedded binary state apply failed for '%#' - the load fails", gameObjectNode._name );
                    return StateApply::Failed;
                }
                // 떠 둔 상태의 참조는 이미 평평한 파일 id 다 — 떠 둔 멤버의 `_idScope` 는 멤버 기록만 쓴다.
                context._savedIDScope = gameObjectNode._statePurpose == SerializePurpose::Snapshot ? 0 : gameObjectNode._idScope;
                // 스트리밍이 떠 둔 씬 오브젝트(스냅숏)는 실행 중인 상태라 복원 길로 읽어 필수 칸을 다시 보지 않는다. 파일의 씬 오브젝트(저작)는 에셋 읽기다.
                const auto readXML = [&]( string_view state )
                {
                    return gameObjectNode._statePurpose == SerializePurpose::Snapshot ? ObjectStateSerializer::restore( pGo, state, SerializeFormat::XML, context )
                                                                                      : ObjectStateSerializer::load( pGo, state, SerializeFormat::XML, context );
                };
                if ( prefabInstanceState.empty() == false )
                {
                    // 원형은 다른 오브젝트로의 부착과 핸들을 싣지 않는다(`PrefabAsset::tryMakeBaseState`). 다른 씬 오브젝트에 붙은 인스턴스의 부착은
                    // 덮어쓴 값이라 파일 id 로 들어 있고, 배치가 모두 읽은 뒤 연결한다. 덮어쓰기를 얹은 인스턴스 멤버의 글 상태도 여기다.
                    if ( readXML( prefabInstanceState ) == false )
                    {
                        SW_LOG_WARNING_ID( "Scene.PrefabInstanceStateApply", "Prefab instance state apply failed for '%#' (%#) - kept as-is and written back on save", gameObjectNode._name, gameObjectNode._prefab );
                        return StateApply::Held;
                    }
                }
                else if ( gameObjectNode._embeddedXML.empty() == false )
                {
                    if ( readXML( gameObjectNode._embeddedXML ) == false )
                    {
                        SW_LOG_WARNING_ID( "Scene.EmbeddedStateApplyFailed", "Embedded state apply failed for '%#' - kept as-is and written back on save", gameObjectNode._name );
                        return StateApply::Held;
                    }
                }
                else
                {
                    batch.addReferenceTarget( pGo, gameObjectNode._fileID, hashed_string( gameObjectNode._name.c_str() ) );
                }
                return StateApply::Applied;
            }

            /**
             * @brief 프리팹의 중첩 인스턴스를 부품으로 다시 스폰합니다. 중첩 인스턴스는 씬 파일에 없다 — 원본에서 부품으로 다시 스폰한다(원본을 고치면 퍼진다).
             * @details 씬 오브젝트를 모두 만든 뒤에 스폰한다. 부품이 먼저 이름을 가져가면 같은 이름의 씬 오브젝트가 로드마다 번호 붙은 이름으로 바뀐다. 프리팹은 앞에서 이미 읽어 캐시에 있다.
             *          씬에서 부품을 고친 것은 씬 오브젝트의 덮어쓴 것 안 `<Part>` 로 실려 스폰하는 부품에 얹는다(유니티 nested override).
             * @return 어느 인스턴스든 부품을 건너뛰었으면 프리팹 스폰과 같은 규칙(`PrefabCache::NestedSpawnResult::validateComplete`)으로 알리고 false 입니다. 모든 인스턴스를 돌아 빠진 것을 한 번에 알린다.
             */
            [[nodiscard]] static bool spawnNestedInstances( AssetManager& assetManager, const ObjectStateBatch& batch, const vector<PrefabGameObject>& listPrefabGameObject )
            {
                PrefabCache&               prefabs   = assetManager.getAssetCache<PrefabCache>();
                bool                       bComplete = true;
                vector<PrefabPartOverride> listPartOverride;
                vector<PrefabPartOverride> listLayerPart;
                for ( const PrefabGameObject& prefabGameObject : listPrefabGameObject )
                {
                    const SceneDocument::GameObjectNode& gameObjectNode = *prefabGameObject._pGameObject;
                    const shared_ptr<const PrefabAsset>  pPrefab        = prefabs.loadPrefab( gameObjectNode._prefab );
                    if ( pPrefab == nullptr )
                        continue;
                    if ( PrefabOverrides::collectPartOverrides( gameObjectNode._prefabOverrideXML, listPartOverride ) == false )
                        SW_LOG_ERROR_ID( "Scene.NestedPartOverridesCould2", "Nested part overrides of '%#' could not be read - its parts are spawned as the prefab has them", prefabGameObject._pObject->getName().c_str() );
                    // 인스턴스 덮어쓰기의 부품 항목은 안쪽 것 위에 차례로 얹는다. 저장이 내부 씬의 부품과의 차이만 적으므로(`collectSceneInstanceParts`) 같은 경로의 것을 바꿔 끼우면 안쪽 값이 사라진다.
                    for ( const string& overrideXML : gameObjectNode._listInstanceOverrideXML )
                    {
                        if ( PrefabOverrides::collectPartOverrides( overrideXML, listLayerPart ) )
                            listPartOverride.insert( listPartOverride.end(), listLayerPart.begin(), listLayerPart.end() );
                    }
                    const PrefabCache::NestedSpawnResult nested = prefabs.spawnNestedInstances( prefabGameObject._pObject, *pPrefab, listPartOverride, &batch, gameObjectNode._idScope );
                    bComplete                                   = nested.validateComplete( prefabGameObject._pObject->getName().c_str() ) && bComplete;
                }
                return bComplete;
            }

            /** @brief 문서로 쓸 때 오브젝트 순회 밖에서 미리 정해 두는 입력입니다(순회 안에서는 어느 매니저에도 오브젝트를 만들 수 없다 — GameObjectManager.cpp 의 `ScopedIteration`). */
            struct SaveInputs
            {
                ObjectSavedIDMap                                  _mapSavedID;            ///< 파일 id 를 먼저 모두 정한다. 자식의 부착이 부모의 파일 id 를 적으므로, 쓰는 동안 부모의 id 가 이미 있어야 한다.
                unordered_map<string, string>                     _mapPrefabBaseState;    ///< 프리팹 원형의 상태입니다(원형은 임시 매니저에 오브젝트를 만들어 만든다).
                unordered_set<uint64>                             _uniqueRespawnedPart;   ///< 다시 스폰될 중첩 프리팹 부품입니다 — 적지 않는다.
                unordered_map<uint64, Scene::PlacedPrefab>        _mapDetachedPartPrefab; ///< 다시 스폰될 곳을 잃은 부품이 자기 프리팹의 인스턴스로 적을 프리팹입니다.
                unordered_map<uint64, vector<PrefabPartOverride>> _mapPartOverride;       ///< 인스턴스마다 부품에 덮어쓴 것(`<Part>`)입니다.
                unordered_map<uint64, vector<PrefabPartOverride>> _mapAnchorPart;         ///< 씬 인스턴스의 맨 위 앵커(파일 id)마다 멤버에 덮어쓴 것(`<Part>`)입니다.
            };

            /**
             * @brief @p inoutInputs 의 프리팹 관련 입력(부품 분류 · 원형 상태 · 부품 덮어쓰기)을 채웁니다. 만들지 못한 프리팹의 원형은 빈 문자열로 남아 전체 상태를 적게 됩니다.
             */
            static void prepareSavePrefabInputs( const SceneIterationKey& key, const GameObjectManager& objects, AssetManager* pAssetManager, const unordered_map<uint64, Scene::PlacedPrefab>& mapPrefabSource,
                                                 const unordered_set<uint64>& uniqueMember, SaveInputs& inoutInputs )
            {
                // 중첩 프리팹 부품마다 저장 방법을 정한다. 다시 스폰될 부품은 적지 않고, 다시 스폰될 곳을 잃은 부품은 자기 프리팹의 인스턴스로 적는다.
                classifyNestedParts( key, objects, mapPrefabSource, inoutInputs._uniqueRespawnedPart, inoutInputs._mapDetachedPartPrefab );
                if ( pAssetManager == nullptr )
                    return;
                for ( [[maybe_unused]] const auto& [objectID, placed] : mapPrefabSource )
                {
                    (void)findPrefabBaseState( *pAssetManager, inoutInputs._mapPrefabBaseState, placed._path ); // 캐시를 미리 채운다 — 못 찾은 것은 쓰는 쪽이 다시 묻는다
                }
                for ( [[maybe_unused]] const auto& [objectID, placed] : inoutInputs._mapDetachedPartPrefab )
                {
                    (void)findPrefabBaseState( *pAssetManager, inoutInputs._mapPrefabBaseState, placed._path ); // 캐시를 미리 채운다 — 못 찾은 것은 쓰는 쪽이 다시 묻는다
                }
                // 인스턴스마다 부품에 덮어쓴 것도 순회 밖에서 뽑는다 — 기준 부품을 임시 매니저에 스폰한다.
                collectInstancePartOverrides( objects, pAssetManager->getAssetCache<PrefabCache>(), mapPrefabSource, inoutInputs._mapSavedID, uniqueMember, inoutInputs._mapPartOverride );
                collectInstancePartOverrides( objects, pAssetManager->getAssetCache<PrefabCache>(), inoutInputs._mapDetachedPartPrefab, inoutInputs._mapSavedID, uniqueMember, inoutInputs._mapPartOverride );
            }

            /**
             * @brief 오브젝트 하나를 문서의 씬 오브젝트로 씁니다. 프리팹 인스턴스는 원형과 다른 것만 적고, 프리팹을 읽지 못했으면 전체 상태를 적습니다(다음 로드가 그 상태로 만든다).
             * @return 문서에 넣을 씬 오브젝트가 만들어졌으면 true 입니다(적을 상태도 프리팹도 없으면 false).
             */
            [[nodiscard]] static bool writeGameObjectNode( GameObject* pGo, const unordered_map<uint64, Scene::PlacedPrefab>& mapPrefabSource, const SaveInputs& inputs,
                                                           const ObjectSaveParams& saveParams, SceneDocument::GameObjectNode& outNode )
            {
                // 씬 인스턴스 앵커와 레이어는 부르는 쪽이 채운다(`Scene::serializeToDocument`) — 씬의 표를 보아야 한다.
                outNode._name        = pGo->getName().c_str();
                const auto savedIDIt = inputs._mapSavedID.find( pGo->getObjectID() );
                outNode._fileID      = ( savedIDIt != inputs._mapSavedID.end() ) ? savedIDIt->second : 0;

                // 부품 분류(`classifyNestedParts`)가 씬에 놓은 인스턴스는 떼어 낸 부품에 담지 않으므로 둘 중 하나에만 있다.
                const auto prefabIt = mapPrefabSource.find( pGo->getObjectID() );
                if ( prefabIt != mapPrefabSource.end() )
                {
                    outNode._prefab           = prefabIt->second._path;
                    outNode._prefabSourceHash = prefabIt->second._sourceHash;
                }
                const auto detachedIt = inputs._mapDetachedPartPrefab.find( pGo->getObjectID() );
                if ( detachedIt != inputs._mapDetachedPartPrefab.end() )
                {
                    outNode._prefab           = detachedIt->second._path;
                    outNode._prefabSourceHash = detachedIt->second._sourceHash;
                }

                const expected<string> savedState = ObjectStateSerializer::save( pGo, SerializeFormat::XML, saveParams );
                if ( savedState.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "Scene.GameObjectStateNotSaved", "Scene entity '%#' could not be saved and is left out: %#", outNode._name, savedState.error() );
                    return false;
                }
                const string& state = *savedState;
                // 프리팹 인스턴스는 원형과 다른 것만 적는다. 프리팹을 읽지 못했으면 전체 상태를 적는다. 다음 로드가 그 상태로 만든다.
                const auto           baseIt         = outNode._prefab.empty() ? inputs._mapPrefabBaseState.end() : inputs._mapPrefabBaseState.find( outNode._prefab );
                const string*        pBaseState     = ( baseIt != inputs._mapPrefabBaseState.end() && baseIt->second.empty() == false ) ? &baseIt->second : nullptr;
                const expected<void> overrides      = pBaseState != nullptr ? PrefabOverrides::computeOverrides( state, *pBaseState, outNode._prefabOverrideXML ) : expected<void>{};
                const bool           bOverridesMade = pBaseState != nullptr && overrides.has_value();
                if ( bOverridesMade == false )
                {
                    if ( overrides.has_value() == false )
                    {
                        SW_LOG_WARNING_ID( "Scene.PrefabInstanceSavedFull", "Prefab instance '%#' is saved with its full state because its overrides could not be computed: %#", outNode._name,
                                           overrides.error() );
                    }
                    // 로드는 전체 상태를 기준으로 삼지만 읽은 덮어쓰기도 원문 그대로 남긴다 — 대상 없는 항목 · 부품 항목은 전체 상태에 없어, 버리면 프리팹이 돌아와도 되살릴 길이 없다
                    // (유니티 Missing Prefab 도 수정 목록을 들고 있다). 프리팹이 돌아온 뒤의 저장이 살아 있는 값과의 차이로 다시 적는다.
                    outNode._prefabOverrideXML = prefabIt != mapPrefabSource.end() ? prefabIt->second._loadedOverrideXML : string{};
                    outNode._embeddedXML       = state;
                }
                // 대상 없는 덮어쓰기는 살아 있는 값과의 차이에 나오지 않는다 — 읽은 것에서 다시 얹는다(부품 안의 것은 `collectInstancePartOverrides`).
                const bool bHasLoadedRecord = bOverridesMade && prefabIt != mapPrefabSource.end();
                if ( bHasLoadedRecord && PrefabOverrides::appendUnusedEntries( outNode._prefabOverrideXML, *pBaseState, prefabIt->second._loadedOverrideXML ) == false )
                    SW_LOG_ERROR_ID( "Scene.UnusedOverridesNotKept", "'%#' 의 대상 없는 덮어쓰기를 다시 적지 못했다", outNode._name );
                const auto partIt = outNode._embeddedXML.empty() ? inputs._mapPartOverride.find( pGo->getObjectID() ) : inputs._mapPartOverride.end();
                if ( partIt != inputs._mapPartOverride.end() && PrefabOverrides::appendPartOverrides( outNode._prefabOverrideXML, partIt->second ) == false )
                    SW_LOG_ERROR_ID( "Scene.NestedPartOverridesCould3", "Nested part overrides of '%#' could not be written - its parts are saved as the prefab has them", outNode._name );
                return outNode._embeddedXML.empty() == false || outNode._prefab.empty() == false;
            }

            using NodeByFileIDMap = unordered_map<uint64, const SceneDocument::GameObjectNode*>;

            /** @brief 문서의 노드를 파일 id 로 찾는 표입니다. 문서를 빌린다. */
            static NodeByFileIDMap makeNodeByFileIDMap( const SceneDocument& doc )
            {
                NodeByFileIDMap mapNode;
                mapNode.reserve( doc._listGameObjectNode.size() );
                for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
                {
                    mapNode.emplace( node._fileID, &node );
                }
                return mapNode;
            }

            /** @brief 상태를 자기 글로 든 씬 오브젝트(프리팹 · 씬 인스턴스가 아님)입니다. */
            static bool isPlainStateNode( const SceneDocument::GameObjectNode& node ) { return node._prefab.empty() && node._sceneInstance.empty() && node._embeddedXML.empty() == false; }

            /**
             * @brief 씬 상속에서 물려받은 노드 @p inoutNode 의 전체 상태를 바탕 상태(@p foundationNode)와 그 위의 차이로 다시 적습니다(Godot 상속 씬이 바뀐 칸만 적는 것과 같다).
             * @details 전체 상태로 두면 부모를 고쳐도 퍼지지 않고, 부모 파일의 덮어쓰기가 그 위에 한 번 더 얹힌다. @p loadedDeltaXML(읽은 덮어쓰기)의 대상 없는 항목은 살아 있는 값에 없으므로 다시 더한다.
             *          차이가 말하지 못하는 바뀜(이름 · 빠진 칸)이 있으면 전체 상태로 둔다 — 바탕에 차이를 얹어 살아 있는 상태가 그대로 나올 때만 바꾼다. 읽은 원문 그대로인 노드는 건드리지 않는다.
             */
            static void rewriteAsStateDelta( const SceneDocument::GameObjectNode& foundationNode, string_view loadedDeltaXML, SceneDocument::GameObjectNode& inoutNode )
            {
                const bool bPlain = isPlainStateNode( foundationNode ) && isPlainStateNode( inoutNode );
                if ( bPlain == false || inoutNode._listInstanceOverrideXML.empty() == false )
                    return;
                string      deltaXML;
                string      composed;
                XMLDocument liveDoc;
                const bool  bExact = PrefabOverrides::computeOverrides( inoutNode._embeddedXML, foundationNode._embeddedXML, deltaXML ).has_value() &&
                                     PrefabOverrides::tryMakeInstanceState( foundationNode._embeddedXML, deltaXML, {}, composed ) && liveDoc.parse( inoutNode._embeddedXML ) && liveDoc.getRoot().toString() == composed;
                if ( bExact )
                    inoutNode._embeddedXML = foundationNode._embeddedXML;
                else
                    deltaXML.clear();
                if ( PrefabOverrides::appendUnusedEntries( deltaXML, inoutNode._embeddedXML, loadedDeltaXML ) == false )
                    SW_LOG_ERROR_ID( "Scene.UnusedOverridesNotKept", "'%#' 의 대상 없는 덮어쓰기를 다시 적지 못했다", inoutNode._name );
                if ( deltaXML.empty() == false )
                    inoutNode._listInstanceOverrideXML.push_back( std::move( deltaXML ) );
            }

            /** @brief @p fileID 에 @p mark 비트가 서 있으면 true 입니다. */
            static bool hasFileIDMark( const unordered_map<uint64, SceneFileIDMark>& mapMark, uint64 fileID, SceneFileIDMark mark )
            {
                const auto iter = mapMark.find( fileID );
                return iter != mapMark.end() && EnumUtil::hasAnyFlag( iter->second, mark );
            }
        };
    } // namespace

    struct Scene::DefaultMaterial
    {
        MaterialCache::Handle _handle{};
    };

    Scene::Scene( string_view name )
        : Scene( name, SceneEngineSubsystems::makeFromBoundEngine() )
    {
    }

    Scene::Scene( string_view name, const SceneEngineSubsystems& services )
        : _handleSerial{ 0 }
        , _name{ name }
        , _sourcePath{}
        , _sceneSettings{}
        , _services{ services }
        , _partMembership{}
        , _objectManager{ make_unique<GameObjectManager>( services ) }
        , _defaultMaterial{ make_unique<DefaultMaterial>() }
        , _baseScenePath{}
        , _mapSceneInstance{}
        , _mapInstanceMember{}
        , _objectDataLayerTable{}
        , _bRegistrationHeld{ SW_FALSE }
        , _bBuildAllDataLayers{ SW_FALSE }
        , _activeGameCamera{}
        , _gameCameraOverride{}
    {
    }

    Scene::~Scene()
    {
        shutdown();
    }

    /**
     * @brief 씬을 초기화합니다. 기본 머티리얼을 얻고 기본 카메라를 설정합니다.
     */
    bool Scene::initialize()
    {
        // 에셋 매니저가 없으면 기본 머티리얼을 잡을 곳도 없다 — 카메라와 메시 기본값만 채운다.
        const string materialPath = _services._pAssetManager != nullptr ? SceneInternal::resolveDefaultMaterialPath( _services._pDefaultAssets ) : string{};
        if ( materialPath.empty() == false )
        {
            // 초기화는 렌더 쪽의 `applySceneDefaults` 가 하고, 실패는 `initializePending` 이 알린다. 다시 불려도 같은 머티리얼을 옮겨 받을 뿐이다.
            _defaultMaterial->_handle = _services._pAssetManager->getAssetCache<MaterialCache>().acquire( materialPath, MaterialCache::AcquireMode::Initialize );
        }
        // 카메라는 프레임마다 다시 고른다 — 여기서 못 고르면(오브젝트 관리자 없음) 렌더 경로가 "카메라 없음" 으로 알린다.
        resolveActiveGameCamera();
        return true;
    }

    bool Scene::instantiate( const SceneDocument& doc )
    {
        return instantiate( doc, StopToken{} );
    }

    bool Scene::instantiateAllDataLayers( const SceneDocument& doc )
    {
        _bBuildAllDataLayers = SW_TRUE;
        return instantiate( doc );
    }

    bool Scene::instantiate( const SceneDocument& doc, const StopToken& stopToken )
    {
        if ( ValidationContext::validateAndReport( doc._sceneSettings, _name ) == false )
            return false;
        _sceneSettings = doc._sceneSettings;
        _baseScenePath = doc._baseScenePath;
        // 서비스가 쿠킹본(내비메시 `<씬>.navmesh` 등)을 찾는 이름이다.
        _objectManager->notifySceneLoading( doc._sourcePath.empty() ? string_view{ _sourcePath } : string_view{ doc._sourcePath } );

        // 레이어가 붙은 씬 오브젝트는 묶음으로 나눠 레이어 서비스에 넘긴다. 레이어를 쓰지 않는 씬은 사본을 만들지 않고 지금까지와 같은 길이다.
        SceneDataLayerSubsystem&              dataLayers = _objectManager->getSubsystem<SceneDataLayerSubsystem>();
        vector<SceneDocument::GameObjectNode> listAlways;
        vector<SceneDocument::GameObjectNode> listLayered;
        if ( doc._sceneSettings._listDataLayer.empty() == false )
        {
            for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
            {
                ( node._listDataLayer.empty() ? listAlways : listLayered ).push_back( node );
            }
        }
        if ( instantiateNodes( doc._sceneSettings._listDataLayer.empty() ? doc._listGameObjectNode : listAlways, NodeBuild::Document, nullptr, stopToken ) == false )
            return false;
        if ( doc._sceneSettings._listDataLayer.empty() == false )
            dataLayers.beginScene( *this, doc._sceneSettings, std::move( listLayered ), _bBuildAllDataLayers );
        // 셀로 나눈 쿠킹본이면 셀은 지금 짓지 않는다 — 스트리밍 원점이 다가올 때 서비스가 나눠 짓는다(`beginCellBuild`).
        if ( doc._listStreamingCell.empty() )
            return true;
        return _objectManager->getSubsystem<SceneStreamingSubsystem>().beginScene( *this, _sceneSettings, doc._listStreamingCell, doc._sourcePath, doc._maxCellFileID );
    }

    /** @brief 짓는 배치 하나 — 씬 오브젝트를 모두 하나의 배치로 읽고 끝에서 잇는다(`instantiateNodes` · `continueCellBuild`). */
    struct Scene::NodeBuildContext
    {
        // 오브젝트 사이의 부착은 모든 씬 오브젝트가 생긴 뒤라야 해석할 수 있다. 부착은 부모를 그 씬 오브젝트의 파일 id 로 가리킨다(파일 안에서만 의미가 있는 값이라 배치 안에서만 해석한다).
        // 이름으로 찾으면 이름이 겹친 씬 오브젝트(병합)에서 자식이 앞의 것에 붙는다.
        ObjectStateBatch                             _batch{ ObjectIDSpace::Saved };
        unordered_map<string, string>                _mapPrefabBaseState;    ///< 프리팹마다 원형 상태를 한 번만 만든다(같은 프리팹을 여럿 놓은 씬)
        unordered_map<string, uint64>                _mapPrefabSourceHash;   ///< 원형 상태를 만든 프리팹의 판(`SceneInternal::findPrefabSourceHash`)
        vector<GameObject*>                          _listPrefabObject;      ///< 프리팹 씬 오브젝트의 오브젝트 — 다 지은 뒤 중첩 부품을 스폰한다
        vector<const SceneDocument::GameObjectNode*> _listPrefabNode;        ///< 그 씬 오브젝트(`_listPrefabObject` 와 같은 순서)
        bool                                         _bStateFailed{ false }; ///< 상태를 읽지 못한 씬 오브젝트가 있다 — 빈 오브젝트로 이어 가지 않고 끝에서 로드가 실패한다.
    };

    /** @brief 여러 프레임에 나눠 짓는 셀 하나의 진행입니다. 버리면(다 짓지 않고) 배치를 잇지 않고 놓는다. */
    struct Scene::CellBuild
    {
        NodeBuildContext                             _context;
        const vector<SceneDocument::GameObjectNode>* _pListNode{ nullptr };
        size_t                                       _cursor{ 0 };    ///< 다음에 지을 씬 오브젝트
        vector<ComponentHandle>                      _listRegister;   ///< 이 셀이 따로 든 미룬 등록 — 다 지어 드러낼 때 부른다
        vector<ComponentHandle>                      _listPostLoad;   ///< 이 셀이 따로 든 미룬 로드 뒤 처리
        bool                                         _bDone{ false }; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다

        CellBuild()                              = default;
        CellBuild( const CellBuild& )            = delete;
        CellBuild& operator=( const CellBuild& ) = delete;
        ~CellBuild()
        {
            if ( _bDone == false )
                _context._batch.abandon(); // 부르는 쪽이 지은 오브젝트를 내린다 — 잇지 않는다
        }
    };

    shared_ptr<Scene::CellBuild> Scene::beginCellBuild( const vector<SceneDocument::GameObjectNode>& listNode )
    {
        shared_ptr<CellBuild> pBuild = sw::make_shared<CellBuild>();
        pBuild->_pListNode           = &listNode;
        return pBuild;
    }

    ActionResult Scene::continueCellBuild( CellBuild& build, const FrameTimeBudget& budget, const bool bForceProgress, vector<uint64>& inoutListObjectID )
    {
        SW_ASSERT( build._bDone == false && build._pListNode != nullptr );
        const vector<SceneDocument::GameObjectNode>& listNode = *build._pListNode;
        GameObjectManager&                           manager  = *_objectManager;
        // 이 셀의 등록 줄만 따로 모은다 — 바깥 미루기가 쥔 줄은 그대로 둔다.
        manager.beginDeferredRegistration();
        manager.swapDeferredRegistration( build._listRegister, build._listPostLoad );
        const size_t firstObjectIndex = inoutListObjectID.size();
        bool         bProgressed      = false;
        while ( build._cursor < listNode.size() )
        {
            const bool bOverBudget = budget.isExhausted();
            const bool bMayStop    = bProgressed || bForceProgress == false;
            if ( bOverBudget && bMayStop )
                break;
            instantiateGameObjectNode( listNode[build._cursor], NodeBuild::Cell, build._context, &inoutListObjectID );
            build._cursor += 1;
            bProgressed = true;
        }
        if ( build._cursor < listNode.size() )
        {
            // 남았다 — 이번에 지은 오브젝트를 숨기고 그 등록 줄을 셀이 든다. 다음 프레임에 잇는다.
            manager.swapDeferredRegistration( build._listRegister, build._listPostLoad );
            manager.stageGameObjects( span<const uint64>( inoutListObjectID.data() + firstObjectIndex, inoutListObjectID.size() - firstObjectIndex ) );
            manager.endDeferredRegistration();
            return ActionResult::Running;
        }

        // 다 지었으면 앞 프레임에 숨긴 것을 대기 목록으로 되돌리고 잇는다. 늘 올라 있는 오브젝트는 이을 때 씬에 묻는다. 짓는 사이에 지워진 오브젝트를 배치가 들지 않는다.
        manager.releaseStagedGameObjects( span<const uint64>( inoutListObjectID.data(), firstObjectIndex ) );
        registerReferenceResolver( build._context );
        const bool bFinished = finishNodeBuild( listNode, build._context );
        build._bDone         = true;
        // 셀이 든 등록 줄을 미룬 줄 뒤에 붙인다 — 바깥 짝이 끝날 때(보통 바로 아래) 붙은 순서로 부른다.
        manager.swapDeferredRegistration( build._listRegister, build._listPostLoad );
        manager.appendDeferredRegistration( build._listRegister, build._listPostLoad );
        build._listRegister.clear();
        build._listPostLoad.clear();
        manager.endDeferredRegistration();
        if ( bFinished )
            restoreComponentStates( listNode, build._context );
        return bFinished ? ActionResult::Succeeded : ActionResult::Failed;
    }

    void Scene::restoreComponentStates( const vector<SceneDocument::GameObjectNode>& listNode, const NodeBuildContext& context ) const
    {
        for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
        {
            GameObject* pObject = gameObjectNode._componentStateBytes.empty() ? nullptr : context._batch.findBySavedID( gameObjectNode._fileID );
            if ( pObject == nullptr )
                continue;
            // 상태 바이트의 오브젝트 id 는 뜬 때의 값이다. 다시 지은 대상은 id 가 바뀌어 파일 id 로 찾는다. 바꿀 것이 없으면 표를 두지 않는다(파생 상태 진단이 표가 있으면 건너뛴다).
            const bool                bSameProcess = gameObjectNode._stateProcessToken == ObjectStateSerializer::getProcessToken();
            shared_ptr<ObjectIDRemap> pRemap       = make_shared<ObjectIDRemap>();
            pRemap->_bKeepUnlisted                 = bSameProcess;
            for ( const SceneDocument::StateReference& reference : gameObjectNode._listStateReference )
            {
                const GameObject* const pTarget = context._batch.findBySavedID( reference._fileID );
                if ( pTarget == nullptr )
                    continue;
                const bool bMoved = bSameProcess == false || pTarget->getObjectID() != reference._objectID;
                if ( bMoved )
                    pRemap->_mapObjectID.emplace( reference._objectID, pTarget->getObjectID() );
            }
            if ( bSameProcess && pRemap->_mapObjectID.empty() )
                pRemap.reset();
            ComponentStateCodec::restoreObject( *pObject, gameObjectNode._componentStateBytes, pRemap );
        }
    }

    bool Scene::instantiateLayerNodes( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint64>& outListObjectID )
    {
        return instantiateNodes( listNode, NodeBuild::DataLayer, &outListObjectID, StopToken{} );
    }

    void Scene::collectCellGroup( const vector<uint64>& listObjectID, vector<uint64>& outListObjectID ) const
    {
        outListObjectID.clear();
        outListObjectID.reserve( listObjectID.size() );
        unordered_set<uint64> uniqueObjectID;
        for ( const uint64 objectID : listObjectID )
        {
            if ( uniqueObjectID.insert( objectID ).second )
                outListObjectID.push_back( objectID );
        }
        if ( _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>().getNestedPartCount() > 0 )
            _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>().collectAttachedPartsOf( uniqueObjectID, outListObjectID );

        // 계층의 자손 — 부모와 함께 지워지는 것 전부다(플레이 중 붙인 것까지). 부모가 지워져도 남는 것, 세운 쪽이 다시 세우는 파생, 서버가 번호를 준 복제 스폰, 제 묶음이 따로 뜨는 것은 뺀다.
        const NetObjectTableSubsystem& netObjects = _objectManager->getSubsystem<NetObjectTableSubsystem>();
        vector<GameObject*>            listChild;
        for ( size_t index = 0; index < outListObjectID.size(); ++index )
        {
            const GameObject* pObject = _objectManager->findGameObjectByID( outListObjectID[index] );
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                continue;
            pObject->getChildren( listChild );
            for ( const GameObject* pChild : listChild )
            {
                const uint64 childID   = pChild->getObjectID();
                const bool   bSeparate = pChild->isPendingDestroy() || pChild->isTransient() || pChild->isKeptWhenParentDestroyed() || _partMembership.find( childID ) != nullptr ||
                                         ( netObjects.findID( *pChild ) & NetObjectTableSubsystem::kSpawnedBit ) != 0;
                if ( bSeparate == false && uniqueObjectID.insert( childID ).second )
                    outListObjectID.push_back( childID );
            }
        }
    }

    void Scene::releaseFromParts( GameObject& root )
    {
        root.setAlwaysLoaded( true ); // 스트리밍이 런타임 스폰으로 보고 자리의 셀에 다시 넣지 않는다
        vector<GameObject*> listObject;
        vector<GameObject*> listChild;
        listObject.push_back( &root );
        for ( size_t index = 0; index < listObject.size(); ++index )
        {
            GameObject* const    pObject  = listObject[index];
            const uint64         objectID = pObject->getObjectID();
            const optional<Part> part     = _partMembership.take( objectID );
            if ( part.has_value() )
            {
                // 묶음의 목록에서도 뺀다 — 남으면 묶음이 내려갈 때 함께 지운다
                switch ( part->_type )
                {
                    case PartType::Cell:
                    {
                        _objectManager->getSubsystem<SceneStreamingSubsystem>().releaseObject( *part, objectID );
                        break;
                    }
                    case PartType::DataLayer:
                    {
                        _objectManager->getSubsystem<SceneDataLayerSubsystem>().releaseObject( part->_index, objectID );
                        break;
                    }
                    case PartType::SubLevel:
                    {
                        _objectManager->getSubsystem<SceneSubLevelSubsystem>().releaseObject( part->_anchorObjectID, objectID );
                        break;
                    }
                }
            }
            _objectDataLayerTable.erase( objectID ); // 저장이 레이어 씬 오브젝트로 적지 않는다
            pObject->getChildren( listChild );
            for ( GameObject* pChild : listChild )
            {
                listObject.push_back( pChild );
            }
        }
    }

    void Scene::unloadCell( const vector<uint64>& listObjectID )
    {
        vector<uint64> listGroup;
        collectCellGroup( listObjectID, listGroup );
        for ( const uint64 objectID : listGroup )
        {
            _fileIDTable.erase( objectID );
            _mapPrefabSource.erase( objectID );
            _mapSceneInstance.erase( objectID );
            _mapInstanceMember.erase( objectID );
            _objectDataLayerTable.erase( objectID );
            GameObject* pGo = _objectManager->findGameObjectByID( objectID );
            if ( pGo != nullptr )
                _objectManager->removeGameObject( pGo, ObjectRemovalKey{} );
        }
    }

    Duration Scene::getWorldTime() const
    {
        return Duration::fromSeconds( getObjectManager()->getTimeClocks().getElapsedSeconds( SceneTimeClocks::kWorldClock ) );
    }

    void Scene::catchUpObjects( const vector<uint64>& listObjectID, const GameSeconds away ) const
    {
        if ( away <= GameSeconds{} )
            return;
        vector<ITimeCatchUp*> listTarget;
        for ( const uint64 objectID : listObjectID )
        {
            GameObject* const pObject = getObjectManager()->findGameObjectByID( objectID );
            if ( pObject == nullptr )
                continue;
            listTarget.clear();
            pObject->findInterfaces<ITimeCatchUp>( listTarget );
            for ( ITimeCatchUp* pTarget : listTarget )
            {
                pTarget->catchUpTime( away );
            }
        }
    }

    bool Scene::captureCellNodes( const vector<uint64>& listObjectID, vector<SceneDocument::GameObjectNode>& outListNode )
    {
        outListNode.clear();
        bool bEveryStateCaptured = true;
        // 함께 내려가는 것을 모두 씬 오브젝트로 뜬다(중첩 프리팹 부품 · 플레이 중 붙인 것) — 파일 id 가 없으면 준다. 다시 지을 때 부착 · 핸들이 그 id 로 이어진다.
        vector<uint64> listGroup;
        collectCellGroup( listObjectID, listGroup );
        for ( const uint64 objectID : listGroup )
        {
            if ( _fileIDTable.findFileID( objectID ) == 0 && _objectManager->findGameObjectByID( objectID ) != nullptr )
                _fileIDTable.set( objectID, computeNextFileID() );
        }

        // 셀 몫만 준비한다 — 원형 상태를 씬 전체가 아니라 이 셀의 프리팹 씬 오브젝트로 만든다. 참조는 씬의 파일 id 표 전체로 적는다(늘 올라 있는 오브젝트를 가리킨다).
        SceneInternal::SaveInputs inputs;
        for ( const uint64 objectID : listGroup )
        {
            const uint64 fileID = _fileIDTable.findFileID( objectID );
            if ( fileID != 0 )
                inputs._mapSavedID.emplace( objectID, fileID );
            const auto prefabIt = _mapPrefabSource.find( objectID );
            if ( prefabIt != _mapPrefabSource.end() && _services._pAssetManager != nullptr )
                (void)SceneInternal::findPrefabBaseState( *_services._pAssetManager, inputs._mapPrefabBaseState, prefabIt->second._path ); // 캐시를 채운다 — 못 만든 원형은 쓰는 쪽이 전체 상태로 적는다
            // 부품은 저마다 노드로 뜬다. 읽은 부품 덮어쓰기는 기록으로만 싣는다(떠 둔 노드는 부품을 다시 스폰하지 않는다) — 빠지면 다시 올린 뒤의 저장이 대상 없는 부품 항목을 잃는다.
            vector<PrefabPartOverride> listLoadedPart;
            const bool                 bPartsRead = prefabIt != _mapPrefabSource.end() && PrefabOverrides::collectPartOverrides( prefabIt->second._loadedOverrideXML, listLoadedPart );
            if ( bPartsRead && listLoadedPart.empty() == false )
                inputs._mapPartOverride[objectID] = std::move( listLoadedPart );
        }
        // 런타임 칸(`RuntimeState`: 볼륨 발동 수 · AI 블랙보드)까지 뜬다. 저작 목적이면 내렸다 올린 셀이 처음 상태로 돌아간다. 파생 칸(`NoSave`)은 뜨지 않는다.
        ObjectSaveParams saveParams{ SerializePurpose::Snapshot };
        saveParams._pMapSavedID = &_fileIDTable.getFileIDs();

        const PrefabInstanceRegistrySubsystem& nestedParts = _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        outListNode.reserve( listGroup.size() );
        vector<uint64> listReferenced; // 컴포넌트 상태에 실린 오브젝트 id
        for ( const uint64 objectID : listGroup )
        {
            GameObject* pGo = _objectManager->findGameObjectByID( objectID );
            if ( pGo == nullptr || pGo->isPendingDestroy() )
                continue; // 플레이 중 지웠다 — 다시 올려도 없다
            SceneDocument::GameObjectNode node{};
            node._statePurpose = SerializePurpose::Snapshot;
            node._worldOrigin  = getWorldOrigin(); // 상태의 자리는 지금 원점 기준이다 — 원점이 옮겨진 뒤 다시 지으면 그 차이만큼 옮긴다
            if ( SceneInternal::writeGameObjectNode( pGo, _mapPrefabSource, inputs, saveParams, node ) == false )
                continue;
            // PROPERTY 밖 상태도 함께 뜬다 — 내렸다 올린 셀 · 세이브가 지형 편집 · 시뮬레이션을 잃지 않게.
            listReferenced.clear();
            if ( ComponentStateCodec::captureObject( *pGo, node._componentStateBytes, &listReferenced ) == false )
            {
                node._bStateLost    = true; // 노드는 둔다 — 내리는 쪽은 이 뒤로 오브젝트를 지우므로 노드까지 빼면 오브젝트가 사라진다
                bEveryStateCaptured = false;
            }
            // 가리킨 대상의 파일 id 를 함께 싣는다. 묶음 밖에 실행 중 만든 대상(파생 · 임시가 아닌 것)은 여기서 파일 id 를 받는다 — 세이브의 파일 id 표가 그것까지 싣는다(`GameStateSnapshot`).
            VectorUtil::sortUnique( listReferenced );
            node._stateProcessToken = ObjectStateSerializer::getProcessToken();
            for ( const uint64 targetID : listReferenced )
            {
                const GameObject* const pTarget   = _objectManager->findGameObjectByID( targetID );
                const bool              bNoFileID = pTarget == nullptr || pTarget->isPendingDestroy();
                if ( bNoFileID || pTarget->isTransient() )
                    continue; // 파생은 주인이 다시 세워 파일 id 로 찾지 않는다
                if ( _fileIDTable.findFileID( targetID ) == 0 )
                    _fileIDTable.set( targetID, computeNextFileID() );
                node._listStateReference.push_back( SceneDocument::StateReference{ targetID, _fileIDTable.findFileID( targetID ) } );
            }
            if ( nestedParts.isAttachedNestedPart( pGo ) )
            {
                const PrefabNestedPart& part = *nestedParts.findNestedPart( objectID );
                node._nestedOwnerFileID      = findFileID( part._ownerObjectID );
                node._nestedPrefab           = part._prefabPath;
                node._nestedPartKey          = part._partKey;
                node._prefabSourceHash       = part._sourceHash;
            }
            const vector<string>* const pListLayer = _objectDataLayerTable.find( objectID );
            if ( pListLayer != nullptr )
                node._listDataLayer = *pListLayer;
            // 조립 기록도 싣는다 — 빠지면 내렸다 올린 뒤의 저장이 인스턴스를 풀어 앵커가 빈 오브젝트가 되고 멤버의 덮어쓰기를 잃는다.
            const auto anchorIt = _mapSceneInstance.find( objectID );
            if ( anchorIt != _mapSceneInstance.end() )
            {
                node._sceneInstance     = anchorIt->second._scenePath;
                node._prefabOverrideXML = anchorIt->second._loadedOverrideXML;
            }
            const auto memberIt = _mapInstanceMember.find( objectID );
            if ( memberIt != _mapInstanceMember.end() )
            {
                node._instanceAnchorFileID   = memberIt->second._anchorFileID; // 앵커에 붙는 자리는 상태의 부착이 이미 들고 있다
                node._idScope                = memberIt->second._idScope;
                node._instancePartPath       = memberIt->second._partPath;
                node._instanceTopOverrideXML = memberIt->second._loadedOverrideXML;
            }
            outListNode.push_back( std::move( node ) );
        }
        return bEveryStateCaptured;
    }

    void Scene::captureNodesForUnload( const vector<uint64>& listObjectID, vector<SceneDocument::GameObjectNode>& outListNode )
    {
        outListNode.clear();
        vector<uint64> listGroup;
        collectCellGroup( listObjectID, listGroup );
        const GameObjectUnloadInfo info{
            vector_reference<const uint64>{ listGroup.data(), listGroup.size() }
        };
        for ( const uint64 objectID : listGroup )
        {
            const GameObject* const pObject = _objectManager->findGameObjectByID( objectID );
            if ( pObject != nullptr && pObject->isPendingDestroy() == false )
                GameObjectEvents::broadcast( *pObject, &GameObjectEvents::_unloading, info );
        }
        // 내림은 막지 않는다. 못 뜬 오브젝트의 노드는 `_bStateLost` 로 남아 세이브에 싣는 쓰기가 거절한다(`SceneDocument::writeSavedNodes`) — 잃은 상태가 세이브 성공으로 새지 않는다.
        if ( captureCellNodes( listObjectID, outListNode ) == false )
            SW_LOG_WARNING_ID( "Scene.UnloadStateNotHeld", "Scene '%#': some objects going down could not hold their component state - they come back from their data and the scene cannot be saved until they are rebuilt", _name.c_str() );
        recordHeldFileIDs( outListNode ); // 내린 뒤 그 파일 id 를 가리키는 참조는 지운 것이 아니라 내려간 것이다
    }

    void Scene::deferRegistration()
    {
        if ( _bRegistrationHeld )
            return;
        _objectManager->beginDeferredRegistration();
        _bRegistrationHeld = SW_TRUE;
    }

    void Scene::finishHeldRegistration()
    {
        if ( _bRegistrationHeld == false )
            return;
        _bRegistrationHeld = SW_FALSE;
        ScopedTimer registerTimer{ "Scene.load.register" };
        _objectManager->endDeferredRegistration();
    }

    bool Scene::processHeldRegistration( uint32 maxCount, const FrameTimeBudget& budget )
    {
        if ( _bRegistrationHeld == false )
            return true;
        ScopedTimer registerTimer{ "Scene.load.register" }; // 나눈 프레임마다 하나씩 찍힌다
        if ( _objectManager->processDeferredRegistration( maxCount, budget ) == false )
            return false;
        _bRegistrationHeld = SW_FALSE;
        return true;
    }

    bool Scene::instantiateNodes( const vector<SceneDocument::GameObjectNode>& listNode, const NodeBuild build, vector<uint64>* pOutListObjectID, const StopToken& stopToken )
    {
        NodeBuildContext context;
        {
            // 배치가 끝날 때까지 등록 · 로드 뒤 처리를 미룬다 — 값을 다 읽고 연결한 뒤 등록한다(쥔 미루기가 있으면 그것이 받을 때까지 더 미룬다).
            _objectManager->beginDeferredRegistration();
            const ScopeExit endDeferred{ [this]
            { _objectManager->endDeferredRegistration(); } };
            // 레이어 묶음은 이미 지은 늘 올라 있는 씬 오브젝트를 파일 id 로 가리킨다 — 배치에 없는 id 는 씬에 묻는다.
            if ( build != NodeBuild::Document )
                registerReferenceResolver( context );

            for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
            {
                // 종료 신호(`SceneSubsystem::requestAsyncLoadStop`) — 중간에 멈추면 false 다. 이미 지은 오브젝트는 부른 쪽이 씬을 버리며 정리한다(비동기 로드 잡이 신호를 다시 읽고 씬을 소멸시킨다).
                if ( stopToken.isStopRequested() )
                {
                    context._batch.abandon();
                    return false;
                }
                instantiateGameObjectNode( gameObjectNode, build, context, pOutListObjectID );
            }
            if ( finishNodeBuild( listNode, context ) == false )
                return false;
        }
        restoreComponentStates( listNode, context ); // 등록을 마친 뒤 — 문서의 씬 오브젝트에는 떠 둔 상태가 없다(레이어 묶음만)
        return true;
    }

    void Scene::registerReferenceResolver( NodeBuildContext& context ) const
    {
        context._batch.setExternalResolver( SW_DELEGATE_LAMBDA( SavedObjectResolver, [this]( uint64 fileID, const hashed_string& name )
        { return findReferenceTarget( fileID, name ); } ) );
    }

    GameObject* Scene::findReferenceTarget( uint64 fileID, const hashed_string& name ) const
    {
        GameObject* const pObject = fileID != 0 ? _objectManager->findGameObjectByID( _fileIDTable.findObjectID( fileID ) ) : _objectManager->findGameObjectByName( name );
        const bool        bAlive  = pObject != nullptr && pObject->isPendingDestroy() == false;
        if ( bAlive == false || _fileIDTable.findFileID( pObject->getObjectID() ) == 0 )
            return nullptr;
        return pObject;
    }

    void Scene::instantiateGameObjectNode( const SceneDocument::GameObjectNode& gameObjectNode, const NodeBuild build, NodeBuildContext& context, vector<uint64>* pOutListObjectID )
    {
        SW_LOG_TRACE_ID( "Scene.SpawningGameObjectPrefab", "Spawning entity '%#' prefab '%#'", gameObjectNode._name, gameObjectNode._prefab );
        // 짓지 못해 문서로 남는 씬 오브젝트도 파일 id 를 쓴다 — 짓기 앞에서 알린다. 인스턴스 멤버의 평평한 id 는 앵커 범위에서 온 넓은 값이다.
        if ( gameObjectNode._instanceAnchorFileID != 0 )
            _fileIDTable.recordWide( gameObjectNode._fileID );
        else
            _fileIDTable.recordUsed( gameObjectNode._fileID );
        string      prefabInstanceState; // 프리팹 원형에 덮어쓴 값을 얹어 만든 상태(프리팹 씬 오브젝트만)
        bool        bStateHeld = false;
        GameObject* pGo        = SceneInternal::createGameObjectFromNode( *_objectManager, _services._pAssetManager, context._mapPrefabBaseState, gameObjectNode, build != NodeBuild::Cell, _listUnresolvedGameObject,
                                                                          prefabInstanceState, bStateHeld );
        if ( pGo == nullptr )
            return;

        if ( pOutListObjectID != nullptr )
            pOutListObjectID->push_back( pGo->getObjectID() );
        if ( gameObjectNode._prefab.empty() == false )
        {
            // 떠 둔 오브젝트는 뜰 때의 판에서 나온 것이고, 저작 씬 오브젝트는 지금 읽은 프리팹에서 나온 것이다.
            const uint64 sourceHash              = gameObjectNode._statePurpose == SerializePurpose::Snapshot
                                                     ? gameObjectNode._prefabSourceHash
                                                     : SceneInternal::findPrefabSourceHash( _services._pAssetManager, context._mapPrefabSourceHash, gameObjectNode._prefab );
            _mapPrefabSource[pGo->getObjectID()] = PlacedPrefab{ gameObjectNode._prefab, sourceHash, gameObjectNode._prefabOverrideXML };
        }
        if ( gameObjectNode._fileID != 0 )
            _fileIDTable.set( pGo->getObjectID(), gameObjectNode._fileID );
        // 떠 둔 노드는 덮어쓰기가 이미 얹힌 상태라 이 목록이 비어 있다 — 레이어를 다시 켜도 처음 읽은 기록이 남는다.
        const bool bStateDelta = gameObjectNode._instanceAnchorFileID == 0 && gameObjectNode._fileID != 0 && gameObjectNode._listInstanceOverrideXML.empty() == false;
        if ( bStateDelta && build != NodeBuild::Cell )
            _mapLoadedStateDelta[gameObjectNode._fileID] = gameObjectNode._listInstanceOverrideXML.front();
        if ( gameObjectNode._sceneInstance.empty() == false )
            _mapSceneInstance[pGo->getObjectID()] = SceneInstanceAnchor{ gameObjectNode._sceneInstance, gameObjectNode._prefabOverrideXML };
        if ( gameObjectNode._instanceAnchorFileID != 0 )
        {
            _mapInstanceMember[pGo->getObjectID()] =
                InstanceMember{ gameObjectNode._instanceAnchorFileID, gameObjectNode._idScope, gameObjectNode._instancePartPath, gameObjectNode._instanceTopOverrideXML };
        }
        if ( gameObjectNode._listDataLayer.empty() == false )
            _objectDataLayerTable.set( pGo->getObjectID(), gameObjectNode._listDataLayer );
        // 셀 짓기는 하위 레벨(다른 씬 파일)과 떠 둔 상태도 지나므로 이 씬의 파일을 적지 않는다. 그쪽은 부른 쪽이 씬 경로를 적는다.
        const string_view               sourceName = build == NodeBuild::Cell ? string_view{} : string_view( _sourcePath );
        const SceneInternal::StateApply applied    = SceneInternal::applyGameObjectState( pGo, gameObjectNode, prefabInstanceState, sourceName, context._batch );
        if ( applied == SceneInternal::StateApply::Failed )
            context._bStateFailed = true;
        // 일부 칸만 얹힌 오브젝트를 그대로 저장하면 빠진 칸이 파일에서 사라진다 — 원문을 보관해 저장이 대신 쓴다(유니티 Missing 과 같은 모양). 셀은 저장하지 않는다.
        // 원문은 파일 id 로 든다. 이미 든 원문은 덮지 않는다: 레이어를 다시 켜면 떠 둔 스냅숏으로 서는데, 그것은 저작 원문이 아니다.
        const bool bHeld = bStateHeld || applied == SceneInternal::StateApply::Held;
        if ( bHeld && build != NodeBuild::Cell )
        {
            if ( gameObjectNode._fileID == 0 )
                SW_LOG_ERROR_ID( "Scene.StateHeldWithoutFileID", "Entity '%#' could not take its whole state and has no file id to keep its original by - saving writes it without the fields it lost", gameObjectNode._name );
            else
                (void)_mapStateHeldNode.try_emplace( gameObjectNode._fileID, gameObjectNode );
        }
        // 떠 둔 프리팹 씬 오브젝트는 부품을 다시 스폰하지 않는다 — 부품도 씬 오브젝트로 떠 두었다(`captureCellNodes`).
        if ( gameObjectNode._prefab.empty() == false && gameObjectNode._statePurpose == SerializePurpose::Authoring )
        {
            context._listPrefabObject.push_back( pGo );
            context._listPrefabNode.push_back( &gameObjectNode );
        }
    }

    bool Scene::finishNodeBuild( const vector<SceneDocument::GameObjectNode>& listNode, NodeBuildContext& context )
    {
        ObjectStateBatch& batch = context._batch;
        if ( context._bStateFailed )
        {
            batch.abandon(); // 씬 오브젝트마다의 까닭은 읽을 때 남겼다. 지은 오브젝트는 부른 쪽이 내린다
            return false;
        }
        // 옮기지 못한 핸들 PROPERTY 가 있으면 로드 오류다(배치가 필드를 적어 오류를 남겼다). 비우고 이어 가면 값이 조용히 사라진다.
        if ( batch.finish() == false )
        {
            SW_LOG_ERROR_ID( "Scene.SceneCouldNotLink", "Scene '%#' could not link its object handles - the load fails", _name.c_str() );
            return false;
        }

        // 씬 인스턴스: 부모가 없는 멤버를 앵커에 붙인다. 내부 씬의 상태에는 앵커가 없다 — 앵커의 자리가 곧 인스턴스의 자리다(언리얼 Level Instance 의 액터 변환).
        for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
        {
            if ( gameObjectNode._instanceAnchorFileID == 0 )
                continue;
            GameObject* pMember     = batch.findBySavedID( gameObjectNode._fileID );
            const bool  bRootMember = pMember != nullptr && pMember->getParent() == nullptr;
            if ( bRootMember == false || pMember->getPrimarySceneComponent() == nullptr )
                continue;
            const GameObject* pAnchor      = batch.findBySavedID( gameObjectNode._instanceAnchorFileID );
            SceneComponent*   pAnchorScene = pAnchor != nullptr ? pAnchor->getPrimarySceneComponent() : nullptr;
            if ( pAnchorScene == nullptr || pMember->getPrimarySceneComponent()->attachToComponent( pAnchorScene ) == false )
            {
                SW_LOG_ERROR_ID( "Scene.InstanceAnchorNotPlaced", "Scene instance member '%#' could not attach to its anchor (id %#, it needs a scene component) - the load fails", gameObjectNode._name, gameObjectNode._instanceAnchorFileID );
                return false;
            }
        }

        // 월드 원점: 상태의 자리는 적힌 때의 원점 기준이다(파일 · 쿠킹본은 0, 떠 둔 상태는 뜬 때의 원점). 루트 오브젝트만 지금 원점으로 옮긴다 — 붙은 것은 부모를 따른다.
        // 등록(물리 바디 · 내비 · 셀 소속) 앞이라 처음부터 맞는 자리에 선다.
        const double3& origin = getWorldOrigin();
        for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
        {
            const float3    shift{ static_cast<float32>( gameObjectNode._worldOrigin._x - origin._x ), static_cast<float32>( gameObjectNode._worldOrigin._y - origin._y ),
                                   static_cast<float32>( gameObjectNode._worldOrigin._z - origin._z ) };
            GameObject*     pObject = shift == float3{} || gameObjectNode._fileID == 0 ? nullptr : batch.findBySavedID( gameObjectNode._fileID );
            SceneComponent* pRoot   = pObject != nullptr && pObject->getParent() == nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
                pRoot->setLocalPosition( pRoot->getLocalPosition() + shift );
        }

        if ( _services._pAssetManager != nullptr )
        {
            vector<SceneInternal::PrefabGameObject> listPrefabGameObject;
            listPrefabGameObject.reserve( context._listPrefabObject.size() );
            for ( size_t prefabIndex = 0; prefabIndex < context._listPrefabObject.size(); ++prefabIndex )
            {
                listPrefabGameObject.push_back( SceneInternal::PrefabGameObject{ context._listPrefabObject[prefabIndex], context._listPrefabNode[prefabIndex] } );
            }
            if ( SceneInternal::spawnNestedInstances( *_services._pAssetManager, batch, listPrefabGameObject ) == false )
                return false;
        }
        // 떠 둔 부품의 기록을 다시 세운다 — 인스턴스가 사라진 부품은 제 씬 오브젝트로 남는다.
        PrefabInstanceRegistrySubsystem& nestedParts = _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        for ( const SceneDocument::GameObjectNode& gameObjectNode : listNode )
        {
            const GameObject* pOwner = gameObjectNode._nestedOwnerFileID != 0 ? batch.findBySavedID( gameObjectNode._nestedOwnerFileID ) : nullptr;
            const GameObject* pPart  = pOwner != nullptr ? batch.findBySavedID( gameObjectNode._fileID ) : nullptr;
            if ( pPart != nullptr )
                nestedParts.registerNestedPart( pPart->getObjectID(), pOwner->getObjectID(), gameObjectNode._nestedPrefab, gameObjectNode._nestedPartKey, gameObjectNode._prefabSourceHash );
        }

        _objectManager->mergePendingAdds();
        _objectManager->flushSceneTransforms();
        return true;
    }

    bool Scene::serializeToDocument( SceneDocument& outDoc )
    {
        // 셀을 스트리밍하는 씬(쿠킹본)은 내려가 있는 셀의 씬 오브젝트를 들고 있지 않다 — 쓰면 그 씬 오브젝트가 파일에서 사라진다.
        if ( _objectManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid().isStreaming() )
        {
            SW_LOG_ERROR_ID( "Scene.SceneStreamsCellsCooked", "Scene '%#' streams cells from a cooked scene - it cannot be written as a document", _name.c_str() );
            return false;
        }

        outDoc._name          = _name;
        outDoc._sourcePath    = _sourcePath;
        outDoc._sceneSettings = _sceneSettings;
        outDoc._baseScenePath = _baseScenePath;
        outDoc._listStreamingCell.clear();
        outDoc._listGameObjectNode.clear();
        outDoc._bValid = true;

        SceneInternal::SaveInputs inputs;
        collectSavedIDMap( inputs._mapSavedID );
        ObjectSaveParams saveParams{ SerializePurpose::Authoring };
        saveParams._pMapSavedID             = &inputs._mapSavedID;
        AssetManager* const   pAssetManager = _services._pAssetManager;
        unordered_set<uint64> uniqueMember;
        for ( const auto& [objectID, member] : _mapInstanceMember )
        {
            uniqueMember.insert( objectID );
        }
        SceneInternal::prepareSavePrefabInputs( SceneIterationKey{}, *_objectManager, pAssetManager, _mapPrefabSource, uniqueMember, inputs );
        collectSceneInstanceParts( inputs._mapAnchorPart );

        // 자식 오브젝트도 자기 씬 오브젝트로 적는다. 오브젝트 상태에는 자식 목록이 없고, 자식은 자기 씬 컴포넌트의 부착 필드(부모의 파일 id)로
        // 읽은 뒤 다시 붙는다(`instantiate` 의 배치이므로 순서는 상관없다). 부모가 있는 오브젝트를 건너뛰면 계층 아래의 오브젝트가
        // 저장할 때마다 파일에서 사라진다.
        _objectManager->forEachGameObject( SceneIterationKey{}, [&]( GameObject* pGo )
        {
            if ( pGo == nullptr )
                return;
            CameraComponent* pCamera = pGo->getComponent<CameraComponent>();
            if ( pCamera != nullptr && pCamera->getRole() == CameraRole::Viewport )
                return;
            if ( ContainerUtil::contains( inputs._uniqueRespawnedPart, pGo->getObjectID() ) )
                return; // 바깥 프리팹 인스턴스가 로드할 때 다시 스폰한다
            if ( ContainerUtil::contains( _mapInstanceMember, pGo->getObjectID() ) )
                return; // 앵커가 로드할 때 다시 펼친다. 덮어쓴 것은 앵커의 `<Part>` 로 적는다
            if ( _partMembership.findInChain( pGo, PartType::SubLevel ) != nullptr )
                return; // 실행 중에 더한 하위 레벨은 이 씬 파일의 것이 아니다(세이브가 따로 싣는다)
            if ( ContainerUtil::contains( _mapStateHeldNode, _fileIDTable.findFileID( pGo->getObjectID() ) ) )
                return; // 상태를 얹지 못한 오브젝트는 읽은 원문을 아래에서 쓴다
            SceneDocument::GameObjectNode node{};
            if ( SceneInternal::writeGameObjectNode( pGo, _mapPrefabSource, inputs, saveParams, node ) )
            {
                const vector<string>* const pListLayer = _objectDataLayerTable.find( pGo->getObjectID() );
                if ( pListLayer != nullptr )
                    node._listDataLayer = *pListLayer;
                const auto instanceIt = _mapSceneInstance.find( pGo->getObjectID() );
                if ( instanceIt != _mapSceneInstance.end() )
                {
                    node._sceneInstance     = instanceIt->second._scenePath;
                    const auto anchorPartIt = inputs._mapAnchorPart.find( node._fileID );
                    if ( anchorPartIt != inputs._mapAnchorPart.end() && PrefabOverrides::appendPartOverrides( node._prefabOverrideXML, anchorPartIt->second ) == false )
                        SW_LOG_ERROR_ID( "Scene.InstancePartsNotWritten", "Scene instance overrides of '%#' could not be written - its members are saved as its scene has them", node._name );
                }
                outDoc._listGameObjectNode.push_back( std::move( node ) );
            }
        } );
        // 짓지 않은 레이어 묶음과 프리팹을 찾지 못한 씬 오브젝트는 읽은 그대로 다시 쓴다(`instantiate` 설명). 파일 id 도 그대로다. 그 자식들이 그 id 로 가리킨다.
        // 인스턴스 멤버는 쓰지 않는다 — 앵커가 다시 펼친다. 한 씬 오브젝트가 양쪽에 있으면(레이어 묶음의 프리팹을 못 찾았다) 한 번만 쓴다.
        unordered_set<uint64>                        uniqueWritten;
        vector<const SceneDocument::GameObjectNode*> listDocumentOnly;
        collectDocumentOnlyNodes( listDocumentOnly );
        for ( const SceneDocument::GameObjectNode* pNode : listDocumentOnly )
        {
            if ( pNode->_instanceAnchorFileID == 0 && uniqueWritten.insert( pNode->_fileID ).second )
                outDoc._listGameObjectNode.push_back( *pNode );
        }
        return true;
    }

    bool Scene::tryMakeInheritedDocuments( SceneDocument& inoutDoc, SceneDocument& outParent )
    {
        // 부모는 같은 직렬화기로 다시 쓴다. 손으로 쓴 부모 글과 비교하면 값이 같아도 모두 다르게 나온다.
        SceneDocument parentSource{};
        Scene         parentScene{ "SceneSave.Base", _services };
        const bool    bParentMade = parentSource.load( AssetID{ inoutDoc._baseScenePath }, SerializeFormat::XML ) && parentScene.instantiateAllDataLayers( parentSource ) && parentScene.serializeToDocument( outParent );
        if ( bParentMade == false )
            return false;

        // 바탕 — 부모 사슬에 적힌 상태에서 상태 위의 덮어쓰기를 뺀 것. 부모도 자식처럼 차이를 적은 노드일 수 있다(두 단 넘는 사슬).
        SceneDocument foundationSource = parentSource;
        bool          bParentHasDelta  = false;
        for ( SceneDocument::GameObjectNode& node : foundationSource._listGameObjectNode )
        {
            if ( node._instanceAnchorFileID != 0 || node._listInstanceOverrideXML.empty() )
                continue;
            node._listInstanceOverrideXML.clear();
            bParentHasDelta = true;
        }
        SceneDocument foundation = outParent;
        if ( bParentHasDelta )
        {
            Scene foundationScene{ "SceneSave.Foundation", _services };
            if ( foundationScene.instantiateAllDataLayers( foundationSource ) == false || foundationScene.serializeToDocument( foundation ) == false )
                return false;
        }

        const SceneInternal::NodeByFileIDMap mapFoundation = SceneInternal::makeNodeByFileIDMap( foundation );
        const SceneInternal::NodeByFileIDMap mapSource     = SceneInternal::makeNodeByFileIDMap( parentSource );
        unordered_map<uint64, size_t>        mapParentIndex;
        for ( size_t nodeIndex = 0; nodeIndex < outParent._listGameObjectNode.size(); ++nodeIndex )
        {
            SceneDocument::GameObjectNode& parentNode = outParent._listGameObjectNode[nodeIndex];
            mapParentIndex.emplace( parentNode._fileID, nodeIndex );
            const auto foundationIt = mapFoundation.find( parentNode._fileID );
            if ( foundationIt != mapFoundation.end() )
                SceneInternal::rewriteAsStateDelta( *foundationIt->second, parentScene.findLoadedStateDelta( parentNode._fileID ), parentNode );
        }

        vector<const SceneDocument::GameObjectNode*> listDocumentOnly;
        collectDocumentOnlyNodes( listDocumentOnly );
        unordered_set<uint64> uniqueDocumentOnly;
        for ( const SceneDocument::GameObjectNode* pNode : listDocumentOnly )
        {
            uniqueDocumentOnly.insert( pNode->_fileID );
        }
        for ( SceneDocument::GameObjectNode& node : inoutDoc._listGameObjectNode )
        {
            const auto foundationIt = mapFoundation.find( node._fileID );
            const auto sourceIt     = mapSource.find( node._fileID );
            const auto parentIt     = mapParentIndex.find( node._fileID );
            const bool bInherited   = foundationIt != mapFoundation.end() && sourceIt != mapSource.end() && parentIt != mapParentIndex.end();
            if ( bInherited == false )
                continue; // 자식이 더한 씬 오브젝트다
            SceneDocument::GameObjectNode&       parentNode = outParent._listGameObjectNode[parentIt->second];
            const SceneDocument::GameObjectNode& sourceNode = *sourceIt->second;
            if ( ContainerUtil::contains( uniqueDocumentOnly, node._fileID ) == false )
            {
                SceneInternal::rewriteAsStateDelta( *foundationIt->second, findLoadedStateDelta( node._fileID ), node );
            }
            else if ( node._embeddedXML == sourceNode._embeddedXML )
            {
                // 짓지 않아 읽은 원문 그대로인 노드는 부모의 원문과 견준다. 부모를 다시 쓴 글과 견주면 물려받기만 한 것도 달라 보인다.
                const bool bSameOverrides = node._prefabOverrideXML == sourceNode._prefabOverrideXML && node._listInstanceOverrideXML == sourceNode._listInstanceOverrideXML;
                node._embeddedXML         = parentNode._embeddedXML;
                if ( bSameOverrides )
                {
                    node._prefabOverrideXML       = parentNode._prefabOverrideXML;
                    node._listInstanceOverrideXML = parentNode._listInstanceOverrideXML;
                }
            }
            // 상태가 갈린 노드는 부모 파일에 적힌 덮어쓰기 원문이 이 상태 위에 얹힌다 — 그 원문과 견줘야 물려받을지 · 비울지를 바르게 적는다.
            if ( node._embeddedXML != parentNode._embeddedXML )
                parentNode._listInstanceOverrideXML = sourceNode._listInstanceOverrideXML;
        }
        return true;
    }

    string_view Scene::findLoadedStateDelta( uint64 fileID ) const
    {
        const auto deltaIt = _mapLoadedStateDelta.find( fileID );
        return deltaIt != _mapLoadedStateDelta.end() ? string_view{ deltaIt->second } : string_view{};
    }

    void Scene::collectDocumentOnlyNodes( vector<const SceneDocument::GameObjectNode*>& outListNode ) const
    {
        outListNode.clear();
        for ( const SceneDataLayerSubsystem::Group& group : _objectManager->getSubsystem<SceneDataLayerSubsystem>().getGroups() )
        {
            if ( group._bBuilt )
                continue;
            for ( const SceneDocument::GameObjectNode& node : group._listNode )
            {
                outListNode.push_back( &node );
            }
        }
        for ( const SceneDocument::GameObjectNode& unresolved : _listUnresolvedGameObject )
        {
            outListNode.push_back( &unresolved );
        }
        vector<const SceneDocument::GameObjectNode*> listStateHeld;
        collectLiveStateHeldNodes( listStateHeld );
        outListNode.insert( outListNode.end(), listStateHeld.begin(), listStateHeld.end() );
    }

    void Scene::collectLiveStateHeldNodes( vector<const SceneDocument::GameObjectNode*>& outListNode ) const
    {
        outListNode.clear();
        const GameObjectManager& objects = *_objectManager;
        // 지운 오브젝트의 원문은 쓰지 않는다. 에디터에서 지운 것이 저장 뒤 되살아나면 안 된다. 내린 레이어의 씬 오브젝트는 묶음이 문서 그대로 쓴다.
        for ( const auto& [fileID, node] : _mapStateHeldNode )
        {
            const GameObject* pGo = objects.findGameObjectByID( findObjectIDByFileID( fileID ) );
            if ( pGo != nullptr && pGo->isPendingDestroy() == false )
                outListNode.push_back( &node );
        }
        // 표의 순회 순서는 정해져 있지 않다. 파일이 저장할 때마다 흔들리지 않게 파일 id 순서로 둔다.
        VectorUtil::sort( outListNode, []( const SceneDocument::GameObjectNode* pLhs, const SceneDocument::GameObjectNode* pRhs )
        { return pLhs->_fileID < pRhs->_fileID; } );
    }

    size_t Scene::getUnresolvedGameObjectCount() const
    {
        vector<const SceneDocument::GameObjectNode*> listStateHeld;
        collectLiveStateHeldNodes( listStateHeld );
        return _listUnresolvedGameObject.size() + listStateHeld.size();
    }

    void Scene::collectSceneInstanceParts( unordered_map<uint64, vector<PrefabPartOverride>>& outMapAnchorPart )
    {
        outMapAnchorPart.clear();
        const auto addPart = [&outMapAnchorPart]( string_view partPath, const string& overrideXML )
        {
            uint64      anchorFileID{ 0 };
            string_view relativePath;
            if ( overrideXML.empty() == false && SceneDocument::splitInstancePartPath( partPath, anchorFileID, relativePath ) )
                outMapAnchorPart[anchorFileID].push_back( PrefabPartOverride{ string{ relativePath }, overrideXML } );
        };

        // 올리지 않은 멤버는 살아 있는 값이 없다 — 읽은 것을 그대로 다시 적는다. 안 그러면 레이어를 끈 채 저장할 때 덮어쓴 값을 잃는다.
        vector<const SceneDocument::GameObjectNode*> listDocumentOnly;
        collectDocumentOnlyNodes( listDocumentOnly );
        for ( const SceneDocument::GameObjectNode* pNode : listDocumentOnly )
        {
            if ( pNode->_instanceAnchorFileID != 0 )
                addPart( pNode->_instancePartPath, pNode->_instanceTopOverrideXML );
        }

        if ( _mapSceneInstance.empty() )
            return; // 멤버는 앵커 없이 적을 곳이 없다

        ObjectSavedIDMap mapSavedID;
        collectSavedIDMap( mapSavedID );
        unordered_map<uint64, uint64> mapObjectIDByFileID;
        mapObjectIDByFileID.reserve( mapSavedID.size() );
        for ( const auto& [objectID, fileID] : mapSavedID )
        {
            mapObjectIDByFileID.emplace( fileID, objectID );
        }

        // 내부 씬은 저장할 때마다 다시 읽고 임시로 짓는다 — 비교의 기준은 내부 씬의 지금 값이고, 같은 직렬화기로 쓴 글이어야 한다(프리팹 원형과 같다).
        struct InnerScene
        {
            unique_ptr<Scene>                                           _pScene;
            ObjectSavedIDMap                                            _mapSavedID;
            unordered_map<uint64, uint64>                               _mapObjectIDByFileID;
            unordered_map<string, const SceneDocument::GameObjectNode*> _mapNodeByPath;
            SceneDocument                                               _doc{};
        };
        unordered_map<string, unique_ptr<InnerScene>> mapInner;
        const auto                                    findInnerScene = [this, &mapInner]( const string& scenePath ) -> InnerScene*
        {
            const auto found = mapInner.find( scenePath );
            if ( found != mapInner.end() )
                return found->second.get();
            unique_ptr<InnerScene> pInner = make_unique<InnerScene>();
            pInner->_pScene               = make_unique<Scene>( "SceneSave.Instance", _services );
            const bool bBuilt             = pInner->_doc.load( AssetID{ scenePath }, SerializeFormat::XML ) && pInner->_pScene->instantiateAllDataLayers( pInner->_doc );
            if ( bBuilt )
            {
                pInner->_pScene->collectSavedIDMap( pInner->_mapSavedID );
                for ( const auto& [objectID, fileID] : pInner->_mapSavedID )
                {
                    pInner->_mapObjectIDByFileID.emplace( fileID, objectID );
                }
                for ( const SceneDocument::GameObjectNode& node : pInner->_doc._listGameObjectNode )
                {
                    pInner->_mapNodeByPath.emplace( node._instancePartPath.empty() ? sw::to_string( node._fileID ) : node._instancePartPath, &node );
                }
            }
            InnerScene* const pResult = bBuilt ? pInner.get() : nullptr;
            mapInner.emplace( scenePath, bBuilt ? std::move( pInner ) : unique_ptr<InnerScene>{} );
            return pResult;
        };
        // 참조를 내부 파일 id 로 적는 표다. XOR 라 범위 밖 대상도 왕복한다.
        const auto makeScopedMap = []( const ObjectSavedIDMap& mapSource, const uint64 scope, ObjectSavedIDMap& outMap )
        {
            outMap.clear();
            outMap.reserve( mapSource.size() );
            for ( const auto& [savedObjectID, fileID] : mapSource )
            {
                outMap.emplace( savedObjectID, fileID ^ scope );
            }
        };

        // 멤버마다 저장 id 표 전체를 XOR 해 다시 만들면 멤버 수 × 오브젝트 수다 — 범위(`_idScope`)가 같은 멤버를 이어 돌며 표를 한 번만 만든다(같은 앵커의 멤버가 범위를 나눈다).
        using InstanceMemberEntry = unordered_map<uint64, InstanceMember>::value_type;
        vector<const InstanceMemberEntry*> listMemberEntry;
        listMemberEntry.reserve( _mapInstanceMember.size() );
        for ( const InstanceMemberEntry& entry : _mapInstanceMember )
        {
            listMemberEntry.push_back( &entry );
        }
        VectorUtil::sort( listMemberEntry, []( const InstanceMemberEntry* pLhs, const InstanceMemberEntry* pRhs )
        { return pLhs->second._idScope != pRhs->second._idScope ? pLhs->second._idScope < pRhs->second._idScope : pLhs->first < pRhs->first; } );
        ObjectSavedIDMap  mapScopedID;
        ObjectSavedIDMap  mapInnerScopedID;
        bool              bScopedBuilt     = false;
        uint64            scopedScope      = 0;
        const InnerScene* pInnerScopedFrom = nullptr;
        uint64            innerScopedScope = 0;
        for ( const InstanceMemberEntry* pEntry : listMemberEntry )
        {
            const uint64          objectID = pEntry->first;
            const InstanceMember& member   = pEntry->second;
            const GameObject*     pMember  = _objectManager->findGameObjectByID( objectID );
            uint64                topAnchorFileID{ 0 };
            string_view           relativePath;
            const bool            bStateApplied = pMember != nullptr && ContainerUtil::contains( _mapStateHeldNode, _fileIDTable.findFileID( objectID ) ) == false;
            if ( bStateApplied == false || SceneDocument::splitInstancePartPath( member._partPath, topAnchorFileID, relativePath ) == false )
                continue; // 상태를 얹지 못한 멤버는 위에서 읽은 덮어쓰기를 그대로 적었다
            const auto topAnchorIt = mapObjectIDByFileID.find( topAnchorFileID );
            const auto instanceIt  = topAnchorIt != mapObjectIDByFileID.end() ? _mapSceneInstance.find( topAnchorIt->second ) : _mapSceneInstance.end();
            if ( instanceIt == _mapSceneInstance.end() )
                continue;
            InnerScene* const pInner = findInnerScene( instanceIt->second._scenePath );
            if ( pInner == nullptr )
                continue; // 내부 씬을 읽지 못했다 — 로더가 알렸다. 비교할 기준이 없어 앵커가 읽은 것을 아래에서 통째로 다시 적는다
            const auto innerNodeIt = ContainerUtil::find( pInner->_mapNodeByPath, relativePath );
            if ( innerNodeIt == pInner->_mapNodeByPath.end() )
                continue; // 내부 씬에서 사라졌다 — 로드가 이미 경고했다
            const SceneDocument::GameObjectNode& innerNode     = *innerNodeIt->second;
            const auto                           innerObjectIt = pInner->_mapObjectIDByFileID.find( innerNode._fileID );
            const GameObject*                    pInnerObject  = innerObjectIt != pInner->_mapObjectIDByFileID.end() ? pInner->_pScene->getObjectManager()->findGameObjectByID( innerObjectIt->second ) : nullptr;
            if ( pInnerObject == nullptr )
            {
                addPart( member._partPath, member._loadedOverrideXML ); // 내부 씬이 이 오브젝트를 짓지 못했다(프리팹 없음 — 짓기가 알렸다). 견줄 기준이 없으니 읽은 것을 지킨다
                continue;
            }

            // 멤버 이름의 앞머리(맨 위 앵커 이름)를 떼고, 앵커에 붙은 것은 적지 않는다 — 둘 다 내부 씬의 상태에 없는 것이다.
            const GameObject*                        pTopAnchor = _objectManager->findGameObjectByID( topAnchorIt->second );
            StringBuilder<constant::buffer::kMax256> namePrefix;
            if ( pTopAnchor != nullptr )
                namePrefix.appendFormat( "%#/", pTopAnchor->getName().view() );
            if ( bScopedBuilt == false || scopedScope != member._idScope )
            {
                makeScopedMap( mapSavedID, member._idScope, mapScopedID );
                bScopedBuilt = true;
                scopedScope  = member._idScope;
            }
            ObjectSaveParams params{ SerializePurpose::Authoring };
            params._pMapSavedID           = &mapScopedID;
            params._attachOwnerNamePrefix = namePrefix.view();
            const auto anchorIt           = mapObjectIDByFileID.find( member._anchorFileID );
            if ( anchorIt != mapObjectIDByFileID.end() )
                params._omitAttachToObjectID = anchorIt->second;

            if ( pInnerScopedFrom != pInner || innerScopedScope != innerNode._idScope )
            {
                makeScopedMap( pInner->_mapSavedID, innerNode._idScope, mapInnerScopedID );
                pInnerScopedFrom = pInner;
                innerScopedScope = innerNode._idScope;
            }
            ObjectSaveParams innerParams{ SerializePurpose::Authoring };
            innerParams._pMapSavedID = &mapInnerScopedID;
            const auto innerAnchorIt = pInner->_mapObjectIDByFileID.find( innerNode._instanceAnchorFileID );
            if ( innerAnchorIt != pInner->_mapObjectIDByFileID.end() )
                innerParams._omitAttachToObjectID = innerAnchorIt->second;

            string                 overrideXML;
            const expected<string> memberState = ObjectStateSerializer::save( pMember, SerializeFormat::XML, params );
            const expected<string> innerState  = ObjectStateSerializer::save( pInnerObject, SerializeFormat::XML, innerParams );
            const expected<void>   overrides   = memberState.has_value() == false ? expected<void>{ unexpected( memberState.error() ) }
                                               : innerState.has_value() == false  ? expected<void>{ unexpected( innerState.error() ) }
                                                                                  : PrefabOverrides::computeOverrides( *memberState, *innerState, overrideXML );
            if ( overrides.has_value() == false )
            {
                SW_LOG_WARNING_ID( "Scene.InstanceMemberNotDiffed", "Scene instance member '%#' could not be compared with its scene - the overrides it was loaded with are written back, its later changes are not saved: %#",
                                   pMember->getName().c_str(), overrides.error() );
                addPart( member._partPath, member._loadedOverrideXML );
                continue;
            }
            // 대상이 없는 항목은 살아 있는 값에 없다 — 읽은 것에서 다시 얹는다.
            vector<PrefabPartOverride> listLoadedPart;
            if ( PrefabOverrides::appendUnusedEntries( overrideXML, *innerState, member._loadedOverrideXML ) == false ||
                 PrefabOverrides::collectPartOverrides( member._loadedOverrideXML, listLoadedPart ) == false )
                SW_LOG_ERROR_ID( "Scene.UnusedOverridesNotKept", "'%#' 의 대상 없는 덮어쓰기를 다시 적지 못했다", pMember->getName().c_str() );
            // 부품도 내부 씬이 세운 것과 견준다. 프리팹 원형과 견주면 내부 씬이 덮어쓴 값이 바깥 씬에 박힌다. 원형 값으로 되돌린 부품은 차이가 남아야 한다.
            vector<PrefabPartOverride> listNestedPart;
            if ( PrefabCache::collectPartDifferences( *pMember, *pInnerObject, params, innerParams, listNestedPart, listLoadedPart ) == false )
            {
                SW_LOG_ERROR_ID( "Scene.InstanceMemberPartsNotDiffed", "'%#' 의 부품을 내부 씬과 견주지 못해 읽은 덮어쓰기를 그대로 적는다", pMember->getName().c_str() );
                listNestedPart = listLoadedPart;
            }
            if ( listNestedPart.empty() == false && PrefabOverrides::appendPartOverrides( overrideXML, listNestedPart ) == false )
                SW_LOG_ERROR_ID( "Scene.InstanceMemberPartsNotWritten", "Nested part overrides of '%#' could not be written - its parts are saved as the prefab has them", pMember->getName().c_str() );
            addPart( member._partPath, overrideXML );
        }
        // 내부 씬에서 사라진 오브젝트의 `<Part>` 는 그 멤버가 없다 — 맨 위 앵커가 읽은 것에서 다시 적는다.
        for ( const auto& [anchorObjectID, instance] : _mapSceneInstance )
        {
            const auto anchorFileIt   = mapSavedID.find( anchorObjectID );
            const bool bNested        = ContainerUtil::contains( _mapInstanceMember, anchorObjectID );
            const bool bWritesNothing = instance._loadedOverrideXML.empty() || bNested; // 중첩 앵커의 것은 내부 씬이 든다
            if ( bWritesNothing || anchorFileIt == mapSavedID.end() )
                continue;
            const InnerScene* const    pInner = findInnerScene( instance._scenePath );
            vector<PrefabPartOverride> listLoadedPart;
            if ( PrefabOverrides::collectPartOverrides( instance._loadedOverrideXML, listLoadedPart ) == false )
                continue; // 로드가 알린 것이다
            if ( pInner == nullptr )
            {
                outMapAnchorPart[anchorFileIt->second] = std::move( listLoadedPart ); // 멤버마다의 차이를 만들지 못했다 — 읽은 것 전체가 이 앵커의 몫이다
                continue;
            }
            for ( PrefabPartOverride& loaded : listLoadedPart )
            {
                if ( ContainerUtil::contains( pInner->_mapNodeByPath, loaded._partPath ) == false )
                    outMapAnchorPart[anchorFileIt->second].push_back( std::move( loaded ) );
            }
        }
        // 파일이 저장할 때마다 흔들리지 않게 경로 순서로 적는다(표의 순회 순서는 정해져 있지 않다).
        for ( [[maybe_unused]] auto& [anchorFileID, listPart] : outMapAnchorPart )
        {
            VectorUtil::sort( listPart, []( const PrefabPartOverride& lhs, const PrefabPartOverride& rhs )
            { return lhs._partPath < rhs._partPath; } );
        }
    }

    void Scene::collectObjectsByFileID( unordered_map<uint64, GameObject*>& outMap )
    {
        outMap.clear();
        ObjectSavedIDMap mapSavedID;
        collectSavedIDMap( mapSavedID );
        for ( const auto& [objectID, fileID] : mapSavedID )
        {
            GameObject* const pObject = _objectManager->findGameObjectByID( objectID );
            if ( pObject != nullptr )
                outMap.emplace( fileID, pObject );
        }
    }

    void Scene::collectPreloadAssetPaths( vector<string>& outListPath ) const
    {
        outListPath.clear();
        ScenePreloadList::collect( SceneIterationKey{}, *_objectManager, outListPath );
    }

    void Scene::collectSavedIDMap( ObjectSavedIDMap& outMap )
    {
        outMap.clear();

        uint64              nextFileID = computeNextFileID();
        vector<GameObject*> listObject;
        _objectManager->getAllGameObjects( SceneIterationKey{}, listObject );
        outMap.reserve( listObject.size() );
        const PrefabInstanceRegistrySubsystem& nestedParts = _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        for ( const GameObject* pGo : listObject )
        {
            if ( pGo == nullptr )
                continue;
            const uint64 knownFileID = _fileIDTable.findFileID( pGo->getObjectID() );
            if ( knownFileID != 0 )
            {
                outMap.emplace( pGo->getObjectID(), knownFileID );
                continue;
            }
            // id 를 주면 파일에 없는 것을 가리키는 참조가 적히고, 셀 나누기가 부품을 제 씬 오브젝트로 여겨 경계 · HLOD 에서 빠뜨린다.
            if ( SceneInternal::isRespawnedNestedPart( nestedParts, _mapPrefabSource, *pGo ) )
                continue;
            _fileIDTable.set( pGo->getObjectID(), nextFileID );
            outMap.emplace( pGo->getObjectID(), nextFileID );
            ++nextFileID;
        }
    }

    uint64 Scene::getOrAssignFileID( uint64 objectID )
    {
        const GameObject* pObject = _objectManager->findGameObjectByID( objectID );
        if ( pObject == nullptr )
            return 0;
        // 다시 스폰되는 부품은 파일 id 를 줘도 다음 로드에 대상이 없다. 연결을 끊은 인스턴스의 부품은 씬 오브젝트로 적히므로 id 를 받는다.
        if ( SceneInternal::isRespawnedNestedPart( _objectManager->getSubsystem<PrefabInstanceRegistrySubsystem>(), _mapPrefabSource, *pObject ) )
            return 0;
        const uint64 knownFileID = _fileIDTable.findFileID( objectID );
        if ( knownFileID != 0 )
            return knownFileID;
        const uint64 nextFileID = computeNextFileID();
        _fileIDTable.set( objectID, nextFileID );
        return nextFileID;
    }

    uint64 Scene::findFileID( uint64 objectID ) const
    {
        return _fileIDTable.findFileID( objectID );
    }

    void Scene::recordHeldFileIDs( const vector<SceneDocument::GameObjectNode>& listNode )
    {
        _fileIDTable.recordUsed( SceneDocument::computeMaxFileID( listNode ) );
        for ( const SceneDocument::GameObjectNode& node : listNode )
        {
            _fileIDTable.recordHeld( node._fileID );
        }
    }

    void Scene::rebindRestoredFileIDs( const vector<SceneDocument::StateReference>& listFileID )
    {
        // 매니저를 비우고 다시 만든 오브젝트다 — 사라진 id 의 기록은 버린다(남기면 `findObjectIDByFileID` 가 같은 파일 id 의 옛 오브젝트를 먼저 찾는다).
        const auto dropGoneFrom = [this]( const auto& mapByObjectID, auto& inoutTable )
        {
            vector<uint64> listGone;
            for ( const auto& entry : mapByObjectID )
            {
                if ( _objectManager->findGameObjectByID( entry.first ) == nullptr )
                    listGone.push_back( entry.first );
            }
            for ( const uint64 objectID : listGone )
            {
                inoutTable.erase( objectID );
            }
        };
        const auto dropGone = [&dropGoneFrom]( auto& mapByObjectID )
        { dropGoneFrom( mapByObjectID, mapByObjectID ); };
        dropGoneFrom( _fileIDTable.getFileIDs(), _fileIDTable );
        dropGone( _mapPrefabSource );
        dropGone( _mapSceneInstance );
        dropGone( _mapInstanceMember );
        dropGone( _objectDataLayerTable ); // 보관 원문(`_mapStateHeldNode`)은 파일 id 로 들어 다시 만든 오브젝트에 그대로 붙는다
        for ( const SceneDocument::StateReference& entry : listFileID )
        {
            if ( entry._fileID != 0 && _objectManager->findGameObjectByID( entry._objectID ) != nullptr )
                _fileIDTable.set( entry._objectID, entry._fileID );
        }
    }

    void Scene::PartMembership::set( const vector<uint64>& listObjectID, const Part& part )
    {
        for ( const uint64 objectID : listObjectID )
        {
            set( objectID, part );
        }
    }

    void Scene::PartMembership::erase( const vector<uint64>& listObjectID )
    {
        for ( const uint64 objectID : listObjectID )
        {
            _mapPart.erase( objectID );
        }
    }

    optional<Scene::Part> Scene::PartMembership::take( const uint64 objectID )
    {
        const auto partIt = _mapPart.find( objectID );
        if ( partIt == _mapPart.end() )
            return nullopt;
        const Part part = partIt->second;
        _mapPart.erase( partIt );
        return part;
    }

    const Scene::Part* Scene::PartMembership::find( const uint64 objectID ) const
    {
        const auto partIt = _mapPart.find( objectID );
        return partIt != _mapPart.end() ? &partIt->second : nullptr;
    }

    const Scene::Part* Scene::PartMembership::findInChain( const GameObject* pObject, const optional<PartType> type ) const
    {
        if ( _mapPart.empty() )
            return nullptr;
        for ( ; pObject != nullptr; pObject = pObject->isKeptWhenParentDestroyed() ? nullptr : pObject->getParent() )
        {
            const Part* const pPart  = find( pObject->getObjectID() );
            const bool        bAsked = pPart != nullptr && pPart->_type == type.value_or( pPart->_type );
            if ( bAsked )
                return pPart;
        }
        return nullptr;
    }

    void Scene::FileIDTable::set( uint64 objectID, uint64 fileID )
    {
        SW_ASSERT( objectID != 0 && fileID != 0 );
        erase( objectID );
        _mapObjectIDToFileID.emplace( objectID, fileID );
        _mapFileIDToObjectID[fileID] = objectID;
        const auto markIter          = _mapFileIDMark.find( fileID );
        if ( markIter != _mapFileIDMark.end() )
        {
            markIter->second &= ~SceneFileIDMark::Held;
            if ( markIter->second == SceneFileIDMark::None )
                _mapFileIDMark.erase( markIter );
        }
        recordUsed( fileID );
    }

    void Scene::FileIDTable::recordUsed( uint64 fileID )
    {
        if ( fileID > _maxUsedFileID && SceneInternal::hasFileIDMark( _mapFileIDMark, fileID, SceneFileIDMark::Wide ) == false )
            _maxUsedFileID = fileID;
    }

    void Scene::FileIDTable::recordWide( uint64 fileID )
    {
        _mapFileIDMark[fileID] |= SceneFileIDMark::Wide;
    }

    void Scene::FileIDTable::recordHeld( uint64 fileID )
    {
        if ( fileID != 0 )
            _mapFileIDMark[fileID] |= SceneFileIDMark::Held;
    }

    bool Scene::FileIDTable::isHeld( uint64 fileID ) const
    {
        return fileID != 0 && SceneInternal::hasFileIDMark( _mapFileIDMark, fileID, SceneFileIDMark::Held );
    }

    void Scene::FileIDTable::erase( uint64 objectID )
    {
        const auto fileIter = _mapObjectIDToFileID.find( objectID );
        if ( fileIter == _mapObjectIDToFileID.end() )
            return;
        const auto objectIter = _mapFileIDToObjectID.find( fileIter->second );
        if ( objectIter != _mapFileIDToObjectID.end() && objectIter->second == objectID )
            _mapFileIDToObjectID.erase( objectIter ); // 그 파일 id 를 나중에 받은 오브젝트가 있으면 그것을 둔다
        _mapObjectIDToFileID.erase( fileIter );
    }

    void Scene::FileIDTable::clear()
    {
        _mapObjectIDToFileID.clear();
        _mapFileIDToObjectID.clear();
        _mapFileIDMark.clear();
        _maxUsedFileID = 0;
    }

    uint64 Scene::FileIDTable::findFileID( uint64 objectID ) const
    {
        const auto fileIter = _mapObjectIDToFileID.find( objectID );
        return fileIter != _mapObjectIDToFileID.end() ? fileIter->second : 0;
    }

    uint64 Scene::FileIDTable::findObjectID( uint64 fileID ) const
    {
        const auto objectIter = _mapFileIDToObjectID.find( fileID );
        return objectIter != _mapFileIDToObjectID.end() ? objectIter->second : 0;
    }

    uint64 Scene::findObjectIDByFileID( uint64 fileID ) const
    {
        if ( fileID == 0 )
            return 0;
        const uint64 objectID = _fileIDTable.findObjectID( fileID );
        return objectID != 0 && _objectManager->findGameObjectByID( objectID ) != nullptr ? objectID : 0;
    }

    void Scene::removeLiveNodes( vector<SceneDocument::GameObjectNode>& inoutListNode, const uint64 keepFileID ) const
    {
        VectorUtil::removeIf( inoutListNode, [this, keepFileID]( const SceneDocument::GameObjectNode& node )
        { return node._fileID != keepFileID && findObjectIDByFileID( node._fileID ) != 0; } );
    }

    bool Scene::assignFileID( const uint64 objectID, const uint64 fileID )
    {
        const uint64 holderID     = findObjectIDByFileID( fileID );
        const bool   bIDsValid    = fileID != 0 && objectID != 0;
        const bool   bHeldByOther = holderID != 0 && holderID != objectID;
        if ( bIDsValid == false || bHeldByOther )
            return false;
        _fileIDTable.recordWide( fileID ); // 바깥이 정한 id 는 넓은 값이다
        _fileIDTable.set( objectID, fileID );
        return true;
    }

    /**
     * @brief 씬 리소스를 정리하고 머티리얼 참조를 해제합니다.
     */
    void Scene::shutdown()
    {
        _defaultMaterial->_handle.reset();
        // 셀을 버린다 — 내린 씬에 다음 갱신이 셀을 다시 짓지 않게.
        _objectManager->getSubsystem<SceneStreamingSubsystem>().endScene();
        _objectManager->getSubsystem<SceneDataLayerSubsystem>().endScene(); // 매니저 비우기(`onSceneCleared`)는 복원이라 묶음을 지킨다 — 내리는 길은 여기서 버린다
        _objectManager->getSubsystem<SceneSubLevelSubsystem>().endScene();
        _mapPrefabSource.clear();
        _mapSceneInstance.clear();
        _mapInstanceMember.clear();
        _objectDataLayerTable.clear();
        _fileIDTable.clear();
        _listUnresolvedGameObject.clear();
        _mapStateHeldNode.clear();
        _mapLoadedStateDelta.clear();
        vector<GameObject*> listGameObject;
        _objectManager->getAllGameObjects( SceneIterationKey{}, listGameObject );
        for ( GameObject* pGameObject : listGameObject )
        {
            if ( pGameObject != nullptr )
                _objectManager->removeGameObject( pGameObject, ObjectRemovalKey{} );
        }
    }

    /**
     * @brief 씬 안의 게임 오브젝트와 컴포넌트를 매 프레임 갱신합니다.
     */
    void Scene::update( GameSeconds deltaTime )
    {
        updateOriginRebase();
        // 시야를 따라가는 서비스(오디오 리스너)는 씬을 모른다 — 이번 프레임의 화면 뷰 목록을 매니저에 둔다.
        SceneViewSet& views = _objectManager->getViews();
        views.collect( getActiveGameCamera() );
        // 스트리밍 원점은 지난 프레임 끝의 뷰 자리들이다(분할 화면 · PiP 둘레도 올라 있다) — 셀은 프레임 끝(`DestroyPost`)에 오르내린다. 바깥 원점(서버의 접속자)을 쓰면 넣지 않는다.
        SceneStreamingSubsystem& streaming = _objectManager->getSubsystem<SceneStreamingSubsystem>();
        if ( streaming.hasStreamingCells() && streaming.usesExternalSources() == false )
        {
            small_vector<float3, 4> listPosition;
            for ( uint32 index = 0; index < views.getCount(); ++index )
            {
                const CameraComponent* pCamera = views.findCamera( index );
                if ( pCamera != nullptr )
                    listPosition.push_back( pCamera->getWorldPosition() );
            }
            // 곧 볼 카메라(시퀀서의 다음 컷) 둘레도 컷 전에 올린다. 화면 뷰가 하나도 없으면 더하지 않는다(지난 원점을 쓴다).
            const CameraComponent* const pPending = views.findPendingCamera();
            if ( pPending != nullptr && listPosition.empty() == false )
                listPosition.push_back( pPending->getWorldPosition() );
            if ( listPosition.empty() == false )
                (void)streaming.setCameraSources( span<const float3>( listPosition.data(), listPosition.size() ) ); // 거절은 오류로 남았고 지난 원점을 쓴다
        }
        _objectManager->update( deltaTime );
    }

    const double3& Scene::getWorldOrigin() const
    {
        return _objectManager->getWorldOrigin()._position; // 매니저는 씬과 함께 나고 사라진다
    }

    void Scene::restoreWorldOrigin( const double3& origin )
    {
        _objectManager->setWorldOrigin( origin );
    }

    bool Scene::shiftWorldOrigin( const double3& newOrigin )
    {
        // Y 는 옮기지 않는다 — 높이는 좁고, 옮기면 물 · 하늘 · 고도 설정이 절대 높이를 다시 재야 한다(언리얼도 높이 범위가 좁은 월드는 XZ 만 옮기는 설정이 흔하다).
        const double3 previous = getWorldOrigin();
        const double3 target{ newOrigin._x, previous._y, newOrigin._z };
        const float3  delta{ static_cast<float32>( previous._x - target._x ), 0.0f, static_cast<float32>( previous._z - target._z ) };
        // NaN · 무한 원점은 모든 루트 · 물리 원점 · 원점 자체에 번져 되돌릴 수 없다(NaN 은 `delta == 0` 비교도 지난다) — 옮기지 않고 알린다.
        const bool bFinite = MathUtil::isFinite( target._x ) && MathUtil::isFinite( target._z ) && MathUtil::isFinite( delta._x ) && MathUtil::isFinite( delta._z );
        if ( bFinite == false )
        {
            SW_LOG_ERROR_ID( "Scene.NonFiniteWorldOrigin", "Scene '%#': world origin shift to (%#, %#) refused - the origin or the shift is not finite (a NaN or infinite camera position?)", _name.c_str(),
                             newOrigin._x, newOrigin._z );
            return false;
        }
        if ( delta == float3{} )
            return true;
        // 지난 프레임 끝에 생겨 아직 합치지 않은 오브젝트도 옛 원점 기준이다 — 합쳐야 순회가 옮긴다(짓는 중인 셀은 숨겨 두어 합쳐지지 않고, 다 지을 때 그 원점으로 맞춘다).
        _objectManager->mergePendingAdds();
        // 순회 안에서는 옮기지 않는다(계층 · 등록 줄을 건드린다) — 루트를 먼저 모은다.
        vector<SceneComponent*> listRoot;
        _objectManager->forEachGameObject( SceneIterationKey{}, [&listRoot]( GameObject* pObject )
        {
            SceneComponent* pRoot = pObject != nullptr && pObject->getParent() == nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr && pRoot->getParent() == nullptr )
                listRoot.push_back( pRoot );
        } );
        for ( SceneComponent* pRoot : listRoot )
        {
            pRoot->teleportTo( pRoot->getWorldPosition() + delta, TeleportType::WorldOriginShift ); // 속도는 잇는다 — 떨어지던 몸은 계속 떨어진다
        }
        _objectManager->setWorldOrigin( target );
        _objectManager->flushSceneTransforms();
        _objectManager->notifyWorldOriginShifted( delta );
        SW_LOG_INFO_ID( "Scene.WorldOriginShifted", "Scene '%#' moved its world origin to (%#, %#) - %# root objects moved", _name.c_str(), target._x, target._z, static_cast<uint32>( listRoot.size() ) );
        return true;
    }

    void Scene::updateOriginRebase()
    {
        const float32 distance = _sceneSettings._originRebaseDistance;
        if ( distance <= 0.0f )
            return;
        // 서버(바깥 원점 — 관찰자가 여럿)는 옮기지 않는다: 서버 좌표는 절대이고, 클라이언트만 자기 카메라 둘레로 옮긴다(언리얼도 서버는 원점을 옮기지 않는다).
        if ( _objectManager->getSubsystem<SceneStreamingSubsystem>().usesExternalSources() )
            return;
        const CameraComponent* pCamera = getActiveGameCamera();
        if ( pCamera == nullptr )
            return;
        const float3 local = pCamera->getWorldPosition();
        if ( MathUtil::abs( local._x ) <= distance && MathUtil::abs( local._z ) <= distance )
            return;
        // 거리의 배수로 옮긴다 — 경계에서 왔다 갔다 해도 다음 옮기기까지 거리만큼 여유가 있다.
        const float64 step     = static_cast<float64>( distance );
        const double3 previous = getWorldOrigin();
        const double3 origin{ previous._x + MathUtil::snapToStep( static_cast<float64>( local._x ), step ), previous._y,
                              previous._z + MathUtil::snapToStep( static_cast<float64>( local._z ), step ) };
        (void)shiftWorldOrigin( origin );
    }

    /**
     * @brief 씬에 게임 카메라가 있는지 보고, 없으면 기본 위치에 만듭니다.
     */
    bool Scene::resolveActiveGameCamera()
    {
        // 시퀀서 카메라 컷이 먼저다(언리얼의 Camera Cut 트랙이 뷰 타깃을 덮는 것과 같다). 다음은 직접 고른 카메라, 그다음은 레지스트리의 규칙이다. 모두 없으면
        // 지난번 카메라를 그대로 둔다. 하나뿐인 게임 카메라를 끈 경우다. 그때 새로 만들거나 기본값으로 되돌리면 꺼 둔 카메라를 프레임마다
        // 옮기게 된다. 아무것도 없을 때만 만든다.
        CameraComponent* pCamera = _objectManager->getCameraRegistry().getCutCamera();
        if ( CameraRegistry::isUsableCamera( pCamera ) == false )
            pCamera = resolveCamera( _gameCameraOverride );
        if ( CameraRegistry::isUsableCamera( pCamera ) == false )
            pCamera = _objectManager->getCameraRegistry().selectCamera( CameraRole::Game );
        if ( pCamera == nullptr )
            pCamera = resolveCamera( _activeGameCamera );
        if ( pCamera == nullptr || pCamera->isPendingDestroy() )
        {
            // 기본 GameCamera 다. 이미 있으면 그대로 쓴다. `getOrCreateNamed` 는 있는 것의 위치와 렌즈를 기본값으로 되돌린다.
            GameObject*      pNamed       = _objectManager->findGameObjectByName( hashed_string( kDefaultGameCameraName ) );
            CameraComponent* pNamedCamera = ( pNamed != nullptr ) ? pNamed->getComponent<CameraComponent>() : nullptr;
            if ( pNamedCamera != nullptr && pNamedCamera->isPendingDestroy() == false )
            {
                pCamera = pNamedCamera;
            }
            else
            {
                _objectManager->flushSceneTransforms();
                pCamera = CameraComponent::getOrCreateNamed( _objectManager.get(), hashed_string( kDefaultGameCameraName ), CameraRole::Game,
                                                             float3( 0.0f, SceneInternal::kDefaultCameraHeight, SceneInternal::kDefaultCameraDistance ), float3( 0.0f, 0.0f, 0.0f ) );
                _objectManager->flushSceneTransforms();
            }
        }

        storeCameraHandle( pCamera, _activeGameCamera );
        return pCamera != nullptr;
    }

    void Scene::setActiveGameCamera( CameraComponent* pCamera )
    {
        storeCameraHandle( pCamera, _gameCameraOverride );
        storeCameraHandle( pCamera, _activeGameCamera );
    }

    CameraComponent* Scene::getActiveGameCamera() const
    {
        return resolveCamera( _activeGameCamera );
    }

    Material* Scene::getMaterial() const
    {
        return _defaultMaterial->_handle.get();
    }

    CameraComponent* Scene::resolveCamera( TComponentHandle<CameraComponent> handle ) const
    {
        return _objectManager->resolveComponent( handle );
    }

    void Scene::storeCameraHandle( CameraComponent* pCamera, TComponentHandle<CameraComponent>& outHandle )
    {
        outHandle = TComponentHandle<CameraComponent>{ pCamera };
    }

    void Scene::setGameObjectPrefabPath( uint64 objectID, string_view prefabPath, uint64 sourceHash )
    {
        setGameObjectPrefab( objectID, PlacedPrefab{ string{ prefabPath }, sourceHash } );
    }

    void Scene::setGameObjectPrefab( uint64 objectID, PlacedPrefab placed )
    {
        if ( objectID == 0 )
            return;
        if ( placed._path.empty() )
            _mapPrefabSource.erase( objectID );
        else
            _mapPrefabSource[objectID] = std::move( placed );
    }

    bool Scene::setGameObjectDataLayers( const uint64 objectID, vector<string> listLayer )
    {
        if ( ContainerUtil::contains( _mapInstanceMember, objectID ) )
            return false;
        VectorUtil::sortUnique( listLayer );
        _objectDataLayerTable.set( objectID, std::move( listLayer ) );
        return true;
    }

    string_view Scene::getSceneInstancePath( const uint64 objectID ) const
    {
        const auto it = _mapSceneInstance.find( objectID );
        return it != _mapSceneInstance.end() ? string_view{ it->second._scenePath } : string_view{};
    }

    uint64 Scene::findInstanceAnchorObjectID( const uint64 objectID ) const
    {
        const auto it = _mapInstanceMember.find( objectID );
        return it != _mapInstanceMember.end() ? findObjectIDByFileID( it->second._anchorFileID ) : 0;
    }

    const vector<string>* Scene::findGameObjectDataLayers( const uint64 objectID ) const
    {
        return _objectDataLayerTable.find( objectID );
    }

    void Scene::collectObjectsOnDataLayer( string_view name, vector<uint64>& outListObjectID ) const
    {
        outListObjectID.clear();
        for ( const auto& [objectID, listLayer] : _objectDataLayerTable )
        {
            for ( const string& layer : listLayer )
            {
                if ( layer == name )
                    outListObjectID.push_back( objectID );
            }
        }
    }

    void Scene::countObjectsPerDataLayer( unordered_map<string, uint32>& outMapCount ) const
    {
        outMapCount.clear();
        for ( const auto& [objectID, listLayer] : _objectDataLayerTable )
        {
            for ( const string& layer : listLayer )
            {
                ++outMapCount[layer];
            }
        }
    }

    Scene::AssemblySnapshot Scene::captureAssembly() const
    {
        AssemblySnapshot snapshot{};
        snapshot._sceneSettings            = _sceneSettings;
        snapshot._baseScenePath            = _baseScenePath;
        snapshot._mapSceneInstance         = _mapSceneInstance;
        snapshot._mapInstanceMember        = _mapInstanceMember;
        snapshot._mapObjectDataLayer       = _objectDataLayerTable.get();
        snapshot._fileIDTable              = _fileIDTable;
        snapshot._listUnresolvedGameObject = _listUnresolvedGameObject;
        snapshot._mapStateHeldNode         = _mapStateHeldNode;
        snapshot._mapLoadedStateDelta      = _mapLoadedStateDelta;
        snapshot._dataLayers               = _objectManager->getSubsystem<SceneDataLayerSubsystem>().captureState();
        snapshot._subLevels                = _objectManager->getSubsystem<SceneSubLevelSubsystem>().captureState();
        snapshot._worldOrigin              = getWorldOrigin();
        return snapshot;
    }

    void Scene::restoreAssembly( AssemblySnapshot snapshot )
    {
        _sceneSettings     = std::move( snapshot._sceneSettings );
        _baseScenePath     = std::move( snapshot._baseScenePath );
        _mapSceneInstance  = std::move( snapshot._mapSceneInstance );
        _mapInstanceMember = std::move( snapshot._mapInstanceMember );
        _objectDataLayerTable.assign( std::move( snapshot._mapObjectDataLayer ) );
        _fileIDTable              = std::move( snapshot._fileIDTable );
        _listUnresolvedGameObject = std::move( snapshot._listUnresolvedGameObject );
        _mapStateHeldNode         = std::move( snapshot._mapStateHeldNode );
        _mapLoadedStateDelta      = std::move( snapshot._mapLoadedStateDelta );
        restoreWorldOrigin( snapshot._worldOrigin ); // 오브젝트는 찍은 때의 자리(그 원점 기준)로 돌아온다
        _objectManager->getSubsystem<SceneDataLayerSubsystem>().restoreState( *this, _sceneSettings, std::move( snapshot._dataLayers ) );
        _objectManager->getSubsystem<SceneSubLevelSubsystem>().restoreState( *this, std::move( snapshot._subLevels ) );
    }

    uint32 Scene::remapAssetPaths( const unordered_map<string, string>& mapOldToNew )
    {
        uint32     changedCount{ 0 };
        const auto remapPath = [&mapOldToNew, &changedCount]( string& path )
        {
            if ( path.empty() )
                return;
            const auto it = mapOldToNew.find( path );
            if ( it == mapOldToNew.end() )
                return;
            path = it->second;
            ++changedCount;
        };
        remapPath( _baseScenePath );
        for ( auto& [objectID, placed] : _mapPrefabSource )
        {
            remapPath( placed._path );
        }
        for ( auto& [objectID, instance] : _mapSceneInstance )
        {
            remapPath( instance._scenePath );
        }
        // 읽은 채 든 씬 오브젝트는 저장이 그대로 다시 쓴다. 여기서 빠지면 옛 경로가 파일에 남는다.
        const auto remapNode = [&remapPath]( SceneDocument::GameObjectNode& node )
        {
            remapPath( node._prefab );
            remapPath( node._sceneInstance );
            remapPath( node._nestedPrefab );
        };
        for ( SceneDocument::GameObjectNode& node : _listUnresolvedGameObject )
        {
            remapNode( node );
        }
        for ( auto& [fileID, node] : _mapStateHeldNode )
        {
            remapNode( node );
        }
        _objectManager->getSubsystem<SceneDataLayerSubsystem>().forEachHeldNode( remapNode );
        return changedCount;
    }

    string_view Scene::getGameObjectPrefabPath( uint64 objectID ) const
    {
        const PlacedPrefab* const pPlaced = findGameObjectPrefab( objectID );
        return pPlaced != nullptr ? string_view{ pPlaced->_path } : string_view{};
    }

    const Scene::PlacedPrefab* Scene::findGameObjectPrefab( uint64 objectID ) const
    {
        const auto it = _mapPrefabSource.find( objectID );
        return it != _mapPrefabSource.end() ? &it->second : nullptr;
    }
} // namespace sw

#include "Scene.cpp.gen.inl"
