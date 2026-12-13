#include "pch.h"

#include "Dev/Tools/Cook/PrefabCooker.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Scene/SceneCookTransform.h"
#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/SceneCooker.h"

#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/AssetCookPath.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"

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
             * @brief 펼친 프리팹 @p asset(원본 @p source)이 쓰는 렌더 기능(`PrefabCooker::collectRenderFeatures`)을 @p featureCheck 로 대조합니다.
             * @details 대조 밖(자리 없음 · 팩이 담지 않음)이면 프리팹을 짓지 않고 true 입니다.
             */
            [[nodiscard]] static bool validateRenderFeatures( const PrefabAsset& asset, const CookSourceFile& source, const ShippedRenderFeatureCheck& featureCheck )
            {
                if ( featureCheck.shouldCheck( source.getAssetID() ) == false )
                    return true;
                vector<RenderPipelineFeature> listFeature;
                if ( PrefabCooker::collectRenderFeatures( asset, listFeature ) == false )
                {
                    SW_LOG_ERROR_ID( "PrefabCooker.RenderFeaturesNotBuilt", "Prefab cook: '%#' could not be built to check its render features", source.getPath().str() );
                    return false;
                }
                return featureCheck.validate( source.getPath().str(), listFeature );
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
            const bool  bNodeBuilt = node.isResolved() && nodeState.setNameAndState( node._name, node._resolvedStateXML, SerializeFormat::XML ) && PrefabCookerInternal::buildState( scratch, nodeState );
            if ( bNodeBuilt == false )
                return false;
        }
        SceneCooker::collectRenderFeatures( scratch, outList );
        return true;
    }

    uint32 PrefabCooker::cookAll( const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookCache& cookCache, const uint64 reflectionDigest, const ShippedRenderFeatureCheck& featureCheck,
                                  uint32& outFailedCount )
    {
        // 실행 중에 세우는 데칼(탄흔 · 피 — `DecalComponent::spawnOnSurface`)은 씬에 없고 데칼 프리팹에만 있다. 씬 쿠킹과 같은 대조(`featureCheck`)를 여기서도 건다.
        unordered_set<string> uniqueSetWrittenKey;                                            // 중복 판정만 한다 — 출력 순서는 경로순 훑기(`cookEachSource`)가 정한다
        const CookJobDesc     desc = CookJobDesc::make( CookerID::Prefab, reflectionDigest ); // 덮어쓰기 · 변형 합치기가 타입 표(필수 · 열쇠 칸)를 본다
        const CookPassResult  pass = cookCache.cookEachSource( CookPassDesc{
                                                                  sourceRoot,
                                                                  cookedDir,
                                                                   { ".prefab.xml", ".prefab.json" }
        },
                                                               [&]( const CookSourceFile& source, CookPassResult& inoutPass )
         {
            const AbsolutePath& normalized = source.getPath();

            // 출력은 `<cookedDir>/<소스 루트 기준 상대 경로>` 의 쿠킹본 이름이다 — 런타임 `loadPrefab` 과 같은 규칙 하나(`AssetCookPath`).
            const string       outputID   = AssetCookPath::toCookedPath( source.getAssetID() );
            const AbsolutePath outputPath = cookedDir.join( outputID );
            const string       outputKey  = StringUtil::toLower( outputPath.c_str() );
            if ( ContainerUtil::contains( uniqueSetWrittenKey, outputKey ) )
            {
                SW_LOG_WARNING_ID( "PrefabCooker.PrefabCookWouldOverwrite", "Prefab cook: '%#' would overwrite the cooked file another source already wrote ('%#') - skipped", normalized.str(), outputPath.str() );
                inoutPass.addFailure();
                return;
            }

            CookJobDesc sourceDesc   = desc;
            sourceDesc._settingsHash = featureCheck.mixSettingsHash( desc._settingsHash, source.getAssetID() );
            const CookResult result  = cookCache.cookFile( sourceDesc, outputID, outputPath, [&]()
              {
                // 중첩 인스턴스의 원본을 읽는 캐시는 작업마다 새로 둔다 — 앞 작업이 읽어 둔 원본을 쓰면 그 읽기가 이 작업의 입력에서 빠진다.
                PrefabCache nestedPrefabs;
                PrefabAsset asset;
                // 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다).
                const bool bLoaded    = asset.loadFromDiskFile( normalized );
                const bool bFlattened = bLoaded && asset.isValid() && nestedPrefabs.flattenNestedInstances( asset );
                // 펼친 부품은 실행 때 이 쿠킹본에서 스폰된다 — 쿠킹 변환(구운 길 메시 …)을 여기서 건다. 씬 씬 오브젝트로 굽히는 오브젝트는 씬 쿠킹이 건다.
                const bool bTransformed = bFlattened && SceneCookTransform::applyToPrefab( asset, outputID );
                if ( bTransformed && PrefabCookerInternal::validateRenderFeatures( asset, source, featureCheck ) == false )
                    return CookOutputResult::Failed;
                if ( bTransformed == false || asset.save( outputPath, SerializeFormat::Binary ) == false )
                {
                    SW_LOG_WARNING_ID( "PrefabCooker.PrefabCookFailed", "Prefab cook failed for '%#'", normalized.str() );
                    return CookOutputResult::Failed;
                }
                return CookOutputResult::Written;
            } );
            inoutPass.addOutput( result );
            if ( result == CookResult::Failed )
                return;
            uniqueSetWrittenKey.insert( outputKey );

            // 쿠킹 변환의 곁 출력(`<프리팹>.prefab.road.mesh` …)도 프리팹마다 작업 하나다. 같은 읽기 · 펼치기로 같은 부품을 짓는다.
            for ( const SceneCookTransform* pTransform : SceneCookTransform::getTransforms() )
            {
                const string       sideID     = pTransform->makeOutputID( outputID );
                const AbsolutePath sidePath   = cookedDir.join( sideID );
                const CookResult   sideResult = cookCache.cookFile( CookJobDesc::make( pTransform->_cooker, reflectionDigest ), sideID, sidePath, [&]()
                   {
                    PrefabCache nestedPrefabs;
                    PrefabAsset asset;
                    const bool  bFlattened = asset.loadFromDiskFile( normalized ) && asset.isValid() && nestedPrefabs.flattenNestedInstances( asset );
                    if ( bFlattened == false )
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
                inoutPass.addSideOutput( sideResult );
            }
        } );
        outFailedCount             = pass._failedCount;
        if ( pass._status == CookPassStatus::NoCookedDir || pass._status == CookPassStatus::NoSourceRoot )
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookNeedsSource", "Prefab cook needs a source root and an output directory (--cooked-dir)." );
        else if ( pass._status == CookPassStatus::ListFailed )
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookCouldNot", "Prefab cook could not list '%#' - nothing is cooked", sourceRoot.str() );
        else
            SW_LOG_INFO_ID( "PrefabCooker.PrefabCookReusedDDC", "Prefab cook: %# reused from the DDC, %# cooked", pass._stats._reusedCount, pass._stats._cookedCount );
        return pass._stats.getWrittenCount();
    }
} // namespace sw
