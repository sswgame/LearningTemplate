#include "pch.h"

#include "Dev/Tools/Cook/PackSceneChunkPlan.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/World/Scene/SceneDocument.h"

namespace sw
{
    namespace
    {
        struct PackSceneChunkPlanInternal
        {
            static constexpr string_view kChunkPrefix = "scene_";
            static constexpr string_view kMapsFolder  = "/maps/";

            static bool isNameLetter( const utf8 letter ) { return CharUtil::isLower( letter ) || CharUtil::isDigit( letter ); }
        };
    } // namespace

    string PackSceneChunkPlan::makeSceneChunkName( string_view sceneID )
    {
        using Internal          = PackSceneChunkPlanInternal;
        const string normalized = StringUtil::toLower( sceneID );
        // 저작본 접미사와 맵 폴더(모든 씬에 같다)를 떼고, 게임 씬은 `game/` 머리도 뗀다(`game/maps/hub/level2` → `hub_level2`). 다른 도메인은 머리를 남겨 게임 씬 이름과 겹치지 않는다.
        const string_view stem = SceneDocument::kAssetType.findStem( normalized, { AssetSuffixRole::CookSource } );
        string            body{ stem.empty() ? string_view( normalized ) : stem };
        const size_t      maps = body.find( Internal::kMapsFolder.data(), 0, Internal::kMapsFolder.size() );
        if ( maps != string::npos )
            body.replace( maps, Internal::kMapsFolder.size(), "/" );
        const string_view underGame = AssetPaths::findUnderDomain( body, constant::path::kGamePack );
        string            name{ Internal::kChunkPrefix };
        for ( const utf8 letter : underGame.empty() ? string_view( body ) : underGame )
        {
            name.push_back( Internal::isNameLetter( letter ) ? letter : '_' );
        }
        return name;
    }

    expected<PackSceneChunkPlan> PackSceneChunkPlan::plan( const unordered_set<string>& startupSet, const vector<PackSceneDependency>& scenes )
    {
        PackSceneChunkPlan   result;
        const expected<void> appended = result.append( startupSet, scenes );
        if ( appended.has_value() == false )
            return unexpected( appended.error() );
        return result;
    }

    expected<void> PackSceneChunkPlan::append( const unordered_set<string>& startupSet, const vector<PackSceneDependency>& scenes )
    {
        // 씬 이름이 겹치면 두 씬의 에셋이 한 청크에 섞여 한쪽을 열 때 다른 쪽까지 받는다 — 이름을 바꾸게 멈춘다.
        unordered_map<string, string> nameSceneMap;
        unordered_map<string, string> sceneNameMap; // 씬 id → 청크 이름 — 에셋마다 이름을 다시 짓지 않는다
        for ( const PackSceneDependency& scene : scenes )
        {
            string name                    = makeSceneChunkName( scene._sceneID );
            const auto [itName, bInserted] = nameSceneMap.try_emplace( name, scene._sceneID );
            if ( bInserted == false && itName->second != scene._sceneID )
            {
                StringBuilder<constant::buffer::kMax512> detail;
                detail.appendFormat( "%# / %#", itName->second, scene._sceneID );
                return unexpected( Error{ ErrorKind::InvalidArgument, "two scenes make the same pack chunk name - rename one", detail.view() } );
            }
            sceneNameMap.try_emplace( scene._sceneID, std::move( name ) );
        }

        // 에셋마다 쓰는 씬을 센다(기동 필수와 이미 놓인 에셋은 셈하지 않는다). 새 자리는 다 센 뒤에 적어, 세는 동안의 "이미 놓임" 은 부르기 전의 계획이다.
        unordered_map<string, string> firstSceneMap;
        unordered_set<string>         sharedSet;
        for ( const PackSceneDependency& scene : scenes )
        {
            for ( const string& assetID : scene._reachedSet )
            {
                const bool bPlaced = ContainerUtil::contains( startupSet, assetID ) || ContainerUtil::contains( _assetChunkMap, assetID );
                if ( bPlaced )
                    continue;
                const auto [itAsset, bInserted] = firstSceneMap.try_emplace( assetID, scene._sceneID );
                if ( bInserted == false && itAsset->second != scene._sceneID )
                    sharedSet.insert( assetID );
            }
        }
        for ( const auto& [assetID, sceneID] : firstSceneMap )
        {
            _assetChunkMap.emplace( assetID, ContainerUtil::contains( sharedSet, assetID ) ? string( kSharedChunk ) : sceneNameMap.find( sceneID )->second );
        }
        return {};
    }

    vector<PackSceneEntry> PackSceneChunkPlan::makeSceneChunks( const vector<PackSceneDependency>& scenes, const unordered_map<string, string>& assetChunkMap )
    {
        vector<PackSceneEntry> results;
        for ( const PackSceneDependency& scene : scenes )
        {
            unordered_set<string> chunkSet;
            for ( const string& assetID : scene._reachedSet )
            {
                const auto itChunk = assetChunkMap.find( assetID );
                if ( itChunk != assetChunkMap.end() && itChunk->second.empty() == false )
                    chunkSet.insert( itChunk->second );
            }
            PackSceneEntry& entry = results.emplace_back();
            entry._sceneID        = scene._sceneID;
            entry._chunkList.assign( chunkSet.begin(), chunkSet.end() );
            VectorUtil::sort( entry._chunkList );
        }
        VectorUtil::sort( results, []( const PackSceneEntry& left, const PackSceneEntry& right )
        { return left._sceneID < right._sceneID; } );
        return results;
    }

    vector<PackChunkIssue> PackSceneChunkPlan::findUncovered( const vector<PackSceneDependency>& scenes, const unordered_map<string, string>& assetChunkMap,
                                                              const vector<PackSceneEntry>& sceneChunks )
    {
        unordered_map<string, const PackSceneEntry*> sceneEntryMap; // 씬마다 목록 전체를 훑지 않는다
        for ( const PackSceneEntry& entry : sceneChunks )
        {
            sceneEntryMap[entry._sceneID] = &entry;
        }
        vector<PackChunkIssue> issues;
        for ( const PackSceneDependency& scene : scenes )
        {
            const auto                  entryIter = sceneEntryMap.find( scene._sceneID );
            const PackSceneEntry* const pEntry    = entryIter != sceneEntryMap.end() ? entryIter->second : nullptr;
            for ( const string& assetID : scene._reachedSet )
            {
                const auto   itChunk  = assetChunkMap.find( assetID );
                const bool   bPacked  = itChunk != assetChunkMap.end();
                const string chunk    = bPacked ? itChunk->second : string{};
                const bool   bStartup = bPacked && chunk.empty();
                const bool   bListed  = bPacked && pEntry != nullptr && VectorUtil::contains( pEntry->_chunkList, chunk );
                if ( bStartup == false && bListed == false )
                    issues.push_back( PackChunkIssue{ scene._sceneID, assetID, chunk } );
            }
        }
        VectorUtil::sort( issues, []( const PackChunkIssue& left, const PackChunkIssue& right )
        { return left._sceneID != right._sceneID ? left._sceneID < right._sceneID : left._assetID < right._assetID; } );
        return issues;
    }
} // namespace sw
