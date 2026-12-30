/**
 * @file MatchModeCatalog.h
 * @brief 매칭 모드 정의 데이터입니다. 서버 조립이 기동 때 읽어 매칭 대기열에 넘기고, 에디터의 매칭 규칙 창이 같은 읽기로 고친 글을 검증합니다.
 * @details 형식은 다음과 같습니다. 속성을 빼면 `MatchModeDef` 의 기본값입니다. 속성은 `MatchModeDef` 스키마로 읽습니다. 서버만 쓰지만 서버 층은 에디터에 링크되지 않아 Runtime 에 둡니다. 모르는 속성, 규칙(`MatchModeDef::describeRuleErrors`)을 어긴 모드, 겹친 id 가 있으면 파일째 받지 않습니다.
 * @code
 *     <MatchModeCatalog>
 *         <Mode id="duo" teamCount="2" teamSize="2" serverType="game" regionRelax="30000" maxWait="120000" matchTimeLimit="1800000"
 *               baseRatingWindow="100" ratingWindowPerSecond="25" maxRatingWindow="1000" buildVersion="0"/>
 *     </MatchModeCatalog>
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

namespace sw
{
    class XMLNode;

    /**
     * @class MatchModeCatalog
     * @brief 매칭 모드 정의 모음입니다. 읽은 뒤에는 바꾸지 않습니다.
     */
    class SW_KIT_API MatchModeCatalog : public XMLCatalog<MatchModeCatalog>
    {
        friend class XMLCatalog<MatchModeCatalog>;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kModeElement = "Mode";

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<MatchModeCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".matchmodes.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `MatchModeCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "MatchModeCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        const vector<MatchModeDef>& getModes() const { return _modeCatalog.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "MatchModeCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Mode>` 하나를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadMode( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<MatchModeDef, GameCatalogNoBase, &MatchModeDef::_modeID> _modeCatalog{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<MatchModeCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, MatchModeCatalog );
} // namespace sw
