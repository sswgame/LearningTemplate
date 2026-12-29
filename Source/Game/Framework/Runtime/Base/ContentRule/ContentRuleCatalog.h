/**
 * @file ContentRuleCatalog.h
 * @brief 여러 곳이 함께 읽는 콘텐츠 규칙 선언(`*.contentrules.xml`)입니다. 맵의 `ContentRulesComponent`, 방 설정 화면, 매치 서버의 설정 검사가 같은 한 벌을 읽습니다.
 * @details 언리얼이 서버와 로비 UI 에 같은 데이터 에셋을 읽히는 자리다. 선언을 세 곳에 적으면 서버가 받는 값과 화면이 고르는 값이 갈린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

namespace sw
{
    class XMLNode;

    /**
     * @class ContentRuleCatalog
     * @brief `<ContentRuleCatalog><Rule id="difficulty" minValue="0" maxValue="2" defaultValue="1" listChoice="Easy, Normal, Hard"/></ContentRuleCatalog>` 를 읽습니다. 연령 제한은 `<Rule>` 의 `<AgeLimit belowAge maxValue/>` 자식입니다.
     */
    class SW_GAME_API ContentRuleCatalog : public GameCatalog<ContentRuleDef, XMLCatalog<ContentRuleCatalog>>
    {
        friend class XMLCatalog<ContentRuleCatalog>;

    public:
        ContentRuleCatalog();

        /** @brief 이 에셋 종류의 접미사입니다(`AssetRef<ContentRuleCatalog>` 가 접미사로 가른다). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".contentrules.xml", AssetSuffixRole::Plain },
        };
        static constexpr AssetTypeDesc kAssetType{ "ContentRuleCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 등급 카탈로그의 지역 등급 표 · 나이 구간 · 정책 · 가릴 말입니다. 규칙만 적는 카탈로그는 비어 있습니다. */
        const vector<ContentRegionRating>&  getRatings() const { return _listRating; }
        const vector<ContentAgeBand>&       getBands() const { return _listBand; }
        const vector<ContentProfanityWord>& getProfanity() const { return _listProfanity; }
        const ContentRatingPolicy&          getPolicy() const { return _policy; }

    private:
        static constexpr const utf8* kXMLRootName = "ContentRuleCatalog"; ///< XML 루트 원소 이름(`XMLCatalog` 가 쓴다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Rule>` 한 줄입니다. 기본값이 범위 밖이면 넣지 않고 false 입니다. */
        [[nodiscard]] bool loadRule( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<ContentRuleCatalog> _elementRows{};
        vector<ContentRegionRating>             _listRating{ _elementRows.add<&ContentRuleCatalog::_listRating>( "Rating" ) };
        vector<ContentAgeBand>                  _listBand{ _elementRows.add<&ContentRuleCatalog::_listBand>( "Band" ) };
        vector<ContentProfanityWord>            _listProfanity{ _elementRows.add<&ContentRuleCatalog::_listProfanity>( "Profanity" ) };
        ContentRatingPolicy                     _policy{ _elementRows.add<&ContentRuleCatalog::_policy>( "Policy" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ContentRuleCatalog );
} // namespace sw
