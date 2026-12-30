/**
 * @file MinigameCatalog.h
 * @brief 팩 하나의 미니게임 정의 목록(`*.minigames.xml`)입니다 — 한 줄이 미니게임 하나(`MinigameDef`)다.
 * @details 팩마다 파일 하나이고 매니페스트가 owner 없이 `<Data asset="<guid>"/>` 한 줄로 선언한다. 게임이 싣는 팩들의 목록을 함께 보는 것은 `loadCatalogs` 다
 *          (언리얼 에셋 매니저가 플러그인마다의 Primary Asset 을 한 목록으로 보는 자리). 미니게임 하나만 쓰는 데이터는 지금처럼 매니페스트 줄의 `owner` 로 가린다.
 * @code
 *     <Minigames>
 *       <!-- 액션 플랫포머 시연 -->
 *       <Minigame name="kitdemo_actionplatformer" map="guid:<맵>" entry="SceneSwitch" portalSlot="3" features="ActionPlatformer" inputMap="guid:<입력 맵>" inputContexts="platformer"/>
 *     </Minigames>
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"

namespace sw
{
    /**
     * @class MinigameCatalog
     * @brief 파일 머리말 참고. 모르는 속성 · 자식 원소, 빠진 필수 칸, 겹친 `name` · `portalSlot` 이 하나라도 있으면 파일 전체를 거절한다.
     * @details `portalSlot` 이 겹치는지는 참조 규칙 표(`data_catalog_references.xml` 의 `<Unique>`)가 봐서 쿠커도 같은 오류를 낸다. 참조(게임 기능 · 맵 · UI)는 `MinigameDef::validate` 가 들어갈 때 본다.
     */
    class SW_GAME_API MinigameCatalog : public XMLCatalog<MinigameCatalog>
    {
        friend class XMLCatalog<MinigameCatalog>;

    public:
        static constexpr const utf8* kDataType = "minigames"; ///< 데이터 종류 이름(파일 접미사 `.minigames.xml`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        MinigameCatalog();

        /** @brief 이름이 @p name 인 정의입니다. 없으면 nullptr 입니다. */
        const MinigameDef*         findMinigame( const hashed_string& name ) const { return _catalog.find( name ); }
        const vector<MinigameDef>& getMinigames() const { return _catalog.getAll(); }
        /** @brief 게임이 함께 싣는 다른 팩의 목록 @p other 와 `name` · `portalSlot` 이 겹치지 않는지 봅니다. 겹치면 그 이유입니다(한 파일 안의 겹침은 읽기가 막는다). */
        [[nodiscard]] expected<void> validateDistinctFrom( const MinigameCatalog& other ) const;

        /**
         * @brief 팩 @p packRoot 의 게임이 싣는 팩마다의 미니게임 정의를 공유 캐시에서 받습니다(목록 차례).
         * @return 매니페스트나 정의 파일 하나라도 읽지 못하거나, 두 팩의 이름이나 허브 입구 자리가 겹치면 그 이유입니다. 한 파일 안의 겹침은 그 파일의 읽기가 막는다.
         */
        static expected<vector<SharedAssetRef<MinigameCatalog>>> loadCatalogs( string_view packRoot );
        /** @brief @p listCatalog 에서 이름이 @p name 인 정의입니다. 없으면 nullptr 입니다. 목록보다 오래 쥐지 않는다. */
        static const MinigameDef* findMinigame( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, const hashed_string& name );
        /**
         * @brief 맵이 @p sceneID 인 미니게임 이름을 둘까지 @p outListName 에 더합니다. 둘이면 그 씬이 어느 미니게임의 맵인지 정할 수 없다.
         * @param pAccept 정의를 더 거르는 함수입니다(nullptr 이면 맵만 본다).
         */
        static void collectOwnersOfMap( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, string_view sceneID, bool ( *pAccept )( const MinigameDef& ), vector<string>& outListName );

    private:
        static constexpr const utf8* kXMLRootName = "Minigames"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadMinigame( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<MinigameDef, GameCatalogNoBase, &MinigameDef::_name> _catalog;
    };

    /** @brief 공유 캐시는 `MinigameCatalog.cpp` 가 인스턴스화합니다. 허브 입구 · 맵 주인 찾기가 활성화마다 XML 을 다시 읽지 않고 `SharedAssetCache<MinigameCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, MinigameCatalog );
} // namespace sw
