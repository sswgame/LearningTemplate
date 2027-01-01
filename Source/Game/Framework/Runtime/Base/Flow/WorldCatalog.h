/**
 * @file WorldCatalog.h
 * @brief 팩 하나의 갈 수 있는 곳(`<World>`, `WorldDef`)과 그리로 가는 전환(`<Transition>`, `WorldTransitionDef`) 목록(`*.worlds.xml`)입니다.
 * @details 팩마다 파일 하나이고 매니페스트가 owner 없이 `<Data asset="<guid>"/>` 한 줄로 선언한다(`MinigameCatalog` 와 같은 꼴). 퀘스트 · 대화 · 볼륨은 `CatalogKey<WorldDef>` · `CatalogKey<WorldTransitionDef>` 로 가리키고,
 *          없는 id 는 쿠킹 오류다. 씬을 읽어야 아는 것(입구 · 시퀀스 오브젝트 · 레이어 · 셀)은 `WorldDef::validateScene` · `validateSceneObject` 를 쿠킹이 부른다.
 *          전환은 월드와 같은 파일에 둔다 — 입구 이름을 고치면 그 입구로 가는 줄이 바로 옆에 있다.
 * @code
 *     <Worlds>
 *       <!-- 광산: 하루가 지나면 광맥이 다시 찬다. 파티마다 한 벌이다 -->
 *       <World id="mine" map="guid:<씬>" entry="SceneSwitch" sharing="Party" reset="GameDay" neighbors="town" when="flag(hasPickaxe)">
 *         <Entrance name="gate" object="MineGate"/>
 *       </World>
 *       <Transition id="to_mine" to="mine" entrance="gate"><Exit><Effect type="Wipe"/></Exit></Transition>
 *     </Worlds>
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

#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"
#include "Game/Framework/Runtime/Base/Flow/WorldTransitionDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

namespace sw
{
    /**
     * @class WorldCatalog
     * @brief 파일 머리말 참고. 틀린 줄이 하나라도 있으면 파일 전체를 거절한다.
     * @details 씬을 바꿔 여는 월드끼리는 맵이 겹치지 않는다 — 활성 씬의 경로로 지금 월드를 찾는다(`findWorldOfScene`). 데이터 레이어 월드는 바탕 씬의 월드와 맵을 나눈다.
     */
    class SW_GAME_API WorldCatalog : public XMLCatalog<WorldCatalog>
    {
        friend class XMLCatalog<WorldCatalog>;

    public:
        static constexpr const utf8* kDataType = "worlds"; ///< 데이터 종류 이름(파일 접미사 `.worlds.xml`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        WorldCatalog();

        /** @brief id 가 @p id 인 정의입니다. 없으면 nullptr 입니다. */
        const WorldDef*                   findWorld( const hashed_string& id ) const { return _catalog.find( id ); }
        const vector<WorldDef>&           getWorlds() const { return _catalog.getAll(); }
        const vector<WorldTransitionDef>& getTransitions() const { return _transitionCatalog.getAll(); }
        /** @brief 게임이 함께 싣는 다른 팩의 목록 @p other 와 id · 씬을 바꿔 여는 맵이 겹치지 않는지 봅니다. 겹치면 그 이유입니다. */
        [[nodiscard]] expected<void> validateDistinctFrom( const WorldCatalog& other ) const;

        /**
         * @brief 팩 @p packRoot 의 게임이 싣는 팩마다의 목록을 공유 캐시에서 받습니다(목록 차례). 월드 파일이 없는 게임은 빈 목록입니다.
         * @return 매니페스트나 파일 하나라도 읽지 못하거나, 두 팩이 겹치거나, 전환이 가리키는 월드 · 입구가 어느 팩에도 없으면 그 이유입니다.
         */
        static expected<vector<SharedAssetRef<WorldCatalog>>> loadCatalogs( string_view packRoot );
        /** @brief @p listCatalog 에서 id 가 @p id 인 정의입니다. 없으면 nullptr 입니다. 목록보다 오래 쥐지 않는다. */
        static const WorldDef* findWorld( const vector<SharedAssetRef<WorldCatalog>>& listCatalog, const hashed_string& id );
        /** @brief 씬 @p sceneID 를 바꿔 여는 월드입니다(`WorldDef::isPrimaryScene`). 없으면 nullptr 입니다. 목록보다 오래 쥐지 않는다. */
        static const WorldDef* findWorldOfScene( const vector<SharedAssetRef<WorldCatalog>>& listCatalog, string_view sceneID );
        /** @brief @p listCatalog 에서 id 가 @p id 인 전환입니다. 없으면 nullptr 입니다. 목록보다 오래 쥐지 않는다. */
        static const WorldTransitionDef* findTransition( const vector<SharedAssetRef<WorldCatalog>>& listCatalog, const hashed_string& id );

    private:
        static constexpr const utf8* kXMLRootName = "Worlds"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadWorld( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadTransition( const XMLNode& node, ValidationContext& context );
        /** @brief 이 파일에서 씬 @p sceneID 를 바꿔 여는 월드입니다. 없으면 nullptr 입니다. */
        const WorldDef* findSceneOwner( string_view sceneID ) const;

    private:
        GameCatalog<WorldDef>           _catalog;
        GameCatalog<WorldTransitionDef> _transitionCatalog;
    };

    /** @brief 공유 캐시는 `WorldCatalog.cpp` 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, WorldCatalog );
} // namespace sw
