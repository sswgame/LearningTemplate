/**
 * @file PartyRoundSeries.h
 * @brief 파티 게임의 라운드 시리즈 정의입니다. 라운드 목록(미니 게임, 시간, 점수 제한)과 순위 점수 · 우승 점수를 읽는다.
 * @details 진행(점수표 · 라운드 번호 · 이벤트)은 이 카탈로그를 빌려 읽는 `PartySeriesProgress` 가 가진다. 공유 카탈로그는 읽기 전용이라 판마다 정의를 옮겨 적지 않는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 라운드 하나입니다. */
    REFLECT()
    struct PartyRoundDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< 미니 게임 이름이다(게임이 읽는다)
        PROPERTY( Min = 0.0, Units = s )
        Duration _timeLimit{}; ///< 0 이면 제한이 없다
        PROPERTY( Min = 0 )
        int32 _scoreLimit{ 0 }; ///< 0 이면 제한이 없다
    };
} // namespace sw

namespace sw
{
    /** @brief `<PartySeries>` 루트의 속성입니다. */
    REFLECT()
    struct PartyRoundSeriesRootParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _winScore{ 1 };
        PROPERTY( Name = "placementPoints" )
        vector<int32> _listPlacementPoint{}; ///< 비면 기본 설정의 순위 점수
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyRoundSeries
     * @brief `<PartySeries winScore="5" placementPoints="3,2,1,0"><Round id="trampoline" timeLimit="60" scoreLimit="5"/>...</PartySeries>` 를 읽습니다.
     * @details 라운드 목록이 끝나면 처음부터 다시 돈다. 적지 않은 우승 점수 · 순위 점수는 기본 설정(3, 2, 1, 0 · 5 점 · 서든 데스)이다.
     */
    class SW_KIT_API PartyRoundSeries : public XMLCatalog<PartyRoundSeries>
    {
        friend class XMLCatalog<PartyRoundSeries>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.partyrounds.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "PartyRoundSeries";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<PartyRoundSeries>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".partyrounds.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PartyRoundSeries.cpp` 의 줄이 로더를 더한다). 팩의 `*.partyrounds.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        PartyRoundSeries();

        const vector<PartyRoundDef>& getRounds() const { return _listRound; }
        /** @brief 진행이 기반 `RoundSeries` 에 넘길 순위 점수([0] 이 1위, 목록보다 낮은 순위는 0점) · 우승 점수 · 동점 규칙입니다. */
        const RoundSeriesRules& getSettings() const { return _seriesSettings; }
        int32                   getWinScore() const { return _seriesSettings._winScore; }

    private:
        static constexpr const utf8* kXMLRootName = "PartySeries"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        vector<PartyRoundDef> _listRound;
        RoundSeriesRules      _seriesSettings;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<PartyRoundSeries>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, PartyRoundSeries );
} // namespace sw
