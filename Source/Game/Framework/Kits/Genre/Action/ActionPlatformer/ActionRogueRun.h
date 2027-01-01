/**
 * @file ActionRogueRun.h
 * @brief 방 갈림길을 도는 판(`<Rogue>`)의 진행입니다. 갈림길(`RunMap`), 대가가 붙는 축복 · 영구 강화(`RunBuild`), 판마다 뽑는 콤보 · 주문, 금화 · 체력 · 마나, 음식 · 배부름, 든 가면 둘을 듭니다.
 * @details 흐름은 준비(영구 강화를 사거나 시작) → 갈림길 → 방 → 축복 → 갈림길 … → 챕터의 마지막 방(보스) → 축복 → 다음 챕터의 갈림길 … → 마지막 챕터의 마지막 방을 지나면 클리어입니다. 쓰러지면 준비로 돌아가고 금화 · 영구 강화 · 구한 NPC 만 남습니다.
 *          가면 방(`ActionRogueDef::_listMaskRoom`)을 지나면 축복 앞에 가면 하나를 고르고, 두 칸이 차 있으면 셋 가운데 하나를 버립니다.
 *          구한 NPC 는 준비 단계에 시설을 엽니다(`<Facility>`). 허브 월드 깃발로 넘기지 않고 이 판의 진행 파일에만 둔다(미니게임 하나로 닫힌 규칙).
 *          씬을 모르는 규칙이라 단위 테스트가 그대로 돌립니다. 방의 지형 · 적을 여는 일은 디렉터가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ActionPlatformerCatalog;
    class ActionPlatformerCombatSimulation;
    struct ActionFoodDef;
    struct ActionMaskDef;
    struct ActionRogueDef;
    struct ActionSpellDef;
    struct RunAccountProgress;

    /** @brief 갈림길 판의 단계입니다. */
    ENUM()
    enum class ActionRoguePhase : uint8
    {
        Prepare ENUMERATOR( DisplayName = "Prepare" ) = 0, ///< 0 번은 시작, 그 뒤는 영구 강화
        Path    ENUMERATOR( DisplayName = "Path" ),        ///< 다음 방을 고른다
        Room    ENUMERATOR( DisplayName = "Room" ),        ///< 싸우는 중
        Boon    ENUMERATOR( DisplayName = "Boon" ),        ///< 축복 하나를 고른다
        Won     ENUMERATOR( DisplayName = "Won" ),         ///< 마지막 방을 지났다
        Mask    ENUMERATOR( DisplayName = "Mask" ),        ///< 가면 하나를 고른다
        Discard ENUMERATOR( DisplayName = "Discard" ),     ///< 두 칸이 찬 채 셋째 가면을 골랐다 — 쓴 가면 · 남는 가면 · 새 가면 가운데 버릴 하나를 고른다
    };

    /** @brief 갈림길 판 하나의 상태와 규칙입니다. 카탈로그는 소유하지 않고 부르는 쪽이 넘깁니다. */
    REFLECT()
    class SW_KIT_API ActionRogueRun
    {
    public:
        // 판이 읽는 축복 · 영구 강화 능력치의 이름입니다. 그 밖의 이름을 적은 카탈로그로는 판을 열지 않는다.
        static constexpr utf8        kHealthStat[]  = "health";
        static constexpr utf8        kManaStat[]    = "mana";
        static constexpr utf8        kTakenStat[]   = "taken"; ///< 받는 피해에 더한다
        static constexpr utf8        kGoldStat[]    = "gold";  ///< 방마다 받는 금화에 더한다
        static constexpr utf8        kMeleeStat[]   = "melee";
        static constexpr utf8        kSpellStat[]   = "spell";
        static constexpr const utf8* kArrStatName[] = { kHealthStat, kManaStat, kTakenStat, kGoldStat, kMeleeStat, kSpellStat };

        REFLECT_BODY();

        static constexpr int32 kStartSlot     = 0; ///< 준비 단계의 시작 칸
        static constexpr int32 kMaskSlotCount = 2; ///< 드는 가면 수(쓴 것과 남는 것)

        /** @brief 갈림길, 축복 · 영구 강화, 난수, 선택지, 조합, 금화 · 체력 · 마나 · 음식 · 배부름 · 가면 · 단계를 싣습니다. */
        SW_DECLARE_STATE_IO();

        /** @brief 준비 단계로 엽니다. 금화와 영구 강화는 비어 있습니다. */
        void initialize( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, uint32 seed );
        /** @brief 판을 넘어 남는 것(영구 강화 · 구한 NPC · 금화 · 판 수)입니다. */
        RunAccountProgress captureProgress() const;
        /** @brief 저장한 진행을 얹고 준비 단계의 선택지를 다시 폅니다. `initialize` 뒤에 부릅니다. @p def 에 시설이 없는 NPC 가 들었으면 false 이고 바뀌지 않습니다. */
        [[nodiscard]] bool applyProgress( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const RunAccountProgress& progress );
        /** @brief 지금 단계의 @p slot 번째 선택지를 고릅니다. 없는 칸이거나 고를 수 없으면 false 이고 바뀌지 않습니다. */
        [[nodiscard]] bool choose( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, int32 slot );
        /** @brief 방의 적을 다 쓰러뜨렸습니다. 금화를 받고 저주와 배부름을 한 방 줄이고, 그 종류의 방에 갇힌 NPC 하나를 구하고, 마지막 챕터의 마지막 방이면 `Won`, 가면 방이면 가면을, 아니면 축복을 고릅니다(뽑을 축복이 없으면 바로 갈림길). */
        void clearRoom( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 쓰러졌습니다. 이번 판의 축복 · 음식을 버리고, 금화를 귀환 상한(`ActionRogueDef::capReturnGold`)으로 자르고 준비 단계로 돌아갑니다. */
        void fail( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );

        /** @brief 맞았습니다(받는 피해에 `taken` 을 더한다). */
        void hurt( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, int32 damage );
        /** @brief 마나 @p cost 를 냅니다. 모자라면 false 이고 그대로입니다. */
        [[nodiscard]] bool spendMana( int32 cost );
        /** @brief 적 하나를 쓰러뜨려 마나를 되찾습니다. */
        void gainMana( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );

        /** @brief 음식 @p foodID 를 가방에 넣습니다(먼저 받은 것부터 먹는다). */
        void takeFood( const hashed_string& foodID );
        /**
         * @brief 가방에서 배부름 한도에 들어가는 첫 음식을 먹습니다. 강화를 얻고(최대 랭크면 얻지 않는다) 그 뒤의 최대 체력까지 회복합니다.
         * @return 먹은 음식입니다. 판을 도는 중이 아니거나, 가방이 비었거나, 배가 불러 들어가는 음식이 없으면 nullptr 이고 바뀌지 않습니다.
         */
        const ActionFoodDef* eatFood( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const ActionPlatformerCatalog& catalog );

        /**
         * @brief 쓴 가면과 남는 가면을 바꿉니다. 방에서만 바꾸고, 콤보 전환(@p combat 의 `switchCombo`)이 받아야 바뀝니다 — 재사용 대기와 기술 중의 캔슬 창은 새 콤보의 `switchCooldown` · `switchMove` 입니다.
         * @return 새로 쓴 가면입니다(교대 기술은 부르는 쪽이 낸다). 가면이 하나뿐이거나 전환이 거절되면 nullptr 이고 바뀌지 않습니다.
         */
        const ActionMaskDef* swapMask( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, ActionPlatformerCombatSimulation& combat );
        /** @brief 든 가면이 `kMaskSlotCount` 안이고 겹치지 않으며 모두 @p def 의 가면이고 랭크가 그 `maxRank` 안인지입니다. 상태를 읽은 쪽이 봅니다(이 형식은 판 정의를 들지 않는다). */
        bool isMaskStateValid( const ActionRogueDef& def ) const;

        /** @brief 고른 축복 · 영구 강화와 쓴 가면(그 랭크)의 능력치 @p stat 합(정수부)입니다. */
        int32 getBonus( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, const hashed_string& stat ) const;
        int32 getMaxHealth( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const;
        int32 getMaxMana( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades ) const;

        /** @brief 지금 단계의 선택지를 화면 글로 적습니다(칸 순서). 글은 현지화 키 · 메시지라 그리는 쪽이 `LocalizedText::resolve` 로 풉니다. */
        void describeChoices( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades, vector<string>& outListText ) const;
        /** @brief 지금 방의 종류입니다. 갈림길에서 아직 고르지 않았으면 빈 이름입니다. */
        hashed_string getRoomType() const;
        /** @brief 같은 종류의 방 가운데 고르는 번호(층 + 열)입니다. */
        int32 getRoomVariant() const;
        /** @brief 지금 방의 조각 · 음식을 정하는 씨앗입니다(`ActionPlatformerCatalog::makeRoom`). 방을 고를 때 정해져 저장한 판도 같은 방을 연다. */
        uint32 getRoomSeed() const { return _roomSeed; }
        /** @brief 갈림길에서 고른 방에 서 있으면 true 입니다(준비 단계와 첫 갈림길은 false). */
        bool isInDungeon() const { return _phase != ActionRoguePhase::Prepare && getRoomType().empty() == false; }

        /** @brief 주문이 맞히는 적의 번호(@p listPosition 의 자리)를 담습니다. `Bolt` 는 겨눈 방향(@p aim, 길이 1)의 줄에서 옆으로 @p width 안의 가장 가까운 하나, `Nova` 는 범위 안 모두입니다. */
        static void findSpellTargets( const ActionSpellDef& spell, const float2& origin, const float2& aim, float32 width, const vector<float2>& listPosition, vector<int32>& outListIndex );

        ActionRoguePhase     getPhase() const { return _phase; }
        const RunBuild&      getBuild() const { return _build; }
        const RunBuild&      getPermanent() const { return _permanent; }
        const hashed_string& getComboID() const { return _comboID; }
        const hashed_string& getSpellID() const { return _spellID; }
        /** @brief 구한 NPC 입니다(구한 순서). 판을 넘어 남습니다. */
        const vector<hashed_string>& getRescued() const { return _listRescued; }
        /** @brief 가방의 음식입니다(받은 순서). 이번 판에서만 듭니다. */
        const vector<hashed_string>& getFoods() const { return _listFood; }
        /** @brief 든 가면과 그 랭크입니다(맨 앞이 쓴 것, `kMaskSlotCount` 까지). 이번 판에서만 듭니다. */
        const vector<SkillRank>& getMasks() const { return _listMask; }
        int32                    getSatiety() const { return _satiety; }
        int32                    getGold() const { return _gold; }
        int32                    getHealth() const { return _health; }
        int32                    getMana() const { return _mana; }
        int32                    getRunCount() const { return _runCount; }
        /** @brief 지금 도는 챕터의 번호(0 부터)입니다. 상태를 읽은 뒤 챕터 수 안인지는 부르는 쪽이 봅니다(이 형식은 판 정의를 들지 않는다). */
        int32 getChapterIndex() const { return _chapterIndex; }

    private:
        /** @brief 이번 판에서만 드는 것(축복 · 음식 · 가면 · 배부름)을 버립니다. 판을 여는 곳과 쓰러지는 곳이 함께 씁니다. */
        void dropRunGains();
        void startRun( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 준비 단계를 폅니다. 아직 구하지 못한 NPC 의 시설이 파는 강화는 선택지에 없습니다. */
        void openPreparePhase( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 갈림길을 폅니다. 지도의 마지막 방을 지났으면 다음 챕터의 지도를 긋습니다. */
        void openPath( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 챕터 @p chapterIndex 의 지도를 새로 긋습니다. 없는 챕터거나 그을 수 없으면 false 이고 지도 · 챕터가 바뀌지 않습니다. */
        [[nodiscard]] bool openChapter( const ActionRogueDef& def, int32 chapterIndex );
        /** @brief 축복을 뽑아 폅니다. 뽑을 축복이 없으면 바로 갈림길입니다. */
        void openBoonPhase( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 들지 않은 가면을 섞어 폅니다. 남은 가면이 없으면 false 이고 그대로입니다. */
        [[nodiscard]] bool openMaskPhase( const ActionRogueDef& def );
        /** @brief 맨 앞 가면의 콤보 · 주문을 이 판의 것으로 삼고, 줄어든 최대치에 체력 · 마나를 맞춥니다. 가면이 없으면 아무것도 하지 않습니다. */
        void wearMask( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 강화 · 가면이 바뀌어 줄어든 최대치에 체력 · 마나를 자릅니다. 최대치가 늘어도 채우지 않습니다(가면을 바꿔 끼워 회복하지 못하게). */
        void clampVitals( const ActionRogueDef& def, const RunUpgradeCatalog& upgrades );
        /** @brief 쓴 가면입니다. 가면이 없으면 nullptr 입니다. */
        const ActionMaskDef* findWornMask( const ActionRogueDef& def ) const;

    private:
        PROPERTY( RuntimeState )
        RunMap _map{};
        PROPERTY( RuntimeState )
        RunBuild _build{}; ///< 이번 판의 축복
        PROPERTY( RuntimeState )
        RunBuild _permanent{}; ///< 판을 넘는 영구 강화
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listChoice{}; ///< 준비 · 축복은 선택지 id, 갈림길은 노드 종류, 가면 · 버리기는 가면 id
        PROPERTY( RuntimeState )
        vector<hashed_string> _listRescued{}; ///< 판을 넘는 구한 NPC
        PROPERTY( RuntimeState )
        vector<hashed_string> _listFood{}; ///< 이번 판의 가방
        PROPERTY( RuntimeState )
        vector<SkillRank> _listMask{}; ///< 이번 판에 든 가면과 랭크(맨 앞이 쓴 것). 가면을 버리면 남은 든 가면의 랭크가 오른다
        PROPERTY( RuntimeState )
        hashed_string _comboID{};
        PROPERTY( RuntimeState )
        hashed_string _spellID{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _gold{ 0 };
        PROPERTY( RuntimeState )
        int32 _health{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _mana{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _satiety{ 0 };
        PROPERTY( RuntimeState, Min = 1 )
        uint32 _roomSeed{ 1 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _runCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _chapterIndex{ 0 };
        PROPERTY( RuntimeState )
        ActionRoguePhase _phase{ ActionRoguePhase::Prepare };
    };
} // namespace sw
