#include "pch.h"

#include "DevTools/Cook/PrefabCooker.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "DevTools/Cook/CookStore.h"

#include "Engine/Asset/AssetCookPath.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Scene/Dev/SceneCookTransform.h"

namespace sw
{
    uint32 PrefabCooker::cookAll( const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookStore& store, const uint64 reflectionDigest, uint32& outFailedCount )
    {
        outFailedCount = 0;
        if ( sourceRoot.empty() || cookedDir.empty() )
        {
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookNeedsSource", "Prefab cook needs a source root and an output directory (--cooked-dir)." );
            return 0;
        }

        vector<AbsolutePath> listFile;
        if ( AssetPaths::collectContentFiles( sourceRoot, {}, listFile ) == false )
        {
            SW_LOG_ERROR_ID( "PrefabCooker.PrefabCookCouldNot", "Prefab cook could not list '%#' - nothing is cooked", sourceRoot.str() );
            ++outFailedCount;
            return 0;
        }
        // 순서를 정한다 — 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지가 실행마다 같아야 한다.
        VectorUtil::sort( listFile );

        const string root = PathText::trimTrailingSlashes( PathText::normalizeSeparators( sourceRoot.str() ) );

        unordered_set<string> uniqueSetWrittenKey; // 중복 판정만 한다 — 출력 순서는 정렬된 `listFile` 가 정한다
        CookStats             stats;
        const CookJobDesc     desc = makeCookJobDesc( reflectionDigest );
        for ( const AbsolutePath& filePath : listFile )
        {
            const AbsolutePath normalized = filePath;
            const bool         bXML       = StringUtil::endsWith( normalized.str(), ".prefab.xml", true );
            const bool         bJSON      = StringUtil::endsWith( normalized.str(), ".prefab.json", true );
            if ( ( bXML || bJSON ) == false || normalized.str().size() <= root.size() + 1 )
                continue;

            // 출력은 `<cookedDir>/<소스 루트 기준 상대 경로>` 의 쿠킹본 이름이다 — 런타임 `loadPrefab` 과 같은 규칙 하나(`AssetCookPath`).
            const string       outputID   = AssetCookPath::toCookedPath( normalized.str().substr( root.size() + 1 ) );
            const AbsolutePath outputPath = cookedDir.join( outputID );
            const string       outputKey  = StringUtil::toLower( outputPath.c_str() );
            if ( ContainerUtil::contains( uniqueSetWrittenKey, outputKey ) )
            {
                SW_LOG_WARNING_ID( "PrefabCooker.PrefabCookWouldOverwrite", "Prefab cook: '%#' would overwrite the cooked file another source already wrote ('%#') - skipped", normalized.str(), outputPath.str() );
                ++outFailedCount;
                continue;
            }

            const CookResult result = store.cookFile( desc, outputID, outputPath, [&]()
            {
                // 중첩 인스턴스의 원본을 읽는 캐시는 작업마다 새로 둔다 — 앞 작업이 읽어 둔 원본을 쓰면 그 읽기가 이 작업의 입력에서 빠진다.
                PrefabCache nestedPrefabs;
                PrefabAsset asset;
                // 디스크로 훑은 원본이다 — 디스크 입구로 읽는다(에셋 id 입구는 팩 전용 구성에서 콘텐츠 루트 안 절대 경로를 거절한다).
                const bool bLoaded    = asset.loadFromDiskFile( normalized );
                const bool bFlattened = bLoaded && asset.isValid() && nestedPrefabs.flattenNestedInstances( asset );
                // 펼친 부품은 실행 때 이 쿠킹본에서 스폰된다 — 쿠킹 변환(구운 길 메시 …)을 여기서 건다. 씬 엔티티로 굽히는 오브젝트는 씬 쿠킹이 건다.
                const bool bTransformed = bFlattened && SceneCookTransform::applyToPrefab( asset, outputID );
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
