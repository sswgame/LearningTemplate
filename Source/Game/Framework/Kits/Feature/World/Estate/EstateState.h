/**
 * @file EstateState.h
 * @brief 거점 경영의 진행(이은 거점 · 일꾼 · 창고 · 운송 · 시세 · 지식 · 친밀도 · 대화)과 규칙입니다. 씬은 `EstateGameModeComponent` 가 잇는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EstateCatalog;
    class Inventory;
    class LifeSkillComponent;
    class Wallet;

    /** @brief 거점 경영 명령의 결과입니다. */
    ENUM()
    enum class EstateResult : uint8
    {
        Ok,
        Unknown,        ///< 데이터에 없는 id
        NotLinked,      ///< 이은 거점과 길로 맞닿지 않았다
        Already,        ///< 이미 이었거나 고용했거나 대화 중이다
        NoContribution, ///< 남은 기여도가 모자라다
        InUse,          ///< 일꾼이 있거나 다른 거점이 이 거점을 지나 이어져 있다
        NotConnected,
        NoMoney,
        NoAffinity,
        NoItems,
        NoRoom,
        NoEnergy,
        NoKnowledge,
        NotTalking,
        NotPlain, ///< 가방에는 있지만 창고가 받는 보통 묶음이 모자라다(품질 묶음 · 개체 상태가 있는 것 · 닳은 것은 받지 않는다)
    };

    /** @brief 고용한 일꾼 하나입니다. */
    REFLECT()
    struct EstateHiredWorker
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _worker{};
        PROPERTY()
        hashed_string _node{};
        PROPERTY()
        float32 _progress{ 0.0f }; ///< 이번 작업에 들인 시간(빠르기 1 기준)
        PROPERTY()
        int32 _stamina{ 0 };
    };

    /** @brief 마을 창고의 물건 한 줄입니다. */
    REFLECT()
    struct EstateStock
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _town{};
        PROPERTY()
        hashed_string _item{};
        PROPERTY()
        int32 _count{ 0 };
    };

    /** @brief 마을 사이를 가는 짐 하나입니다. */
    REFLECT()
    struct EstateShipment
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _to{};
        PROPERTY()
        hashed_string _item{};
        PROPERTY()
        int32 _count{ 0 };
        PROPERTY()
        int32 _left{ 0 }; ///< 남은 게임 시간
    };

    /** @brief 마을에 판 만큼 떨어진 무역품 시세입니다. */
    REFLECT()
    struct EstateDemand
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _town{};
        PROPERTY()
        hashed_string _item{};
        PROPERTY()
        float32 _factor{ 1.0f };
    };

    /** @brief 대화 상대 한 사람의 친밀도입니다. */
    REFLECT()
    struct EstateBond
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _person{};
        PROPERTY()
        int32 _affinity{ 0 };
    };

    /** @brief 거점 경영의 진행입니다. */
    REFLECT()
    struct SW_KIT_API EstateState
    {
        REFLECT_BODY();

        PROPERTY()
        vector<hashed_string> _listNode{}; ///< 기여도를 들여 이은 거점(마을은 적지 않는다)
        PROPERTY()
        vector<EstateHiredWorker> _listHire{};
        PROPERTY()
        vector<EstateStock> _listStock{};
        PROPERTY()
        vector<EstateShipment> _listShipment{};
        PROPERTY()
        vector<EstateDemand> _listDemand{};
        PROPERTY()
        vector<EstateBond> _listBond{};
        PROPERTY()
        vector<hashed_string> _listKnowledge{};
        PROPERTY()
        vector<hashed_string> _listUsedTopic{}; ///< 이번 대화에서 꺼낸 화제
        PROPERTY()
        hashed_string _talkPerson{};
        PROPERTY()
        hashed_string _talkGroup{};
        PROPERTY()
        int32 _talkInterest{ 0 };
        PROPERTY()
        int32 _talkTurns{ 0 };

        bool  isConnected( const EstateCatalog& catalog, const hashed_string& node ) const;
        int32 computeUsedContribution( const EstateCatalog& catalog ) const;
        int32 getStock( const hashed_string& town, const hashed_string& item ) const;
        int32 getAffinity( const hashed_string& person ) const;
        bool  hasKnowledge( const hashed_string& topic ) const;
        /** @brief @p town 에서 지금 @p item 하나를 팔면 받는 값입니다(@p pLifeSkill 의 무역 레벨이 값을 올린다). 무역품이 아니면 0 입니다. */
        int32 computePrice( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, const LifeSkillComponent* pLifeSkill ) const;

        [[nodiscard]] EstateResult connect( const EstateCatalog& catalog, const hashed_string& node );
        /** @brief 거점을 끊고 기여도를 돌려받습니다. */
        [[nodiscard]] EstateResult disconnect( const EstateCatalog& catalog, const hashed_string& node );
        [[nodiscard]] EstateResult hire( const EstateCatalog& catalog, const hashed_string& worker, const hashed_string& node, Wallet& wallet );
        [[nodiscard]] EstateResult dismiss( const hashed_string& worker );
        /** @brief 가방의 음식 하나를 먹여 일꾼 기운을 채웁니다. */
        [[nodiscard]] EstateResult feed( const EstateCatalog& catalog, const hashed_string& worker, const hashed_string& food, Inventory& bag );
        /** @brief 게임 시간 @p hours 만큼 일꾼 · 운송 · 시세를 돌립니다. */
        void advanceHours( const EstateCatalog& catalog, int32 hours );

        [[nodiscard]] EstateResult ship( const EstateCatalog& catalog, const hashed_string& from, const hashed_string& to, const hashed_string& item, int32 count );
        [[nodiscard]] EstateResult withdraw( const hashed_string& town, const hashed_string& item, int32 count, Inventory& bag );
        /**
         * @brief 가방의 @p item 을 마을 창고에 맡깁니다. 창고는 id 와 수만 적으므로 보통 묶음(품질 0 · 개체 상태 없음 · 닳지 않음)만 받습니다.
         * @details 가방에 @p count 개가 없으면 `NoItems`, 있지만 보통 묶음이 모자라면 `NotPlain` 이고 아무것도 빼지 않습니다. 맡길 수 있는 수는 `countPlain` 입니다.
         *          무역 창고는 물건을 id 와 수로 세는 장부다(검은사막의 무역품 · 아노의 화물 — 등급이 다른 물건은 다른 물건이다). 품질 묶음은 가방에 남고 출하함으로 판다.
         */
        [[nodiscard]] EstateResult deposit( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, int32 count, Inventory& bag );
        /** @brief 가방 @p bag 에서 `deposit` 이 받는 @p item 의 수입니다(보통 묶음만). 화면은 맡길 수를 이 값으로 보이고 이 수만큼 맡깁니다 — 가방의 전체 수(`Inventory::getItemCount`)로 맡기면 품질 묶음이 섞인 가방은 하나도 못 맡긴다. */
        static int32 countPlain( const Inventory& bag, const hashed_string& item );
        /** @brief 창고의 무역품을 팝니다. 하나 팔 때마다 그 마을 시세가 떨어집니다. */
        [[nodiscard]] EstateResult sell( const EstateCatalog& catalog, const hashed_string& town, const hashed_string& item, int32 count, Wallet& wallet, LifeSkillComponent* pLifeSkill );

        [[nodiscard]] EstateResult runJob( const EstateCatalog& catalog, const hashed_string& job, Inventory& bag, LifeSkillComponent& lifeSkill );
        /** @brief @p person 과 대화를 엽니다(기력을 쓴다). 차례가 남은 앞 대화는 버려집니다 — 쌓던 흥미는 잃고, 이미 오른 친밀도는 남습니다. */
        [[nodiscard]] EstateResult startTalk( const EstateCatalog& catalog, const hashed_string& person, LifeSkillComponent& lifeSkill );
        [[nodiscard]] EstateResult pickTopic( const EstateCatalog& catalog, const hashed_string& topic );

    private:
        void addStock( const hashed_string& town, const hashed_string& item, int32 count );
        void learn( const hashed_string& topic );
    };
} // namespace sw
