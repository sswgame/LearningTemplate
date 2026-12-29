/**
 * @file SRPGCampaign.h
 * @brief 택틱스 SRPG 의 진행을 담당합니다. 작전의 승패 조건(적 전멸, 지휘관 격파, 지점 도달, 턴 버티기, 턴 제한, 아군 지휘관), 로그라이트 작전 지도(기반 `RunMap`), 명단(레벨과 개발이 이어진다)을 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class SRPGBattlefield;
    class SRPGCatalog;

    /** @brief 승리 조건입니다. */
    ENUM()
    enum class SRPGObjective : uint8
    {
        DefeatAll = 0,   ///< 적 팀 전멸이다(제3세력은 세지 않는다)
        DefeatCommander, ///< 적 지휘관을 격파한다
        ReachCell,       ///< 아군이 목표 셀 중 하나에 선다
        SurviveTurns,    ///< 턴 제한까지 버틴다
    };

    /** @brief 도전 조건의 종류입니다. */
    ENUM()
    enum class SRPGChallengeType : uint8
    {
        WithinTurns = 0, ///< `_value` 턴 안에 이긴다
        NoUnitLost,      ///< 아군을 하나도 잃지 않고 이긴다
        DefeatAll,       ///< 적을 모두 격파하고 이긴다(지휘관만 격파해 남은 적을 노획하는 길과 갈린다)
    };

    /** @brief 작전의 도전 조건 하나입니다. 이긴 작전에서 조건이 맞으면 `_reward` 만큼 자금(게임 안 재화)을 받습니다. */
    REFLECT()
    struct SW_KIT_API SRPGChallenge
    {
        REFLECT_BODY();

        PROPERTY( Required )
        SRPGChallengeType _type{ SRPGChallengeType::WithinTurns };
        PROPERTY( Min = 0, Tooltip = "Turn count of WithinTurns; the other types ignore it" )
        int32 _value{ 0 };
        PROPERTY( Min = 0, Tooltip = "Funds paid when the mission is won with the condition met" )
        int32 _reward{ 0 };

        /** @brief 이긴 전장 @p field 에서 조건이 맞았는지입니다. */
        bool isMet( const SRPGBattlefield& field ) const;
    };

    /** @brief 작전 규칙입니다. 씬 데이터(디렉터의 단판 규칙 · 캠페인 작전)로 적는다. */
    REFLECT()
    struct SW_KIT_API SRPGMissionRule
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Cells the player must reach (objective ReachCell)" )
        vector<int2> _listGoalCell{};
        PROPERTY( Tooltip = "Optional goals of a won mission; each one met pays its reward in funds" )
        vector<SRPGChallenge> _listChallenge{};
        PROPERTY( Min = 0, Tooltip = "0 = no limit. Survive: winning past this turn; any other objective: losing past it" )
        int32 _turnLimit{ 0 }; ///< 0 이면 제한이 없다. 버티기이면 이 턴을 넘기면 승리하고, 그 밖의 조건이면 이 턴을 넘기면 패배한다
        PROPERTY()
        SRPGObjective _objective{ SRPGObjective::DefeatAll };
        PROPERTY( Min = 0, Max = 1, Tooltip = "The battle is lost when a player commander falls" )
        uint8 _bLoseOnCommander{ SW_TRUE }; ///< 아군 지휘관이 격파되면 패배한다
        PROPERTY( Min = 0, Max = 1, Tooltip = "Enemy units still alive when the mission is won join the roster (they surrender once their commander falls)" )
        uint8 _bCaptureOnWin{ SW_FALSE }; ///< 이긴 작전에서 살아남은 적을 노획해 명단에 더한다(G 제네레이션의 포획)

        // 승패를 판정합니다. 패배를 먼저 봅니다. 아군 전멸, 아군 지휘관 격파, 턴 제한 초과는 같은 순간의 승리보다 앞섭니다.
        static MatchResult evaluate( const SRPGBattlefield& field, const SRPGMissionRule& rule );
    };

    /** @brief 캠페인 명단의 한 줄입니다. 작전이 끝나면 레벨과 개발 결과가 여기로 돌아옵니다. */
    REFLECT()
    struct SRPGRosterEntry
    {
        REFLECT_BODY();

        PROPERTY()
        LevelProgress _pilotLevel{};
        PROPERTY()
        LevelProgress _unitLevel{};
        PROPERTY()
        hashed_string _unitID{};
        PROPERTY()
        hashed_string _pilotID{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLost{ SW_FALSE }; ///< 격파되어 이번 판에서 빠졌다(로그라이트)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCommander{ SW_FALSE }; ///< 지휘관이다(작전 규칙의 지휘관 격파 · 지휘관 상실이 본다). 전장에 설 때마다 표시한다
    };

    /**
     * @class SRPGCampaign
     * @brief 메탈슬러그 택틱스식 로그라이트 캠페인입니다. 기반 `RunMap` 의 작전 지도에서 노드를 고르고, 명단을 전장에 내보내고, 결과를 받아 다음 노드로 갑니다.
     * @details 작전 시드는 판 시드와 노드 번호의 해시이다. 같은 판의 같은 노드이면 같은 전장이 나온다. 패배하면 판이 끝난다.
     */
    REFLECT()
    class SW_KIT_API SRPGCampaign
    {
    public:
        REFLECT_BODY();

        SRPGCampaign();

        /** @brief 캠페인을 새로 엽니다. 지도 설정이 범위 밖이면 오류를 남기고 false 이며 상태를 바꾸지 않습니다. */
        [[nodiscard]] bool initialize( const RunMapRules& settings, uint32 seed );
        /** @brief 명단에 추가합니다. 모르는 기체나 파일럿이면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addRosterEntry( const SRPGCatalog& catalog, const hashed_string& unitID, const hashed_string& pilotID, int32 pilotLevel = 1, bool bCommander = false );

        void collectChoices( vector<int32>& outListNode ) const { _runMap.collectChoices( outListNode ); }
        /** @brief 지도의 노드로 가서 작전을 엽니다. 갈 수 없거나 판이 끝났으면 false 를 반환합니다. */
        [[nodiscard]] bool startMission( int32 nodeIndex );
        /** @brief 남은 명단을 @p listCell 순서대로 아군으로 배치하고, 배치한 수를 반환합니다. */
        int32 deployRoster( SRPGBattlefield& field, const vector<int2>& listCell ) const;
        /**
         * @brief 작전 결과를 받습니다. 레벨과 개발 결과를 명단으로 되돌리고, 격파된 유닛은 잃으며, 패배하면 판이 끝납니다.
         * @details 이긴 작전은 @p rule 의 도전 조건 보상(자금)과 노획(살아남은 적이 명단에 든다)을 함께 받는다. 따로 부르는 함수로 두면 디렉터가 빠뜨릴 수 있다.
         */
        void finishMission( const SRPGBattlefield& field, MatchResult result, const SRPGMissionRule& rule );
        /**
         * @brief 자금으로 뽑기 한 번을 굴려 나온 기체를 명단에 더합니다(값은 카탈로그의 `drawCost`, 몫은 기체의 `drawWeight`). 뽑은 기체는 다음 작전부터 나갑니다.
         * @details 결과는 판 시드와 뽑은 횟수로 정해진다. 같은 판은 같은 순서로 나오고 전장의 난수 수열을 건드리지 않는다.
         * @return 뽑힌 기체 id 입니다. 뽑기가 없는 카탈로그 · 끝난 판 · 모자란 자금 · 빈 묶음 · 모르는 파일럿이면 이유를 돌려주고 아무것도 바꾸지 않는다.
         */
        [[nodiscard]] expected<hashed_string> drawUnit( const SRPGCatalog& catalog, const hashed_string& pilotID );

        hashed_string                  getMissionType() const;
        uint32                         getMissionSeed() const;
        const RunMap&                  getRunMap() const { return _runMap; }
        const vector<SRPGRosterEntry>& getRoster() const { return _listRoster; }
        /** @brief 판의 결과입니다. 마지막 노드(보스)의 작전을 이기면 Win, 작전에 지거나 명단을 모두 잃으면 Lose, 그 전에는 Ongoing 입니다. */
        MatchResult getResult() const { return _result; }
        /** @brief 자금(게임 안 재화)입니다. 도전 조건 보상으로 늘고 뽑기로 준다. */
        int32 getFunds() const { return _funds; }
        /** @brief 이긴 작전들에서 채운 도전 조건 수 · 노획한 유닛 수 · 뽑은 횟수입니다. */
        int32 getChallengeCount() const { return _challengeCount; }
        int32 getCaptureCount() const { return _captureCount; }
        int32 getDrawCount() const { return _drawCount; }

        /**
         * @brief 지도(`RunMap`), 명단(레벨 둘, 기체와 파일럿 id, 잃음 여부), 시드, 임무 중 여부, 판 결과를 씁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 이긴 작전의 도전 조건 보상(자금)을 받고, 규칙이 켜져 있으면 살아남은 적을 명단에 더합니다. */
        void collectWinRewards( const SRPGBattlefield& field, const SRPGMissionRule& rule );

    private:
        PROPERTY( RuntimeState )
        RunMap _runMap{}; ///< 칸 사이 검사는 그 형식의 읽기 검사(`RunMap::validateRead`)가 본다
        PROPERTY( RuntimeState )
        vector<SRPGRosterEntry> _listRoster{};
        PROPERTY( RuntimeState )
        uint32 _seed{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _funds{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _challengeCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _captureCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _drawCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bInMission{ SW_FALSE };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
    };
} // namespace sw
