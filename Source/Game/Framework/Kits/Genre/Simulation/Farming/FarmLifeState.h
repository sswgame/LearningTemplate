/**
 * @file FarmLifeState.h
 * @brief 밭 밖의 일의 진행 상태와 규칙입니다. 씬 · 입력은 `FarmLifeGameModeComponent` 가 잇는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FarmLifeCatalog;
    class GameFlags;
    class Inventory;
    class RecipeCatalog;
    class ReputationState;
    struct FarmAnimalDef;
    struct FarmFamilyDef;
    struct FarmFairDef;
    struct FarmMineDef;
    struct FarmProjectDef;

    /** @brief 가축 돌보기 한 번에 한 일입니다. */
    ENUM()
    enum class FarmTendResult : uint8
    {
        Nothing,
        Collected,
        Petted,
        Fed,
    };

    /** @brief 선물 한 번의 결과입니다. */
    ENUM()
    enum class FarmGiftResult : uint8
    {
        Refused,
        Gifted,
        Dating,
        Married,
    };

    /** @brief 채집 지점에서 마지막으로 딴 날입니다. */
    REFLECT()
    struct FarmInteractionPointDay
    {
        REFLECT_BODY();

        static constexpr int32 kNoDay = -1; ///< 아직 어느 날도 아니다

        PROPERTY()
        hashed_string _spot{};
        PROPERTY()
        int32 _day{ kNoDay };
    };

    /** @brief 돌아가는 가공 장치 하나입니다. */
    REFLECT()
    struct FarmMachineSlot
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _spot{};
        PROPERTY()
        hashed_string _recipe{};
        PROPERTY()
        int32 _readyMinute{ 0 }; ///< 게임 시각(분). 이 시각부터 꺼낼 수 있다
    };

    /** @brief 가축 한 마리의 오늘입니다. */
    REFLECT()
    struct FarmAnimalState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _animal{};
        PROPERTY()
        int32 _fedDays{ 0 };
        PROPERTY()
        bool _bFedToday{ false };
        PROPERTY()
        bool _bProductReady{ false };
    };

    /** @brief 복구 사업에 낸 재료 한 줄입니다. */
    REFLECT()
    struct FarmDonation
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _project{};
        PROPERTY()
        hashed_string _item{};
        PROPERTY()
        int32 _count{ 0 };
    };

    /** @brief 품평회에 낸 결과입니다. */
    ENUM()
    enum class FarmFairResult : uint8
    {
        Closed,  ///< 축제 날 · 시간이 아니다
        Refused, ///< 낼 것이 없거나 품질이 모자라다(물건은 남는다)
        Won
    };

    /** @brief 과수 자리 하나에 선 나무입니다. */
    REFLECT()
    struct FarmOrchardTreeState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _spot{};
        PROPERTY()
        hashed_string _tree{};
        PROPERTY()
        int32 _ageDays{ 0 };
        PROPERTY()
        int32 _produceCount{ 0 }; ///< 달려 있는 열매 수
    };

    /** @brief 바위 하나를 깬 결과입니다. */
    struct FarmRockHit
    {
        hashed_string _ore{};
        bool          _bLadderFound{ false };
    };

    /** @brief 채집 · 낚시 · 광산 · 가공 · 목축 · 마을 복구 · 가족 · 과수 · 편지의 진행입니다. */
    REFLECT()
    struct SW_KIT_API FarmLifeState
    {
        REFLECT_BODY();

        static constexpr int32    kMinutesPerDay = 1440;
        static constexpr Duration kBiteWindow    = Duration::fromSeconds( 1.5 ); ///< 입질을 챌 수 있는 시간

        PROPERTY()
        vector<FarmInteractionPointDay> _listForaged{};
        PROPERTY()
        vector<FarmMachineSlot> _listMachine{};
        PROPERTY()
        vector<FarmAnimalState> _listAnimal{};
        PROPERTY()
        vector<FarmDonation> _listDonation{};
        PROPERTY()
        vector<FarmOrchardTreeState> _listTree{};
        PROPERTY()
        vector<hashed_string> _listReadLetter{}; ///< 읽은 편지 id
        PROPERTY()
        hashed_string _fish{}; ///< 걸릴 물고기
        PROPERTY()
        TimedReaction _fishLine{}; ///< 낚싯줄. 열린 동안이 입질이다
        PROPERTY()
        hashed_string _heldItem{};
        PROPERTY()
        hashed_string _datingNPC{};
        PROPERTY()
        hashed_string _spouse{};
        PROPERTY()
        int32 _weddingDay{ 0 };
        PROPERTY()
        int32 _childCount{ 0 };
        PROPERTY()
        int32 _lastDay{ FarmInteractionPointDay::kNoDay };
        PROPERTY()
        int32 _mineFloor{ 0 }; ///< 0 이면 광산 밖
        PROPERTY()
        int32 _mineDeepest{ 0 };
        PROPERTY()
        int32 _rocksBroken{ 0 }; ///< 이 층에서 깬 바위 수
        PROPERTY()
        bool _bLadderFound{ false };
        PROPERTY()
        int32 _foragedCount{ 0 };
        PROPERTY()
        int32 _fishCaught{ 0 };
        PROPERTY()
        int32 _castCount{ 0 };
        PROPERTY()
        int32 _productCount{ 0 };

        /** @brief 오늘 그 지점에서 딸 것입니다. 이미 땄거나 철에 나는 것이 없으면 빈 값입니다. */
        [[nodiscard]] optional<hashed_string> peekForage( const FarmLifeCatalog& catalog, const hashed_string& spot, int32 day, const hashed_string& season, uint32 seed ) const;
        void                                  markForaged( const hashed_string& spot, int32 day );

        /** @brief 낚싯줄을 던집니다. 지금 철 · 시각 · 날씨에 낚이는 것이 없으면 false 입니다. */
        [[nodiscard]] bool castLine( const FarmLifeCatalog& catalog, const hashed_string& season, int32 hour, bool bRain, uint32 seed );
        void               updateFishing( float32 deltaTime );
        /** @brief 챕니다. 입질 중이면 잡은 물고기를 @p count 마리 가방에 넣고, 아니면 놓치고 빈 값입니다. 다 담을 자리가 없으면 빈 값이고 입질은 그대로입니다. */
        [[nodiscard]] optional<hashed_string> reelIn( Inventory& bag, int32 count );
        void                                  cancelFishing();

        void enterMine( const FarmMineDef& mine );
        void leaveMine() { _mineFloor = 0; }
        /** @brief 사다리를 찾았으면 한 층 내려갑니다. */
        [[nodiscard]] bool descend( const FarmMineDef& mine );
        /** @brief 다음 바위에서 나올 광석입니다. 광산 밖이거나 이 층의 바위가 없으면 빈 값입니다. */
        [[nodiscard]] optional<hashed_string> peekOre( const FarmLifeCatalog& catalog, int32 day, uint32 seed ) const;
        /** @brief 바위 하나를 깹니다. 광석은 `peekOre` 가 돌려준 것이고, 광산 밖이거나 이 층의 바위가 없으면 빈 값입니다. */
        [[nodiscard]] optional<FarmRockHit> hitRock( const FarmLifeCatalog& catalog, int32 day, uint32 seed );

        const FarmMachineSlot* findMachine( const hashed_string& spot ) const;
        /** @brief 지점 id 가 조리법의 `station` 인 조리법 가운데 재료가 있는 첫 것을 시작합니다. */
        [[nodiscard]] bool startMachine( const RecipeCatalog& recipes, const hashed_string& spot, Inventory& bag, int32 nowMinute );
        /** @brief 다 된 것을 가방에 넣습니다(산출마다 @p yieldBonus 개를 더한다). 덜 됐거나 자리가 없으면 false 이고 장치는 그대로입니다. */
        [[nodiscard]] bool collectMachine( const RecipeCatalog& recipes, const hashed_string& spot, Inventory& bag, int32 nowMinute, int32 yieldBonus );

        const FarmAnimalState* findAnimalState( const hashed_string& animal ) const;
        /** @brief 산물 거두기 → 쓰다듬기 → 먹이 차례로 하나를 합니다. 거둘 때는 `1 + yieldBonus` 개를 넣습니다. */
        [[nodiscard]] FarmTendResult tendAnimal( const FarmAnimalDef& animal, ReputationState& reputation, Inventory& bag, int32 day, int32 yieldBonus );
        void                         advanceAnimals( const FarmLifeCatalog& catalog );

        /** @brief 가방에서 사업에 모자란 재료를 냅니다. 낸 것이 있으면 true 입니다. */
        [[nodiscard]] bool donate( const FarmProjectDef& project, Inventory& bag );
        /** @brief 음식이면 하나 먹고 차는 기력을 돌려줍니다. 음식이 아니거나 가방에 없으면 빈 값입니다. */
        [[nodiscard]] static optional<int32> eat( const FarmLifeCatalog& catalog, const hashed_string& item, Inventory& bag );
        bool                                 isProjectDone( const FarmProjectDef& project ) const;
        int32                                getDonated( const hashed_string& project, const hashed_string& item ) const;

        /** @brief 꽃다발은 사귀기, 반지는 결혼, 그 밖은 호감도 선물입니다. 받지 않으면 아이템을 남깁니다. 품질이 다른 묶음이 여럿이면 건넬 묶음은 `ReputationState::findGiftSlot` 이 고릅니다. */
        [[nodiscard]] FarmGiftResult give( const FarmFamilyDef& family, const hashed_string& npc, const hashed_string& item, ReputationState& reputation, Inventory& bag, int32 day );
        void                         advanceFamily( const FarmFamilyDef& family, const ReputationState& reputation, int32 day );

        const FarmOrchardTreeState* findTree( const hashed_string& spot ) const;
        /** @brief 빈 과수 자리에 가방의 묘목 하나를 심습니다. 나무가 이미 있거나 묘목이 없으면 false 입니다. */
        [[nodiscard]] bool plantTree( const FarmLifeCatalog& catalog, const hashed_string& spot, Inventory& bag );
        /** @brief @p days 일을 넘깁니다. 나무가 그만큼 자라고, 다 자란 나무는 제철(@p season)이면 하루 하나씩 `_maxProduce` 까지 열매를 답니다. */
        void advanceTrees( const FarmLifeCatalog& catalog, const hashed_string& season, int32 days );
        /** @brief 달린 열매를 모두 따 가방에 넣고 딴 수를 돌려줍니다. 품질은 나무의 나이가 정합니다. 열매가 없거나 다 담을 자리가 없으면 0 이고 열매는 그대로입니다. */
        [[nodiscard]] int32 harvestTree( const FarmLifeCatalog& catalog, const hashed_string& spot, Inventory& bag );

        /** @brief 와 있는데 아직 읽지 않은 편지 수입니다. 도착은 편지의 깃발이 정합니다. */
        int32 countUnreadLetters( const FarmLifeCatalog& catalog, const GameFlags& flags ) const;
        /** @brief 와 있는 첫 편지를 읽고 동봉한 것을 가방에 넣습니다. 읽은 편지 id 를 돌려주고, 온 편지가 없거나 담을 자리가 없으면 빈 값이고 편지는 남습니다. */
        [[nodiscard]] optional<hashed_string> readLetter( const FarmLifeCatalog& catalog, const GameFlags& flags, Inventory& bag );

        /** @brief 품평회에 @p item 가운데 붙는 품질의 하나를 냅니다(붙는 묶음이 여럿이면 품질이 가장 낮은 것). 붙으면 물건을 내고 상품을 받습니다. 떨어지거나 상품을 담을 자리가 없으면 물건은 가방에 남습니다. */
        [[nodiscard]] static FarmFairResult enterFair( const FarmFairDef& fair, const hashed_string& item, Inventory& bag, const hashed_string& season, int32 dayOfSeason, int32 hour );
    };
} // namespace sw
