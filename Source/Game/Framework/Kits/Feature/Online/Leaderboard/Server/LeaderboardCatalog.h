/**
 * @file LeaderboardCatalog.h
 * @brief 순위표 보드와 업적의 정의 데이터입니다. 서버 조립이 기동 때 읽어 순위표 서비스에 등록합니다.
 * @details 형식은 다음과 같습니다. 속성을 빼면 정의의 기본값입니다. 규칙(id 형식, 시즌 겹침 등)은 등록할 때 순위표 서비스가 봅니다.
 * @code
 *     <LeaderboardCatalog>
 *         <Board id="kills" order="descending" update="best" reset="weekly" resetMinute="0" resetDay="0" sourceStat="kills" clientSubmit="false">
 *             <Season id="1" startMs="1767225600000" endMs="1769904000000">
 *                 <Reward from="1" to="10" asset="cur.gem" amount="100" mailTitle="mail.season_reward"/>
 *             </Season>
 *         </Board>
 *         <Achievement id="first_blood" statID="kills" threshold="1" rewardAsset="cur.gold" rewardAmount="100" mailTitle="mail.achievement"/>
 *     </LeaderboardCatalog>
 * @endcode
 *          순위표 정의를 데이터로 두는 것은 PlayFab 의 Leaderboard 정의나 EOS 개발자 포털의 Leaderboard 설정에 해당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardTypes.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    template <typename TDef>
    struct PropertyReadResult;

    /** @brief `<Achievement>` 의 `rewardAsset` 속성 글입니다(`LedgerAssetID::tryParse` 로 검사해 정의에 넣는다). */
    REFLECT()
    struct LeaderboardAchievementAsset
    {
        REFLECT_BODY();
        PROPERTY()
        string _rewardAsset{};
    };

    /**
     * @class LeaderboardCatalog
     * @brief 보드와 업적 정의 모음입니다. 읽은 뒤에는 바꾸지 않습니다.
     */
    class SW_KIT_SERVER_API LeaderboardCatalog : public XMLCatalog<LeaderboardCatalog>
    {
        friend class XMLCatalog<LeaderboardCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<LeaderboardCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".leaderboards.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `LeaderboardCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "LeaderboardCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        const vector<LeaderboardDef>&       getBoards() const { return _listBoard; }
        const vector<OnlineAchievementDef>& getAchievements() const { return _listAchievement; }

    private:
        static constexpr const utf8* kXMLRootName = "LeaderboardCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadBoard( const XMLNode& node, ValidationContext& context );
        /** @brief `<Achievement>` 를 스키마로 읽고 `rewardAsset` 속성을 원장 자산 id 로 검증해 넣습니다. */
        [[nodiscard]] bool loadAchievement( const XMLNode& node, ValidationContext& context );
        /** @brief `<Board>` 와 그 `<Season>` · `<Reward>` 를 스키마로 새 값에 읽어 돌려줍니다. 하나라도 틀리면 오류를 남기고 `_bValid` 가 false 입니다(그 보드는 넣지 않는다). */
        [[nodiscard]] static PropertyReadResult<LeaderboardDef> readBoard( const XMLNode& node, ValidationContext& context );

    private:
        vector<LeaderboardDef>       _listBoard{};
        vector<OnlineAchievementDef> _listAchievement{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<LeaderboardCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_SERVER_API_EXTERN_TEMPLATE, LeaderboardCatalog );
} // namespace sw
