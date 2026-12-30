/**
 * @file AreaSurvivalMatch.h
 * @brief 구역 생존 한 판의 규칙입니다. 상자 · 채집 → 조합 제작 → 장비, 야생 동물, 금지 구역, 무기 숙련, 팀 순위를 고정 걸음으로 흘립니다.
 * @details 입력은 `SurvivalCommand` 하나뿐이고 판이 검사합니다(서버 정본). 같은 씨앗 · 같은 기록을 다시 흘리면 같은 판이 됩니다(리플레이 · 상태 저장).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 명령의 종류입니다. */
    ENUM()
    enum class SurvivalCommandType : uint8
    {
        Move = 0, ///< `_point` 로 걷는다
        Attack,   ///< 생존자 `_value` 를 친다
        Hunt,     ///< 야생 동물 `_value` 를 친다
        Open,     ///< 상자 `_value` 를 연다
        Gather,   ///< 지금 지역의 재료를 하나 얻는다
        Craft,    ///< 레시피 `_id`
        Equip,    ///< 장비 `_id`
        Use,      ///< 음식 `_id`
        SetBot,   ///< `_value` 1 이면 이 생존자를 봇이 몬다
        Count,
    };

    /** @brief 생존자 하나가 내는 명령입니다. */
    struct SurvivalCommand
    {
        SurvivalCommandType _type{ SurvivalCommandType::Move };
        int32               _survivor{ 0 };
        int32               _value{ 0 };
        float2              _point{};
        hashed_string       _id{};
        uint32              _step{ 0 }; ///< 판이 받으며 적는다
    };

    /** @brief "없음"을 뜻하는 생존자 · 야생 · 상자 · 지역 번호입니다. */
    inline constexpr int32 kNoSurvivalIndex = -1;

    /**
     * @class AreaSurvivalMatch
     * @brief 판 하나입니다. 카탈로그 셋은 빌려 쓰며 판보다 오래 살아야 합니다.
     */
    class SW_KIT_API AreaSurvivalMatch
    {
    public:
        /** @brief 생존자 하나입니다. 같은 팀은 번호가 이어집니다. */
        struct Survivor
        {
            static constexpr int32 kWeaponTypes = 4;

            ItemStackList _bag{};
            float2        _position{};
            float2        _destination{};
            hashed_string _weapon{};
            hashed_string _armor{};
            float32       _health{ 0.0f };
            float32       _maxHealth{ 0.0f };
            Duration      _attackCooldown{};
            Duration      _gatherCooldown{};
            Duration      _restrictedLeft{};
            int32         _experience[kWeaponTypes]{};
            int32         _team{ 0 };
            int32         _target{ kNoSurvivalIndex };
            int32         _wildTarget{ kNoSurvivalIndex };
            bool          _bMoving{ false };
            bool          _bBot{ true };

            bool isAlive() const { return _health > 0.0f; }
        };

        /** @brief 상자 하나입니다. */
        struct Chest
        {
            float2 _position{};
            int32  _area{ 0 };
            bool   _bOpened{ false };
        };

        /** @brief 야생 동물 하나입니다. */
        struct Wildlife
        {
            const SurvivalWildlifeDef* _pDef{ nullptr };
            float2                     _position{};
            float32                    _health{ 0.0f };
            int32                      _target{ kNoSurvivalIndex };
            Duration                   _attackCooldown{};
            Duration                   _respawnLeft{};

            bool isAlive() const { return _health > 0.0f; }
        };

        static constexpr float32 kStep  = 0.1f;
        static constexpr float32 kReach = 2.0f; ///< 상자를 여는 거리(m)

        /** @brief 판을 엽니다. 지역 · 야생이 가리키는 전리품 표가 없거나 레시피가 태그 재료를 쓰면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initialize( const AreaSurvivalCatalog& catalog, const RecipeCatalog& recipes, const LootCatalog& loot, uint32 seed );
        /** @brief 연 판을 같은 카탈로그 · 씨앗으로 처음부터 다시 엽니다. 명령 기록과 걸음도 비웁니다. */
        [[nodiscard]] bool restart() { return initialize( *_pCatalog, *_pRecipes, *_pLoot, _seed ); }
        /** @brief 고정 걸음 하나를 흘립니다. */
        void step();
        /** @brief 같은 씨앗으로 다시 열어 기록한 명령을 넣으며 @p stepCount 걸음까지 흘립니다. */
        [[nodiscard]] bool replay( const AreaSurvivalCatalog& catalog, const RecipeCatalog& recipes, const LootCatalog& loot, uint32 seed, const vector<SurvivalCommand>& listCommand,
                                   uint32 stepCount );
        /** @brief 명령을 검사해 적용하고, 받았으면 기록합니다. */
        [[nodiscard]] bool submit( const SurvivalCommand& command );

        // ---- 시나리오 · 확인용. 명령 기록에 남지 않으므로(서버가 받는 명령도 아니다) 이것을 쓴 판은 `replay` 로 같은 판이 되지 않는다 ----
        /** @brief 살아 있는 생존자의 가방에 아이템을 넣습니다. */
        [[nodiscard]] bool giveItem( int32 survivor, const hashed_string& itemID, int32 count );
        /** @brief 살아 있는 생존자를 @p position 에 세우고 하던 일을 멈춥니다. */
        [[nodiscard]] bool placeSurvivor( int32 survivor, const float2& position );
        /** @brief 살아 있는 생존자의 체력을 깎습니다. 0 이 되면 탈락합니다. */
        [[nodiscard]] bool hurtSurvivor( int32 survivor, float32 damage );

        const AreaSurvivalCatalog*     getCatalog() const { return _pCatalog; }
        const vector<Survivor>&        getSurvivors() const { return _listSurvivor; }
        const vector<Chest>&           getChests() const { return _listChest; }
        const vector<Wildlife>&        getWildlife() const { return _listWild; }
        const vector<SurvivalCommand>& getCommandLog() const { return _listLog; }
        uint32                         getStepCount() const { return _stepCount; }
        uint32                         getSeed() const { return _seed; }
        bool                           isEnded() const { return _bEnded; }
        /** @brief 팀의 최종 순위(1 이 우승)입니다. 아직 남아 있으면 0 입니다. */
        int32 getTeamRank( int32 team ) const;
        int32 countLiving() const;
        /** @brief 지금까지 금지된 지역 수입니다. */
        int32 countRestricted() const;
        /** @brief 지역 @p area(카탈로그 순서)가 금지됐으면 true 입니다. */
        bool isAreaRestricted( int32 area ) const;
        /** @brief @p position 이 든 지역 번호입니다. 어느 지역도 아니면 `kNoSurvivalIndex` 입니다. */
        int32 findArea( const float2& position ) const;
        /** @brief 레시피 @p recipe 의 재료를 @p inoutBag 에서 빼고 결과를 담습니다. 만들 수 없으면 가방을 두고 false 입니다(제작 명령과 HUD 의 제작 목록이 함께 쓴다). */
        [[nodiscard]] bool tryCraft( ItemStackList& inoutBag, const hashed_string& recipe ) const;
        /** @brief 지금 든 무기로 주는 피해입니다(숙련 포함). */
        float32 computeAttack( int32 survivor ) const;
        uint64  computeStateHash() const;

    private:
        [[nodiscard]] bool apply( const SurvivalCommand& command );
        /** @brief 도는 판의 살아 있는 생존자입니다. 아니면 nullptr 입니다. */
        Survivor*          findLiving( int32 survivor );
        void               stepSurvivor( int32 index );
        void               stepWild( int32 index );
        void               stepBot( int32 index );
        void               hitSurvivor( int32 target, float32 amount );
        void               hitWildlife( int32 attacker, int32 target );
        void               eliminate( int32 survivor );
        void               moveToward( float2& inoutPosition, const float2& goal ) const;
        float32            computeRange( const Survivor& survivor ) const;
        SurvivalWeaponType findWeaponType( const Survivor& survivor ) const;
        Duration           computeTime() const;
        /** @brief @p position 이 금지 구역이면 true 입니다. 모든 지역이 금지되면 어디나 금지입니다. */
        bool isRestricted( const float2& position ) const;

    private:
        vector<Survivor>           _listSurvivor{};
        vector<Chest>              _listChest{};
        vector<Wildlife>           _listWild{};
        vector<SurvivalCommand>    _listLog{};
        vector<int32>              _listTeamRank{};
        DeterministicRandom32      _random{};
        uint32                     _seed{ 1 };
        const AreaSurvivalCatalog* _pCatalog{ nullptr };
        const RecipeCatalog*       _pRecipes{ nullptr };
        const LootCatalog*         _pLoot{ nullptr };
        uint32                     _stepCount{ 0 };
        bool                       _bEnded{ false };
    };
} // namespace sw
