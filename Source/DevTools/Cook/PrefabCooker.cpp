#include "pch.h"

#include "DevTools/Cook/PrefabCooker.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/HashUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "DevTools/Cook/CookStore.h"
#include "DevTools/Cook/SceneCooker.h"

#include "Engine/Asset/AssetCookPath.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Scene/Dev/SceneCookTransform.h"

namespace sw
{
    namespace
    {
        struct PrefabCookerInternal
        {
            /** @brief 상태 @p state 를 @p scratch 의 새 오브젝트에 읽습니다. 빈 상태는 짓지 않고 true 입니다. */
            [[nodiscard]] static bool buildState( GameObjectManager& scratch, const PrefabAsset& state )
            {
                if ( StringUtil::trim( state.getStateData() ).empty() )
                    return true;
                GameObject* const pObject = scratch.createGameObject( hashed_string( "PrefabCooker.RenderFeatures" ) );
                return pObject != nullptr && state.applyStateTo( pObject );
            }

            /**
             * @brief 펼친 프리팹 @p asset 이 쓰는 렌더 기능(`PrefabCooker::collectRenderFeatures`)이 배포 계열에서 빠지는 자리(@p listGap)에 걸리면 자리마다 오류를 남기고 false 입니다.
             * @details 자리가 없으면(늘 그래야 한다) 프리팹을 짓지 않고 true 입니다.
             */
            [[nodiscard]] static bool validateRenderFeatures( const PrefabAsset& asset, string_view prefabPath, const vector<SceneRenderFeatureGap>& listGap )
            {
                if ( listGap.empty() )
                    return true;
                vector<RenderPipelineFeature> listFeature;
                if ( PrefabCooker::collectRenderFeatures( asset, listFeature ) == false )
                {
                    SW_LOG_ERROR_ID( "PrefabCooker.RenderFeaturesNotBuilt", "Prefab cook: '%#' could not be built to check its render features", prefabPath );
                    return false;
                }
                bool bValid = true;
                for ( const SceneRenderFeatureGap& gap : listGap )
                {
                    if ( VectorUtil::contains( listFeature, gap._feature ) == false )
                        continue;
                    SW_LOG_ERROR_ID( "PrefabCooker.PrefabFeatureNotDrawn",
                                     "Prefab cook: '%#' uses %# but the shipped pipeline '%#' (render layer '%#') has no pass for it - require the feature in the pack (gamesettings.xml _listRequiredRenderFeature) or add the pass to that pipeline",
                                     prefabPath, getEnumName( gap._feature ), gap._pipelinePath, gap._layerName );
                    bValid = false;
                }
                return bValid;
            }
        };
    } // namespace

    bool PrefabCooker::collectRenderFeatures( const PrefabAsset& asset, vector<RenderPipelineFeature>& outList )
    {
        // 중첩 노드는 `PrefabCache::flattenNestedInstances` 가 순환을 막으며 원본의 중첩까지 뒤 노드로 펼쳐 두었다 — 여기서 다시 따라가지 않는다.
        // 노드는 펼친 상태 글로 짓는다. 쿠킹 변환이 자산을 고치면 스폰 원형이 버려진다(`PrefabAsset::discardSpawnTemplate`).
        GameObjectManager scratch;
        if ( PrefabCookerInternal::buildState( scratch, asset ) == false )
            return false;
        for ( const PrefabInstanceNode& node : asset.getNestedInstances() )
        {
            PrefabAsset nodeState;
            if ( node.isResolved() == false || nodeState.setNameAndState( node._name, node._resolvedStateXML, PrefabStateFormat::XML ) == false ||
                 PrefabCookerInternal::buildState( scratch, nodeState ) == false )
                return false;
        }
        SceneCooker::collectRenderFeatures( scratch, outList );
        return true;
    }

    uint32 PrefabCooker::cookAll( const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookStore& store, const uint64 reflectionDigest, const unordered_set<string>* pReachedAsset,
                                  uint32& outFailedCount )
    {
        outFailedCount = 0;
        if ( sourceRoot.empty() || cookedDir.empty() )
        {
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookNeedsSource", "Prefab cook needs a source root and an output directory (--cooked-dir)." );
            return 0;
        }

        // 경로순이다 — 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지가 실행마다 같아야 한다.
        vector<CookSourceFile> listSource;
        if ( AssetCookPath::collectFilesToCook( sourceRoot, engine::getSubsystem<GameConfig>()._packRoot.get(), { ".prefab.xml", ".prefab.json" }, listSource ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookCouldNot", "Prefab cook could not list '%#' - nothing is cooked", sourceRoot.str() );
            ++outFailedCount;
            return 0;
        }

        // 실행 중에 세우는 데칼(탄흔 · 피 — `DecalComponent::spawnOnSurface`)은 씬에 없고 데칼 프리팹에만 있다. 씬 쿠킹과 같은 자리를 여기서도 본다.
        vector<SceneRenderFeatureGap> listGap;
        if ( SceneCooker::findShippedMissingRenderFeatures( listGap ) == false )
        {
            ++outFailedCount;
            return 0;
        }
        const vector<SceneRenderFeatureGap> listNoGap;
        unordered_set<string>               uniqueSetWrittenKey; // 중복 판정만 한다 — 출력 순서는 정렬된 `listSource` 가 정한다
        CookStats                           stats;
        CookJobDesc                         desc = makeCookJobDesc( reflectionDigest );
        for ( const SceneRenderFeatureGap& gap : listGap ) // 설정 파일은 작업 입력이 아니다. 자리가 생기면 이미 구운 프리팹도 다시 검사한다
            desc._settingsHash = HashUtil::combine( desc._settingsHash, static_cast<uint64>( gap._feature ) + 1u );
        for ( const CookSourceFile& source : listSource )
        {
            const AbsolutePath& normalized = source.getPath();

            // 출력은 `<cookedDir>/<소스 루트 기준 상대 경로>` 의 쿠킹본 이름이다 — 런타임 `loadPrefab` 과 같은 규칙 하나(`AssetCookPath`).
            const string       outputID   = AssetCookPath::toCookedPath( source.getAssetID() );
            const AbsolutePath outputPath = cookedDir.join( outputID );
            const string       outputKey  = StringUtil::toLower( outputPath.c_str() );
            if ( ContainerUtil::contains( uniqueSetWrittenKey, outputKey ) )
            {
                SW_LOG_WARNING_ID( "PrefabCooker.PrefabCookWouldOverwrite", "Prefab cook: '%#' would overwrite the cooked file another source already wrote ('%#') - skipped", normalized.str(), outputPath.str() );
                ++outFailedCount;
                continue;
            }

            // 팩이 담지 않는 프리팹은 기능을 대조하지 않는다. 대조했는지가 작업 키에 들어, 팩이 새로 닿게 된 프리팹은 이미 구웠어도 다시 검사된다.
            const bool                           bReached      = pReachedAsset == nullptr || ContainerUtil::contains( *pReachedAsset, source.getAssetID() );
            const vector<SceneRenderFeatureGap>& listSourceGap = bReached ? listGap : listNoGap;
            CookJobDesc                          sourceDesc    = desc;
            sourceDesc._settingsHash                           = listGap.empty() ? desc._settingsHash : HashUtil::combine( desc._settingsHash, bReached ? uint64{ 1 } : uint64{ 2 } );
            const CookResult result = store.cookFile( sourceDesc, outputID, outputPath, [&]()
                                      {
                // 중첩 인스턴스의 원본을 읽는 캐시는 작업마다 새로 둔다 — 앞 작업이 읽어 둔 원본을 쓰면 그 읽기가 이 작업의 입력에서 빠진다.
                PrefabCache nestedPrefabs;
                PrefabAsset asset;
                // 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다).
                const bool bLoaded    = asset.loadFromDiskFile( normalized );
                const bool bFlattened = bLoaded && asset.isValid() && nestedPrefabs.flattenNestedInstances( asset );
                // 펼친 부품은 실행 때 이 쿠킹본에서 스폰된다 — 쿠킹 변환(구운 길 메시 …)을 여기서 건다. 씬 엔티티로 굽히는 오브젝트는 씬 쿠킹이 건다.
                const bool bTransformed = bFlattened && SceneCookTransform::applyToPrefab( asset, outputID );
                if ( bTransformed && PrefabCookerInternal::validateRenderFeatures( asset, normalized.str(), listSourceGap ) == false )
                    return CookOutputResult::Failed;
                if ( bTransformed == false || asset.saveToBinaryFile( outputPath ) == false )
                {
                    SW_LOG_WARNING_ID( "PrefabCooker.PrefabCookFailed", "Prefab cook failed for '%#'", normalized.str() );
                    return CookOutputResult::Failed;
                }
                return CookOutputResult::Written;
            } );
            if ( result == CookResult::Failed )
            {
                ++outFailedCount;
                continue;
            }
            uniqueSetWrittenKey.insert( outputKey );
            stats.add( result );

            // 쿠킹 변환의 곁 출력(`<프리팹>.prefab.road.mesh` …)도 프리팹마다 작업 하나다. 같은 읽기 · 펼치기로 같은 부품을 짓는다.
            for ( const SceneCookTransform* pTransform : SceneCookTransform::getTransforms() )
            {
                const string       sideID     = pTransform->makeOutputID( outputID );
                const AbsolutePath sidePath   = cookedDir.join( sideID );
                const CookResult   sideResult = store.cookFile( pTransform->makeCookJobDesc( reflectionDigest ), sideID, sidePath, [&]()
                  {
                    PrefabCache nestedPrefabs;
                    PrefabAsset asset;
                    if ( asset.loadFromDiskFile( normalized ) == false || asset.isValid() == false || nestedPrefabs.flattenNestedInstances( asset ) == false )
                        return CookOutputResult::Failed; // 위 프리팹 쿠킹과 같은 읽기다 — 거기서 이미 성공했다
                    switch ( pTransform->writePrefabOutput( asset, sidePath ) )
                    {
                        case CookOutputResult::Written:
                            return CookOutputResult::Written;
                        case CookOutputResult::Skipped:
                            return CookOutputResult::Skipped;
                        case CookOutputResult::Failed:
                            break;
                    }
                    return CookOutputResult::Failed;
                } );
                outFailedCount += sideResult == CookResult::Failed ? 1u : 0u;
            }
        }
        SW_LOG_INFO_ID( "PrefabCooker.PrefabCookReusedDDC", "Prefab cook: %# reused from the DDC, %# cooked", stats._reusedCount, stats._cookedCount );
        return stats.getWrittenCount();
    }

    CookJobDesc PrefabCooker::makeCookJobDesc( const uint64 reflectionDigest )
    {
        CookJobDesc desc;
        desc._cookerName   = "Prefab";
        desc._codeDigest   = CookCodeDigest::find( "Prefab" );
        desc._target       = "Any";
        desc._settingsHash = reflectionDigest; // 덮어쓰기 · 변형 합치기가 타입 표(필수 · 열쇠 칸)를 본다
        return desc;
    }
} // namespace sw
