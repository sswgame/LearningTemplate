/**
 * @file AdventureCampaign.h
 * @brief 액션 어드벤처 한 판의 진행 규칙입니다 — 지역 진입 · 봉화 · 야영지 휴식 · 전투 클리어를 판 상태(퀘스트 일지 · 깃발 · 지갑)와 플레이어의 몸(`AdventureVitals`)에 적용합니다.
 * @details 엔진 오브젝트를 모르는 보통 클래스다(단위 테스트가 그대로 돌린다). 입력 · 자리는 디렉터(`AdventureGameModeComponent`)가 가진다. 전투를 도는 쪽은 게임이다(클리어 · 피해만 알린다).
 *          무엇을 했는지는 판 상태의 깃발에 남긴다. 깃발은 지역 표가 지역마다 적은 선언된 플래그다(`visitedFlag` · `beaconFlag` · `clearedFlag`, `AdventureRegionDef`).
 *          한 월드 상태를 여러 판이 나눠 쓰면 각 표가 겹치지 않는 이름을 적는다(`LockDef` 의 공유 플래그와 같은 규칙). 확장 팩 지역이 빠진 판을 불러도 그 깃발은 그대로 남고 다시 켜면 이어진다(세이브 승계).
 *          퀘스트에는 일어난 일만 알린다(`Enter` 지역 · `Light` 봉화 · `Clear` 지역 · `DefeatSpecies` 보스 종).
 *          보상은 퀘스트 단계 보상의 값 이름이 정한다 — `gold`(부르는 쪽이 넘긴 통화) · `heart`(하트 그릇) · `stamina`(지구력 그릇) · `magic`(두 배 마법). 모르는 이름은 경고한다(데이터 오타가 보상을 조용히 지우지 않게).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct QuestEvent;
    struct AdventureRegionDef;

    class GameFlags;
    class QuestLog;
    class Wallet;

    /**
     * @class AdventureCampaign
     * @brief 한 판의 진행 규칙과 플레이어의 몸 · 일어설 지역입니다. 몸과 일어설 지역은 리플렉션 상태 칸(`StateIO::reflected` — 머리가 타입 판 · 칸 배치 해시)이다.
     */
    REFLECT()
    class SW_KIT_API AdventureCampaign
    {
    public:
        REFLECT_BODY();

        static constexpr const utf8* kRewardGold    = "gold";    ///< 퀘스트 보상 값 이름 — 부르는 쪽이 넘긴 통화
        static constexpr const utf8* kRewardHeart   = "heart";   ///< 퀘스트 보상 값 이름 — 하트 그릇 수
        static constexpr const utf8* kRewardStamina = "stamina"; ///< 퀘스트 보상 값 이름 — 지구력 그릇 수
        static constexpr const utf8* kRewardMagic   = "magic";   ///< 퀘스트 보상 값 이름 — 두 배 마법(한 번)

        AdventureCampaign();

        /**
         * @brief 몸을 설정으로 새로 세우고 일어설 지역을 @p startRegion 으로 둡니다.
         * @return 설정이 범위 밖이면(`AdventureVitals::initialize`) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool initialize( const AdventureVitalsRules& settings, const hashed_string& startRegion );

        /**
         * @brief 지역에 들어섰습니다. 퀘스트에 `Enter` 를 알리고 지역의 받을 퀘스트를 받아 봅니다(조건이 안 맞으면 다음 진입에 다시 본다).
         * @return 처음 들어선 지역이면 true 입니다(방문 깃발을 세운다).
         */
        bool enterRegion( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const;
        /** @brief 지역의 봉화를 켭니다. 봉화가 없거나 이미 켰으면 false 이고, 켜면 퀘스트에 `Light` 를 알립니다. */
        bool lightBeacon( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const;
        /** @brief 지역의 야영지에서 쉽니다. 체력을 채우고 일어설 지역을 이 지역으로 둡니다. 야영지가 없으면 false 입니다. */
        [[nodiscard]] bool restAtCamp( const AdventureRegionDef& region );
        /** @brief 지역의 전투를 깼습니다. 클리어 깃발을 세우고 퀘스트에 `Clear` 지역과 보스 종마다 `Defeat` 를 알립니다. */
        void clearEncounter( const AdventureRegionDef& region, QuestLog& quests, GameFlags& flags ) const;

        /**
         * @brief 퀘스트 일지 알림을 보상으로 바꿉니다 — 단계에 들어설 때의 보상 값(`gold` · `heart`)을 지갑 · 몸에 준다.
         * @return 이번 알림에서 끝난 퀘스트 수입니다.
         */
        int32 applyQuestEvents( const vector<QuestEvent>& listEvent, Wallet& wallet, const hashed_string& currency );
        /**
         * @brief 보상 한 줄을 지갑 · 몸에 줍니다 — 퀘스트 단계 보상의 값과 몬스터 처치 보상(`<Drop rewardID="gold" amount="2"/>`)이 같은 이름(`gold` · `heart`)을 쓴다.
         * @param pSourceID 경고에 붙일 출처(퀘스트 · 몬스터 id)입니다. 모르는 이름은 경고하고 주지 않는다(데이터 오타가 보상을 조용히 지우지 않게).
         */
        void applyReward( const hashed_string& rewardID, int32 amount, Wallet& wallet, const hashed_string& currency, const utf8* pSourceID );

        const AdventureVitals& getVitals() const { return _vitals; }
        /** @brief 플레이어의 몸입니다(피해 `applyDamage` · 일어서기 `revive` · 체력 알림 `pollHealthEvents`). 일어설 자리는 `getRespawnRegion` 지역의 일어설 자리다. */
        AdventureVitals&     getVitals() { return _vitals; }
        const hashed_string& getRespawnRegion() const { return _respawnRegion; }
        /** @brief 일어설 지역을 바꿉니다(불러온 판에서 그 지역이 표에 없을 때 디렉터가 시작 지역으로 되돌린다). */
        void setRespawnRegion( const hashed_string& region ) { _respawnRegion = region; }

        /** @brief 몸과 일어설 지역을 씁니다. 몸의 설정은 `initialize` 에서 받은 것이라 싣지 않는다. */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

    private:
        PROPERTY( RuntimeState )
        AdventureVitals _vitals{}; ///< 설정 상한 검사 · 체력 최대값 다시 세우기는 그 형식의 읽기 검사 · 읽은 뒤 처리가 맡는다
        PROPERTY( RuntimeState )
        hashed_string _respawnRegion{};
    };
} // namespace sw
