/**
 * @file BeastHuntEncounter.h
 * @brief 수렵 한 판의 규칙 — 사냥꾼 하나와 동행(AI) 0 ~ 3 명, 대형 괴물 하나, 영역을 다투러 오는 괴물 하나입니다. 엔진 시계 · 렌더를 모릅니다.
 * @details 부위 파괴 · 절단 · 상처 · 갈무리는 `StrikeState`, 괴물 · 사냥꾼 체력과 경직(눕힘)은 `HealthStateMachine`, 분노는 `AwakeningGauge`, 공격 범위는 `AreaShape` 입니다.
 *          흐름: 싸움 → (체력이 `_fleeBelow` 아래면 둥지로 달아나 잔다) → 토벌(갈무리 뒤 승리) 또는 함정 + 마취 포획(승리). 쓰러짐이 `_faints` 를 넘으면 실패입니다.
 *          평면은 XZ 이고 `float2` 의 y 가 z 입니다. 괴물이 보는 쪽 앞은 머리(`Front`), 뒤는 꼬리(`Back`), 점프 공격은 위(`High`)입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class LootCatalog;

    /** @brief 판의 단계입니다. */
    ENUM()
    enum class BeastHuntPhase : uint8
    {
        Hunt = 0,
        Carve,    ///< 토벌한 몸을 갈무리한다
        Slain,    ///< 토벌하고 갈무리가 끝났다(승리)
        Captured, ///< 잡았다(승리)
        Failed,
    };

    /** @brief 괴물의 지금 상태입니다. */
    ENUM()
    enum class BeastHuntMonsterState : uint8
    {
        Fight = 0,
        Flee,    ///< 절뚝이며 둥지로 간다
        Sleep,   ///< 둥지에서 자며 회복한다
        Trapped, ///< 함정에 걸렸다
        Mounted, ///< 사냥꾼이 올라타 있다
        TurfWar, ///< 다른 괴물과 싸운다
    };

    /** @brief 사냥꾼이 지금 하는 동작입니다. */
    ENUM()
    enum class BeastHuntAction : uint8
    {
        None = 0,
        Swing, ///< 무기 동작(앞동작 → 뒷동작)
        Reload,
        Sharpen,
        Dodge,
    };

    /** @brief 인계선을 놓는 단계입니다. */
    ENUM()
    enum class BeastHuntTripwireState : uint8
    {
        None = 0,
        Anchored, ///< 한쪽 끝을 박았다
        Armed,    ///< 괴물이 지나가면 터진다
    };

    /** @brief 플레이어의 이번 걸음 명령입니다. */
    struct BeastHuntCommand
    {
        float2 _move{ 0.0f, 0.0f };
        bool   _bAttack{ false };
        bool   _bJump{ false };
        bool   _bDodge{ false }; ///< 올라타 있으면 흔들림을 버틴다
        bool   _bSharpen{ false };
        bool   _bReload{ false };
        bool   _bTrap{ false };
        bool   _bTranq{ false };
        bool   _bCarve{ false };
        bool   _bPotion{ false };
        bool   _bScan{ false };    ///< 탐지 장치
        bool   _bElement{ false }; ///< 속성 탄 바꾸기
        bool   _bWire{ false };    ///< 인계선 한쪽 끝을 박는다
        bool   _bFocus{ false };   ///< 누르고 있는 동안 집중 모드
    };

    /** @brief 준비에서 고른 것입니다. */
    struct BeastHuntBuild
    {
        int32    _weapon{ 0 };
        int32    _loadout{ 0 };
        int32    _meal{ 0 };
        int32    _allies{ 0 };
        int32    _season{ 0 };
        Duration _mealTime{}; ///< 시간제 식사의 남은 효과 시간(0 = 식사 데이터의 시간 그대로)
    };

    /** @brief 방어구 · 세트 · 식사에서 온 스킬 효과입니다(0 = 없음). */
    REFLECT()
    struct BeastHuntEffects
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        float32 _attack{ 0.0f }; ///< 피해 증가 비율
        PROPERTY( RuntimeState )
        float32 _guard{ 0.0f }; ///< 받는 피해 감소 비율
        PROPERTY( RuntimeState )
        float32 _sharpness{ 0.0f }; ///< 예리도를 안 깎을 비율(0.5 = 두 번에 한 번)
        PROPERTY( RuntimeState )
        float32 _trapper{ 0.0f }; ///< 함정 지속 증가 비율
        PROPERTY( RuntimeState )
        float32 _health{ 0.0f }; ///< 최대 체력 증가
        PROPERTY( RuntimeState )
        int32 _carve{ 0 }; ///< 갈무리 추가 횟수
    };

    /** @brief 동행 하나입니다. */
    REFLECT()
    struct BeastHuntAlly
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        HealthStateMachine _health{};
        PROPERTY( RuntimeState )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        Countdown _attack{};
        PROPERTY( RuntimeState )
        Countdown _return{}; ///< 쓰러진 뒤 돌아오기까지
    };

    /**
     * @class BeastHuntEncounter
     * @brief 수렵 한 판의 진행입니다. 상태는 반사 칸이고 카탈로그 · 전리품 표는 `bind` 로 다시 겁니다.
     */
    REFLECT()
    class SW_KIT_API BeastHuntEncounter
    {
    public:
        REFLECT_BODY();

        /**
         * @brief @p monsterID 를 사냥하는 판을 새로 엽니다.
         * @return 괴물 · 무기 · 장비 · 식사가 데이터에 없거나 체력 설정이 범위 밖이면 false 입니다.
         */
        [[nodiscard]] bool start( const BeastHuntCatalog& catalog, const LootCatalog& loot, const hashed_string& monsterID, const BeastHuntBuild& build, uint32 seed );
        /** @brief 상태를 읽은 뒤 데이터를 다시 겁니다. 데이터와 상태가 맞지 않으면 false 입니다. */
        [[nodiscard]] bool bind( const BeastHuntCatalog& catalog, const LootCatalog& loot );
        /** @brief 걸음 하나입니다. */
        void update( GameSeconds frameTime, const BeastHuntCommand& command );
        /** @brief 자동 플레이의 이번 걸음 명령입니다(괴물에게 다가가 친다). */
        BeastHuntCommand makeBotCommand() const;

        // ---- 시나리오 · 확인용 ----
        /** @brief 사냥꾼을 괴물의 @p zone 쪽 무기 사거리 안에 세웁니다. */
        void placeHunter( HitZone zone );
        /** @brief 괴물이 움직이지도 공격하지도 않게 합니다. */
        void setPacified( bool bPacified ) { _bPacified = bPacified; }
        /** @brief 괴물을 @p point 로 옮깁니다(시나리오 · 확인용: 웅덩이에 세운다). */
        void placeQuarry( const float2& point );
        /** @brief 괴물 체력을 최대의 @p ratio 로 깎습니다. */
        void weaken( float32 ratio );
        /** @brief 사냥꾼이 피해를 받습니다. 쓰러지면 야영지에서 되살아나고 횟수를 넘기면 판이 실패로 끝납니다. */
        void hurtHunter( float32 damage );

        // ---- 도구 읽기 ----
        bool                   isScanning() const { return _scan.isActive(); }
        bool                   isGliding() const { return _glide.isActive(); }
        bool                   isDiving() const { return _bDiving; }
        float32                getBreath() const { return _breath.getRemaining(); }
        int32                  getGlideCount() const { return _glideCount; }
        int32                  getDiveCount() const { return _diveCount; }
        bool                   isAlerted() const { return _bAlerted; }
        bool                   isHeavyDropped() const { return _bHeavyDropped; }
        const float2&          getHeavyPosition() const { return _heavyPosition; }
        int32                  getHeavyAmmo() const { return _heavyAmmo; }
        int32                  getHeavyShots() const { return _heavyShots; }
        BeastHuntTripwireState getTripwireState() const { return _tripwireState; }
        const float2&          getWireStart() const { return _wireStart; }
        const float2&          getWireEnd() const { return _wireEnd; }
        int32                  getWires() const { return _wires; }
        int32                  getWireTriggers() const { return _wireTriggers; }
        int32                  getScanCount() const { return _scanCount; }
        int32                  getElementProcs() const { return _elementProcs; }
        /** @brief 고른 속성 번호입니다. 0 이면 보통 탄, 그 밖은 `getElements()[번호 - 1]` 입니다. */
        int32 getElement() const { return _element; }
        /** @brief 고른 속성의 남은 탄입니다. 보통 탄이면 0 입니다. */
        int32 getElementAmmo() const;
        /** @brief 고른 속성의 지금 게이지와 문턱입니다(보통 탄이면 0). 문턱은 효과가 날 때마다 오른다. */
        float32 getElementGauge() const;
        float32 getElementThreshold() const;
        float32 getStunRemaining() const { return _stun.getRemaining(); }
        float32 getSlowRemaining() const { return _slow.getRemaining(); }
        /** @brief 고른 속성의 데이터입니다. 보통 탄이면 nullptr 입니다. */
        const BeastHuntElementDef* findElement() const;

        // ---- 읽기 ----
        BeastHuntPhase               getPhase() const { return _stage; }
        BeastHuntMonsterState        getMonsterState() const { return _mood; }
        BeastHuntAction              getAction() const { return _action; }
        const HealthStateMachine&    getHunterHealth() const { return _hunter; }
        const HealthStateMachine&    getMonsterHealth() const { return _quarry; }
        const StrikeState&           getStrike() const { return _strike; }
        const BeastHuntEffects&      getEffects() const { return _effects; }
        const vector<BeastHuntAlly>& getAllies() const { return _listAlly; }
        const vector<hashed_string>& getHaul() const { return _listHaul; }
        const float2&                getHunterPosition() const { return _hunterPosition; }
        const float2&                getMonsterPosition() const { return _quarryPosition; }
        const float2&                getMonsterFacing() const { return _quarryFacing; }
        const float2&                getRivalPosition() const { return _rivalPosition; }
        const float2&                getTrapPosition() const { return _trapPosition; }
        const float2&                getTailPosition() const { return _tailPosition; }
        bool                         isRivalPresent() const { return _bRivalPresent; }
        bool                         isTrapPlaced() const { return _bTrapPlaced; }
        bool                         isEnraged() const { return _rage.isActive(); }
        bool                         isWindingUp() const { return _windup.isActive(); }
        bool                         isToppled() const { return _quarry.isPoiseBroken(); }
        int32                        getSharpness() const { return _sharpness; }
        int32                        getAmmo() const { return _ammo; }
        int32                        getReserve() const { return _reserve; }
        int32                        getPotions() const { return _potions; }
        int32                        getTraps() const { return _traps; }
        int32                        getTranqBombs() const { return _tranqBombs; }
        int32                        getFaints() const { return _faints; }
        int32                        getBounces() const { return _bounces; }
        int32                        getSharpenCount() const { return _sharpenCount; }
        int32                        getReloadCount() const { return _reloadCount; }
        int32                        getTopples() const { return _topples; }
        int32                        getTrapCatches() const { return _trapCatches; }
        int32                        getTurfWars() const { return _turfWars; }
        int32                        getFlees() const { return _flees; }
        int32                        getSleeps() const { return _sleeps; }
        int32                        getRageCount() const { return _rageCount; }
        int32                        getWoundBursts() const { return _woundBursts; }
        int32                        getCarveCount() const { return _carveCount; }
        bool                         isFocusing() const { return _bFocusing; }
        bool                         isMealActive() const { return _bMealActive; }
        /** @brief 시간제 식사의 남은 효과 시간입니다. 끝났거나 시간제가 아니면 0 입니다. */
        Duration getMealTimeLeft() const { return Duration::fromSeconds( _mealLeft.getRemaining() ); }
        int32    countOpenWound() const;
        int32    countBrokenParts() const;
        int32    countSeveredParts() const;
        int32    getMembers() const { return static_cast<int32>( _listAlly.size() ) + 1; }
        /** @brief 지금 남은 예리도의 단계 번호(0 이 가장 날카롭다)입니다. 원거리 무기면 0 입니다. */
        int32                      findSharpnessLevel() const;
        const BeastHuntMonsterDef* findMonster() const;
        const BeastHuntWeaponDef*  findWeapon() const;

    private:
        /** @brief 방어구 · 세트 · (효과가 남은) 식사의 스킬 포인트를 모아 효과로 바꿉니다. */
        void computeEffects();
        void updateMeal( GameSeconds frameTime );
        void updateHunter( GameSeconds frameTime, const BeastHuntCommand& command );
        void startSwing( BeastHuntMoveType type );
        /** @brief 지금 동작의 무기 판정을 괴물에게 냅니다. */
        void resolveSwing();
        /** @brief 괴물에게 타격 하나를 줍니다(사냥꾼 · 동행 공용). @p aimedPart 가 있으면 그 부위를 치고, 터진 상처의 전리품을 얻습니다. */
        void strikeMonster( float32 damage, float32 poise, HitZone zone, StrikeType type, bool bHeavy, optional<int32> aimedPart );
        /** @brief 지금 계절입니다. 계절이 없는 데이터면 nullptr 입니다. */
        const BeastHuntSeasonDef* findSeason() const;
        void                      updateMounted( const BeastHuntCommand& command );
        void                      throwTranq();
        void                      carve();
        void                      updateAllies( GameSeconds frameTime );
        void                      updateQuarry( GameSeconds frameTime );
        void                      attackTargets();
        void                      updateRival( GameSeconds frameTime );
        void                      rollHaul( const hashed_string& table );
        void                      updateTools( GameSeconds frameTime, const BeastHuntCommand& command );
        /** @brief 회피 버튼입니다. 처한 자리에 따라 구르기 · 방패 활공 · 잠수 · 물 밖으로 나오기가 됩니다. */
        void evade();
        /** @brief 점 @p point 를 품은 물웅덩이입니다. 없으면 nullptr 입니다. */
        const BeastHuntWaterDef* findWaterAt( const float2& point ) const;
        /** @brief 잠수한 물의 바닥에서 건집니다(웅덩이마다 한 번). */
        void lootWater();
        /** @brief 화상이 괴물의 체력을 깎습니다. */
        void updateBurn( GameSeconds frameTime );
        void placeWire();
        void chargeElement();
        void triggerElement( const BeastHuntElementDef& element );
        /** @brief 순찰 중인 괴물이 사냥꾼을 못 봤으면 순찰길을 걷고 true 를 돌려줍니다. */
        bool updatePatrol( GameSeconds frameTime );
        void finishSlain();
        /** @brief 점 @p point 가 괴물의 어느 쪽인지입니다. */
        HitZone findZone( const float2& point ) const;
        /** @brief @p type 동작입니다. 연속 동작은 지금 마디입니다. 무기에 없으면 nullptr 입니다. */
        const BeastHuntMoveDef* findMove( BeastHuntMoveType type ) const;

    private:
        const BeastHuntCatalog* _pCatalog{ nullptr };
        const LootCatalog*      _pLoot{ nullptr };

        PROPERTY( RuntimeState )
        HealthStateMachine _hunter{};
        PROPERTY( RuntimeState )
        HealthStateMachine _quarry{};
        PROPERTY( RuntimeState )
        StrikeState _strike{};
        PROPERTY( RuntimeState )
        AwakeningGauge _rage{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        BeastHuntEffects _effects{};
        PROPERTY( RuntimeState )
        vector<BeastHuntAlly> _listAlly{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listHaul{};
        PROPERTY( RuntimeState )
        hashed_string _monster{};
        PROPERTY( RuntimeState )
        float2 _hunterPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _quarryPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _quarryFacing{ -1.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _rivalPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _trapPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _tailPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _heavyPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _wireStart{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _wireEnd{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        vector<int32> _listElementAmmo{};
        PROPERTY( RuntimeState )
        vector<float32> _listGauge{};
        PROPERTY( RuntimeState )
        vector<int32> _listElementProcCount{}; ///< 속성마다 효과가 난 횟수
        PROPERTY( RuntimeState )
        vector<hashed_string> _listLootedWater{}; ///< 건진 웅덩이
        PROPERTY( RuntimeState )
        hashed_string _water{}; ///< 잠수한 웅덩이
        PROPERTY( RuntimeState )
        Countdown _glide{};
        PROPERTY( RuntimeState )
        Countdown _breath{};
        PROPERTY( RuntimeState )
        int32 _glideCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _diveCount{ 0 };
        PROPERTY( RuntimeState )
        bool _bDiving{ false };
        PROPERTY( RuntimeState )
        Countdown _scan{};
        PROPERTY( RuntimeState )
        Countdown _scanCooldown{};
        PROPERTY( RuntimeState )
        Countdown _burn{};
        PROPERTY( RuntimeState )
        Countdown _slow{};
        PROPERTY( RuntimeState )
        Countdown _stun{};
        PROPERTY( RuntimeState )
        float32 _burnDamage{ 0.0f }; ///< 초당
        PROPERTY( RuntimeState )
        float32 _slowScale{ 0.0f }; ///< 늦추는 비율
        PROPERTY( RuntimeState )
        int32 _element{ 0 };
        PROPERTY( RuntimeState )
        int32 _heavyAmmo{ 0 };
        PROPERTY( RuntimeState )
        int32 _heavyShots{ 0 };
        PROPERTY( RuntimeState )
        int32 _wires{ 0 };
        PROPERTY( RuntimeState )
        int32 _wireTriggers{ 0 };
        PROPERTY( RuntimeState )
        int32 _scanCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _elementProcs{ 0 };
        PROPERTY( RuntimeState )
        int32 _patrolCursor{ 0 };
        PROPERTY( RuntimeState )
        BeastHuntTripwireState _tripwireState{ BeastHuntTripwireState::None };
        PROPERTY( RuntimeState )
        bool _bAlerted{ false };
        PROPERTY( RuntimeState )
        bool _bHeavyDropped{ false };
        PROPERTY( RuntimeState )
        bool _bSwingHeavy{ false };
        PROPERTY( RuntimeState )
        Countdown _actionTimer{};
        PROPERTY( RuntimeState )
        Countdown _windup{};
        PROPERTY( RuntimeState )
        Countdown _interval{};
        PROPERTY( RuntimeState )
        Countdown _moodTimer{}; ///< 함정 · 영역 다툼 · 흔들기
        PROPERTY( RuntimeState )
        Countdown _rivalDelay{};
        PROPERTY( RuntimeState )
        Countdown _carveTimer{};
        PROPERTY( RuntimeState )
        float32 _mountValue{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _mealLeft{};
        PROPERTY( RuntimeState )
        int32 _weapon{ 0 };
        PROPERTY( RuntimeState )
        int32 _loadout{ 0 };
        PROPERTY( RuntimeState )
        int32 _meal{ 0 };
        PROPERTY( RuntimeState )
        int32 _season{ 0 };
        PROPERTY( RuntimeState )
        int32 _combo{ 0 };
        PROPERTY( RuntimeState )
        int32 _attackCursor{ 0 };
        PROPERTY( RuntimeState )
        int32 _mountProgress{ 0 };
        PROPERTY( RuntimeState )
        int32 _sharpness{ 0 };
        PROPERTY( RuntimeState )
        float32 _sharpnessSaved{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _ammo{ 0 };
        PROPERTY( RuntimeState )
        int32 _reserve{ 0 };
        PROPERTY( RuntimeState )
        int32 _potions{ 0 };
        PROPERTY( RuntimeState )
        int32 _traps{ 0 };
        PROPERTY( RuntimeState )
        int32 _tranqBombs{ 0 };
        PROPERTY( RuntimeState )
        int32 _tranqHits{ 0 };
        PROPERTY( RuntimeState )
        int32 _faints{ 0 };
        PROPERTY( RuntimeState )
        int32 _bounces{ 0 };
        PROPERTY( RuntimeState )
        int32 _sharpenCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _reloadCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _topples{ 0 };
        PROPERTY( RuntimeState )
        int32 _trapCatches{ 0 };
        PROPERTY( RuntimeState )
        int32 _turfWars{ 0 };
        PROPERTY( RuntimeState )
        int32 _flees{ 0 };
        PROPERTY( RuntimeState )
        int32 _sleeps{ 0 };
        PROPERTY( RuntimeState )
        int32 _rageCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _woundBursts{ 0 };
        PROPERTY( RuntimeState )
        int32 _carveCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _corpseCarves{ 0 };
        PROPERTY( RuntimeState )
        BeastHuntMoveType _swing{ BeastHuntMoveType::Combo };
        PROPERTY( RuntimeState )
        bool _bFocusing{ false };
        PROPERTY( RuntimeState )
        bool _bMealActive{ false };
        PROPERTY( RuntimeState )
        bool _bSwingLanded{ false }; ///< 앞동작이 끝나 판정을 냈다(남은 것은 뒷동작)
        PROPERTY( RuntimeState )
        bool _bRivalPresent{ false };
        PROPERTY( RuntimeState )
        bool _bRivalDone{ false };
        PROPERTY( RuntimeState )
        bool _bTrapPlaced{ false };
        PROPERTY( RuntimeState )
        bool _bFled{ false };
        PROPERTY( RuntimeState )
        bool _bPacified{ false };
        PROPERTY( RuntimeState )
        BeastHuntPhase _stage{ BeastHuntPhase::Hunt };
        PROPERTY( RuntimeState )
        BeastHuntMonsterState _mood{ BeastHuntMonsterState::Fight };
        PROPERTY( RuntimeState )
        BeastHuntAction _action{ BeastHuntAction::None };
    };
} // namespace sw
