#include "pch.h"

#include "Dev/Tools/Cook/PrefabCooker.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/World/Scene/SceneCookProcessor.h"
#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"
#include "Dev/Tools/Cook/SceneCooker.h"

#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

namespace sw
{
    namespace
    {
        struct PrefabCookerInternal
        {
            /** @brief 상태 @p state 를 @p scratch 의 새 오브젝트에 읽습니다. 빈 상태는 짓지 않고 true 입니다. */
            [[nodiscard]] static bool instantiateState( GameObjectManager& scratch, const PrefabAsset& state )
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

        /**
         * @brief 프리팹 하나를 읽고 펼친 것을 그 프리팹을 굽는 작업들(프리팹 쿠킹본 · 곁 출력 변환마다 하나)이 나눠 쓰는 묶음입니다 — 작업마다 같은 프리팹을 다시 읽고 펼치던 것을 줄인다.
         * @details 처음 부르는 작업 안에서 짓는다(캐시가 맞으면 아무도 안 불러 짓지 않는다). 읽은 입력(프리팹 · 중첩 원본)은 안쪽 작업으로 받아 두었다가 부르는 작업마다
         *          다시 기록한다(`LocalizationSourceCache` 와 같다). 중첩 원본 캐시는 이 묶음이 든다. 쿠킹본 작업은 변환이 자산을 고치므로 복사본을 받는다.
         */
        struct PrefabSourceCache
        {
            PrefabCache       _nestedPrefabs;
            PrefabAsset       _asset;
            vector<CookInput> _listInput{};
            bool              _bFlattened{ false };
            bool              _bTried{ false };

            /** @brief 펼친 프리팹의 복사본을 @p outAsset 에 받습니다(쿠킹 작업 @p desc 안에서 부른다). 읽지 못했으면 false 입니다(`loadFromFile` 이 까닭을 남겼다). */
            [[nodiscard]] bool copyFlattened( const CookJobDesc& desc, const AbsolutePath& prefabPath, PrefabAsset& outAsset )
            {
                if ( loadFlattened( desc, prefabPath ) == false )
                    return false;
                outAsset = _asset;
                return true;
            }

            /** @brief 변환 @p transform 의 곁 출력을 @p outputPath 에 씁니다(쿠킹 작업 @p desc 안에서 부른다). 읽지 못하면 `Failed` 입니다(프리팹 쿠킹이 같은 읽기로 이미 알렸다). */
            CookOutputResult write( const CookJobDesc& desc, const AbsolutePath& prefabPath, const SceneCookProcessor& transform, const AbsolutePath& outputPath )
            {
                if ( loadFlattened( desc, prefabPath ) == false )
                    return CookOutputResult::Failed;
                return transform.writePrefabOutput( _asset, outputPath );
            }

        private:
            /** @brief 처음 한 번 읽고 펼칩니다. 부르는 작업마다 읽은 입력을 그 작업에 기록합니다. */
            [[nodiscard]] bool loadFlattened( const CookJobDesc& desc, const AbsolutePath& prefabPath )
            {
                if ( _bTried == false )
                {
                    _bTried = true;
                    CookJob buildJob{ desc }; // 안쪽 작업이라 읽기가 지금 작업에도 기록된다
                    _bFlattened = _asset.loadFromFile( prefabPath ) && _asset.isValid() && _nestedPrefabs.flattenNestedInstances( _asset );
                    _listInput  = buildJob.getInputs();
                }
                CookJob::replayInputs( _listInput );
                return _bFlattened;
            }
        };
    } // namespace

    bool PrefabCooker::collectRenderFeatures( const PrefabAsset& asset, vector<RenderPipelineFeature>& outList )
    {
        // 중첩 노드는 `PrefabCache::flattenNestedInstances` 가 순환을 막으며 원본의 중첩까지 뒤 노드로 펼쳐 두었다 — 여기서 다시 따라가지 않는다.
        // 노드는 펼친 상태 글로 짓는다. 쿠킹 변환이 자산을 고치면 스폰 원형이 버려진다(`PrefabAsset::discardSpawnTemplate`).
        // 씬 밖 매니저다 — 타입별 버킷 순회는 등록 훅 없이도 컴포넌트를 본다(훅이 엔진 서비스에 남기는 흔적이 없다).
        GameObjectManager scratch( GameObjectManager::TransientTag{} );
        if ( PrefabCookerInternal::instantiateState( scratch, asset ) == false )
            return false;
        for ( const PrefabInstanceNode& node : asset.getNestedInstances() )
        {
            PrefabAsset nodeState;
            const bool  bNodeBuilt = node.isResolved() && nodeState.setNameAndState( node._name, node._resolvedStateXML, SerializeFormat::XML ) && PrefabCookerInternal::instantiateState( scratch, nodeState );
            if ( bNodeBuilt == false )
                return false;
        }
        SceneCooker::collectRenderFeatures( scratch, outList );
        return true;
    }

    CookStageResult PrefabCooker::cookAll( const CookStageContext& context )
    {
        const AbsolutePath&              cookedDir        = context._cookedDir;
        const CookCache&                 cookCache        = context._cookCache;
        const uint64                     reflectionDigest = context._reflectionDigest;
        const ShippedRenderFeatureCheck& featureCheck     = context._featureCheck;
        // 실행 중에 세우는 데칼(탄흔 · 피 — `DecalComponent::spawnOnSurface`)은 씬에 없고 데칼 프리팹에만 있다. 씬 쿠킹과 같은 대조(`featureCheck`)를 여기서도 건다.
        const CookJobDesc   desc = CookJobDesc::make( CookerID::Prefab, reflectionDigest ); // 덮어쓰기 · 변형 합치기가 타입 표(필수 · 열쇠 칸)를 본다
        vector<string_view> listSourceSuffix;
        AssetCookPath::appendSourceSuffixes( PrefabAsset::kAssetType, listSourceSuffix );
        const CookCache::PassResult pass = cookCache.cookEachSource( CookPassDesc{ context._contentRoot, cookedDir, listSourceSuffix }, [&]( const CookSourceFile& source, CookCache::PassResult& inoutPass )
        {
            const AbsolutePath& normalized = source.getPath();

            // 출력은 `<cookedDir>/<소스 루트 기준 상대 경로>` 의 쿠킹본 이름이다 — 런타임 `loadPrefab` 과 같은 규칙 하나(`AssetCookPath`).
            const string outputID = AssetCookPath::toCookedPath( source.getAssetID() );
            if ( inoutPass.claimOutput( outputID, source.getAssetID() ) == false )
                return; // 다른 원본이 같은 쿠킹본을 굽는다
            const AbsolutePath outputPath = cookedDir.join( outputID );

            // 쿠킹본과 곁 출력 작업이 같은 프리팹 읽기 · 펼치기를 나눠 쓴다. 읽은 입력은 작업마다 다시 기록돼 중첩 원본이 바뀌어도 모두 다시 굽는다.
            PrefabSourceCache sourceMount;
            CookJobDesc       sourceDesc = desc;
            sourceDesc._settingsHash     = featureCheck.mixSettingsHash( desc._settingsHash, source.getAssetID() );
            const CookResult result      = cookCache.cookFile( sourceDesc, outputID, outputPath, [&]
            {
                // 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다).
                PrefabAsset asset;
                const bool  bFlattened = sourceMount.copyFlattened( sourceDesc, normalized, asset );
                // 펼친 부품은 실행 때 이 쿠킹본에서 스폰된다 — 쿠킹 변환(구운 길 메시 …)을 여기서 건다. 씬 오브젝트로 굽히는 오브젝트는 씬 쿠킹이 건다.
                const bool bTransformed = bFlattened && SceneCookProcessor::applyToPrefab( asset, outputID );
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

            // 쿠킹 변환의 곁 출력(`<프리팹>.prefab.road.mesh` …)도 프리팹마다 작업 하나다. 같은 읽기 · 펼치기로 같은 부품을 짓는다.
            for ( const SceneCookProcessor* pTransform : SceneCookProcessor::getTransforms() )
            {
                const string       sideID     = pTransform->makeOutputID( outputID );
                const AbsolutePath sidePath   = cookedDir.join( sideID );
                const CookJobDesc  sideDesc   = CookJobDesc::make( pTransform->_cooker, reflectionDigest );
                const CookResult   sideResult = cookCache.cookFile( sideDesc, sideID, sidePath, [&]
                { return sourceMount.write( sideDesc, normalized, *pTransform, sidePath ); } );
                inoutPass.addSideOutput( sideResult );
            }
        } );
        CookStageResult             result;
        result._writtenCount = pass.report( "Prefab cook", context._contentRoot, result._failedCount );
        return result;
    }

    SW_STATIC_REGISTRATION( cookStage, CookStage, CookStageAutoRegister, prefabs, "prefabs", 200, SW_FALSE, &PrefabCooker::cookAll );
} // namespace sw
