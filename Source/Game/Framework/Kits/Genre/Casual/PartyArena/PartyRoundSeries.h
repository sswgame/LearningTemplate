/**
 * @file PartyRoundSeries.h
 * @brief 파티 게임의 라운드 시리즈을 진행합니다. 라운드 목록(미니 게임, 시간, 점수 제한)을 차례로 돌리고, 라운드 순위로 점수표에 점수를 쌓아 먼저 N 점에 닿은 사람이 우승합니다.
 * @details 라운드 안에서 무슨 일이 있었는지는 모른다. 미니 게임이 라운드 점수(사람 순서)를 넘기면 순위를 매겨 순위 점수를 준다.
 *          같은 라운드 점수는 같은 순위이고 같은 순위 점수이다. 한 라운드에 여럿이 목표에 닿으면 총점이 가장 높은 한 명이 우승하고,
 *          그 총점도 같으면 아무도 우승하지 않고 다음 라운드로 간다(서든 데스). 점수표는 기반 `RoundSeries` 가 가지고 있고, 이 클래스는 라운드 목록, XML, 이벤트를 가진다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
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
        PROPERTY( Min = 0.0 )
        Duration _timeLimitSeconds{}; ///< 0 이면 제한이 없다
        PROPERTY( Min = 0 )
        int32 _scoreLimit{ 0 }; ///< 0 이면 제한이 없다
    };
} // namespace sw

namespace sw
{
    /** @brief 라운드 시리즈에서 일어난 일을 알리는 이벤트입니다. */
    struct PartySeriesEvent
    {
        enum class Kind : uint8
        {
            RoundStarted = 0, ///< `_value` 는 라운드 번호(0부터)이다
            RoundRanked       ///< `_player` 는 사람, `_value` 는 순위(1부터), `_points` 는 받은 순위 점수이다
        };
        hashed_string   _roundID{};
        optional<int32> _player{};
        int32           _value{ 0 };
        int32           _points{ 0 };
        Kind            _kind{ Kind::RoundStarted };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PartyRoundSeries
     * @brief `<PartySeries winScore="5" placementPoints="3,2,1,0"><Round id="trampoline" timeLimitSeconds="60" scoreLimit="5"/>...</PartySeries>` 를 읽습니다.
     * @details 라운드 목록이 끝나면 처음부터 다시 돈다.
     */
    class SW_KIT_API PartyRoundSeries : public XMLCatalog<PartyRoundSeries>
    {
        friend class XMLCatalog<PartyRoundSeries>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `data/partyrounds.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "PartyRoundSeries";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<PartyRoundSeries>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".partyrounds.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PartyRoundSeries.cpp` 의 줄이 로더를 더한다). 팩의 `data/partyrounds.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPathRule( AssetPathRule::game( "/data/partyrounds.xml" ) );

        PartyRoundSeries();

        void addRound( const PartyRoundDef& round ) { _listRound.push_back( round ); }
        /** @brief 순위 점수를 정합니다([0] 이 1위). 목록보다 낮은 순위는 0점이며, 다음 `start` 부터 적용합니다. */
        void setPlacementPoints( const vector<int32>& listPoint ) { _seriesSettings._listPlacementPoint = listPoint; }
        /** @brief 우승 점수를 정합니다. 1 보다 작으면 거절하고 false 를 반환합니다(1 로 올려 대신 받지 않는다). 다음 `start` 부터 적용합니다. */
        [[nodiscard]] bool setWinScore( int32 winScore )
        {
            if ( winScore < 1 )
                return false;
            _seriesSettings._winScore = winScore;
            return true;
        }

        /** @brief 2명 이상으로 점수표를 비우고 첫 라운드를 엽니다. 라운드가 없거나 사람이 모자라면 false 를 반환합니다. */
        [[nodiscard]] bool start( int32 playerCount );
        /**
         * @brief 지금 라운드의 결과(사람 순서의 라운드 점수)를 받습니다. 순위 점수를 쌓고 우승 여부를 확인하며, 끝나지 않았으면 다음 라운드를 엽니다.
         * @return 받아들였으면 true 이다(사람 수가 다르거나 이미 끝났으면 false).
         */
        [[nodiscard]] bool reportRound( const vector<int32>& listRoundScore );

        /**
         * @brief 점수표(총점 · 라운드 번호 · 우승자 · 단계)를 씁니다. 라운드 목록과 점수 규칙은 저장하지 않고(카탈로그가 정본), 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그로 `start` 한 뒤에 부르며, 사람 수가 다르거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        const PartyRoundDef*         getCurrentRound() const;
        int32                        getRoundNumber() const { return _series.getRoundIndex(); }
        int32                        getTotal( int32 player ) const { return _series.getTotal( player ); }
        int32                        getWinner() const { return _series.getWinner(); }
        bool                         isFinished() const { return _series.isFinished(); }
        int32                        getPlayerCount() const { return _series.getParticipantCount(); }
        const vector<PartyRoundDef>& getRounds() const { return _listRound; }
        const vector<int32>&         getPlacementPoints() const { return _seriesSettings._listPlacementPoint; }
        int32                        getWinScore() const { return _seriesSettings._winScore; }
        void                         pollEvents( vector<PartySeriesEvent>& outListEvent );

    private:
        static constexpr const utf8* kXMLRootName = "PartySeries"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        void                         pushEvent( PartySeriesEvent::Kind kind, optional<int32> player, int32 value, int32 points );

    private:
        vector<PartyRoundDef>                _listRound;
        RoundSeriesRules                     _seriesSettings; ///< 다음 `start` 가 시리즈에 넘길 순위 점수, 목표, 동점 규칙(서든 데스)이다
        RoundSeries                          _series;
        NotificationBuffer<PartySeriesEvent> _eventBuffer;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<PartyRoundSeries>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, PartyRoundSeries );
} // namespace sw
