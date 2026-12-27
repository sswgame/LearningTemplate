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

    expected<PackSceneChunkPlan> PackSceneChunkPlan::plan( const unordered_set<string>& uniqueStartup, const vector<PackSceneDependency>& listScene )
    {
        PackSceneChunkPlan   result;
        const expected<void> appended = result.append( uniqueStartup, listScene );
        if ( appended.has_value() == false )
            return unexpected( appended.error() );
        return result;
    }

    expected<void> PackSceneChunkPlan::append( const unordered_set<string>& uniqueStartup, const vector<PackSceneDependency>& listScene )
    {
        // 씬 이름이 겹치면 두 씬의 에셋이 한 청크에 섞여 한쪽을 열 때 다른 쪽까지 받는다 — 이름을 바꾸게 멈춘다.
        unordered_map<string, string> mapNameScene;
        unordered_map<string, string> mapSceneName; // 씬 id → 청크 이름 — 에셋마다 이름을 다시 짓지 않는다
        for ( const PackSceneDependency& scene : listScene )
        {
            string name                    = makeSceneChunkName( scene._sceneID );
            const auto [itName, bInserted] = mapNameScene.try_emplace( name, scene._sceneID );
            if ( bInserted == false && itName->second != scene._sceneID )
            {
                StringBuilder<constant::buffer::kMax512> detail;
                detail.appendFormat( "%# / %#", itName->second, scene._sceneID );
                return unexpected( Error{ ErrorKind::InvalidArgument, "two scenes make the same pack chunk name - rename one", detail.view() } );
            }
            mapSceneName.try_emplace( scene._sceneID, std::move( name ) );
        }

        // 에셋마다 쓰는 씬을 센다(기동 필수와 이미 놓인 에셋은 셈하지 않는다). 새 자리는 다 센 뒤에 적어, 세는 동안의 "이미 놓임" 은 부르기 전의 계획이다.
        unordered_map<string, string> mapFirstScene;
        unordered_set<string>         uniqueShared;
        for ( const PackSceneDependency& scene : listScene )
        {
            for ( const string& assetID : scene._uniqueReached )
            {
                const bool bPlaced = ContainerUtil::contains( uniqueStartup, assetID ) || ContainerUtil::contains( _mapAssetChunk, assetID );
                if ( bPlaced )
                    continue;
                const auto [itAsset, bInserted] = mapFirstScene.try_emplace( assetID, scene._sceneID );
                if ( bInserted == false && itAsset->second != scene._sceneID )
                    uniqueShared.insert( assetID );
            }
        }
        for ( const auto& [assetID, sceneID] : mapFirstScene )
        {
            _mapAssetChunk.emplace( assetID, ContainerUtil::contains( uniqueShared, assetID ) ? string( kSharedChunk ) : mapSceneName.find( sceneID )->second );
        }
        return {};
    }

    vector<PackSceneEntry> PackSceneChunkPlan::makeSceneChunks( const vector<PackSceneDependency>& listScene, const unordered_map<string, string>& mapAssetChunk )
    {
        vector<PackSceneEntry> listResult;
        for ( const PackSceneDependency& scene : listScene )
        {
            unordered_set<string> uniqueChunk;
            for ( const string& assetID : scene._uniqueReached )
            {
                const auto itChunk = mapAssetChunk.find( assetID );
                if ( itChunk != mapAssetChunk.end() && itChunk->second.empty() == false )
                    uniqueChunk.insert( itChunk->second );
            }
            PackSceneEntry& entry = listResult.emplace_back();
            entry._sceneID        = scene._sceneID;
            entry._listChunk.assign( uniqueChunk.begin(), uniqueChunk.end() );
            VectorUtil::sort( entry._listChunk );
        }
        VectorUtil::sort( listResult, []( const PackSceneEntry& left, const PackSceneEntry& right )
        { return left._sceneID < right._sceneID; } );
        return listResult;
    }

    vector<PackChunkIssue> PackSceneChunkPlan::findUncovered( const vector<PackSceneDependency>& listScene, const unordered_map<string, string>& mapAssetChunk,
                                                              const vector<PackSceneEntry>& listSceneChunk )
    {
        unordered_map<string, const PackSceneEntry*> mapSceneEntry; // 씬마다 목록 전체를 훑지 않는다
        for ( const PackSceneEntry& entry : listSceneChunk )
        {
            mapSceneEntry[entry._sceneID] = &entry;
        }
        vector<PackChunkIssue> listIssue;
        for ( const PackSceneDependency& scene : listScene )
        {
            const auto                  entryIter = mapSceneEntry.find( scene._sceneID );
            const PackSceneEntry* const pEntry    = entryIter != mapSceneEntry.end() ? entryIter->second : nullptr;
            for ( const string& assetID : scene._uniqueReached )
            {
                const auto   itChunk  = mapAssetChunk.find( assetID );
                const bool   bPacked  = itChunk != mapAssetChunk.end();
                const string chunk    = bPacked ? itChunk->second : string{};
                const bool   bStartup = bPacked && chunk.empty();
                const bool   bListed  = bPacked && pEntry != nullptr && VectorUtil::contains( pEntry->_listChunk, chunk );
                if ( bStartup == false && bListed == false )
                    listIssue.push_back( PackChunkIssue{ scene._sceneID, assetID, chunk } );
            }
        }
        VectorUtil::sort( listIssue, []( const PackChunkIssue& left, const PackChunkIssue& right )
        { return left._sceneID != right._sceneID ? left._sceneID < right._sceneID : left._assetID < right._assetID; } );
        return listIssue;
    }
} // namespace sw
