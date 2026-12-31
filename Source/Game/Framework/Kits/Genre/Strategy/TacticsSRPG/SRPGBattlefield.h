/**
 * @file SRPGBattlefield.h
 * @brief 택틱스 SRPG 의 전장을 담습니다. 격자 지형, 유닛 배치, 팀(아군, 적, 제3세력), 페이즈 또는 개별 행동 순, 이동 범위(ZOC), 무기 사용 조건,
 *        MAP 병기 범위, HP, EN, 탄수, 기력, 이동 회피, 경험치, 개발을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"
#include "Game/Framework/Runtime/Gameplay/Match/TurnOrder.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class GridReachability;
    struct SRPGCombatResult;

    // 팀은 판의 int32 팀 번호다(`TeamAttitude.h` 의 `kPlayerTeam` · `kEnemyTeam`). 다른 팀끼리는 모두 적이라(`TeamAttitudeInfo::isHostileTeam`) 제3세력은 양쪽 모두와 싸운다.
    static constexpr int32 kSRPGThirdTeam = 2;
    static constexpr int32 kSRPGTeamCount = 3;

    /** @brief 무기를 지금 쓸 수 있는지에 대한 결과입니다. */
    ENUM()
    enum class SRPGWeaponStatus : uint8
    {
        Ok = 0,
        InvalidWeapon,
        NotEnoughEnergy,
        NoAmmo,
        LowMorale,
        NotAfterMove, ///< 이동한 뒤에는 쓸 수 없는 무기이다
        CannotAct,    ///< 그 유닛의 차례가 아니거나 이미 공격했다
        OutOfRange,
        InvalidTarget,
    };

    /** @brief `SRPGEvent` 의 종류입니다(`SRPGEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class SRPGEventType : uint8
    {
        PhaseStarted = 0, ///< `_team` 이 시작한 페이즈이다. 턴은 `getTurn` 이 말한다
        UnitTurnStarted,  ///< 개별 행동 순에서 `_unit` 의 차례가 시작되었다
        Moved,            ///< `_unit` 이 움직였고 `_value` 는 걸은 셀 수이다
        Hit,              ///< `_unit` 이 `_other` 를 맞혔고 `_value` 는 피해이다
        Missed,           ///< `_unit` 이 `_other` 를 놓쳤다
        Destroyed,        ///< `_unit` 이 `_other` 에게 격파되었다(`_other` 는 -1 일 수 있다)
        PilotLevelUp,     ///< `_unit` 의 파일럿이 올랐고 `_value` 는 새 레벨이다
        UnitLevelUp,      ///< `_unit` 의 기체가 올랐고 `_value` 는 새 기체 레벨이다
        Developed,        ///< `_unit` 이 개발되었다
        Shoved,           ///< `_unit` 이 `_other` 를 한 칸 밀었다
        Fell,             ///< `_unit` 이 밀려 떨어졌고 `_value` 는 낙하 피해이다
        Burned,           ///< `_unit` 이 불타는 칸에서 `_value` 피해를 입었다
        ExtraAction,      ///< `_unit` 이 격파로 추가 행동을 얻었고 `_value` 는 이번 차례에 얻은 수이다
        MoraleTier,       ///< `_unit` 의 사기 단계가 `_value` 로 바뀌었다(0 은 단계 없음)
        Supported,        ///< 지원 유닛 `_unit` 이 이웃한 아군 `_other` 를 고치고 채웠으며 `_value` 는 고친 HP 이다
        Count,
    };

    /** @brief 전장의 이벤트입니다. */
    struct SRPGEvent
    {
        using Type = SRPGEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `SRPGEventType` 이다

        optional<int32> _unit{};
        optional<int32> _other{};
        int32           _value{ 0 };
        Type            _type{ Type::PhaseStarted };
        int32           _team{ kPlayerTeam };
    };

    /** @brief 한 번의 타격 예측입니다. 쏘는 쪽이 -1 이면 없는 타격입니다. */
    struct SRPGStrikePreview
    {
        int32 _attacker{ constant::InvalidIndex::kInt32 };
        int32 _weapon{ constant::InvalidIndex::kInt32 };
        int32 _defender{ constant::InvalidIndex::kInt32 }; ///< 실제로 맞는 쪽이다(지원 방어이면 대신 맞는 아군)
        int32 _hit{ 0 };                                   ///< 명중률(0..100)
        int32 _crit{ 0 };                                  ///< 크리티컬 확률(0..100)
        int32 _damage{ 0 };                                ///< 크리티컬이 아닐 때의 피해
        int32 _critDamage{ 0 };

        bool isValid() const { return _attacker >= 0; }
    };

    /**
     * @class SRPGBattlefield
     * @brief 엔진 없이 도는 전장 상태입니다. 전투 계산은 이 클래스의 `compute*` · `execute*`(결과 형식은 `SRPGCombatResult.h`), 적 AI 는 `SRPGCommanderAI`, 승패는 `SRPGMissionRule` 이 이 클래스를 사용해 처리합니다.
     * @details 카탈로그는 전장보다 오래 살아야 한다(유닛이 정의 포인터를 보관한다). 결과는 결정적이다. 같은 시드와 같은 명령이면 같은 결과가 나온다.
     *          카탈로그 없는 전장은 형식으로 없다: 기본 생성자가 없고, 리플렉션이 만들지 않는다(`Abstract`).
     */
    REFLECT( Abstract )
    class SW_KIT_API SRPGBattlefield
    {
    public:
        /** @brief 공격 전에 보여 주는 예측입니다. */
        struct Forecast
        {
            vector<SRPGStrikePreview> _listSync{}; ///< 동기 공격이다(켜져 있을 때만 채운다)
            SRPGStrikePreview         _attack{};
            SRPGStrikePreview         _supportAttack{};
            SRPGStrikePreview         _counter{}; ///< 방어자가 살아남을 때의 반격이다
            int32                     _defender{ constant::InvalidIndex::kInt32 };
            optional<int32>           _supportDefender{}; ///< 대신 맞는 아군이다(없으면 비어 있다)
            SRPGWeaponStatus          _status{ SRPGWeaponStatus::InvalidTarget };
        };

        /** @brief 전장의 유닛 하나입니다. 번호는 `addUnit` 이 반환한 슬롯이며, 격파되어도 슬롯은 남습니다. */
        REFLECT( DevReflect )
        struct Unit
        {
            REFLECT_BODY( DevReflect );
            vector<const SRPGWeaponDef*> _listWeapon{}; ///< 기체 정의의 무기 순서를 따른다
            vector<int32>                _listAmmo{};   ///< 무기마다 남은 탄이다(탄 없는 무기는 0)
            LevelProgress                _pilotLevel{};
            LevelProgress                _unitLevel{}; ///< 기체 레벨이다(개발 조건에 쓴다)
            const SRPGUnitDef*           _pDef{ nullptr };
            const SRPGPilotDef*          _pPilot{ nullptr };
            int2                         _cell{};
            int32                        _hp{ 0 };
            int32                        _en{ 0 };
            int32                        _morale{ 100 };
            int32                        _dodge{ 0 };                                    ///< 이동 회피로 쌓인 값
            int32                        _rosterIndex{ constant::InvalidIndex::kInt32 }; ///< 캠페인 명단의 슬롯이다(없으면 -1)
            int32                        _team{ kPlayerTeam };
            int32                        _extraActions{ 0 }; ///< 이번 차례에 격파로 얻은 추가 행동 수(`SRPGRules::_extraActionLimit` 까지)
            uint8                        _bAlive{ SW_TRUE };
            uint8                        _bMoved{ SW_FALSE };
            uint8                        _bAttacked{ SW_FALSE };
            uint8                        _bActed{ SW_FALSE };
            uint8                        _bCommander{ SW_FALSE };
            uint8                        _bSupportUsed{ SW_FALSE };      ///< 이번 차례에 지원 공격이나 지원 방어를 했다
            uint8                        _bShoveUsed{ SW_FALSE };        ///< 이번 차례에 밀치기(보조 행동)를 했다
            uint8                        _bExtraActionReady{ SW_FALSE }; ///< 방금 추가 행동을 얻었다. 그 공격을 맺는 `endUnitAction` 한 번이 차례를 넘기지 않고 이 표시를 쓴다

            int32 computeStat( int32 SRPGPilotStats::* pStat ) const { return _pPilot != nullptr ? _pPilot->computeStat( pStat, _pilotLevel.getLevel() ) : 0; }
        };

        REFLECT_BODY();

        /** @brief 크기 · 기본 지형(@p catalog 의 것) · 시드로 전장을 엽니다. 모르는 지형은 부르는 쪽이 찾을 때 거절합니다. 규칙 수치는 @p catalog 의 `<Rules>` 에서만 받는다(감사 K-4). */
        SRPGBattlefield( const SRPGCatalog& catalog, int32 width, int32 height, const SRPGTerrainDef& defaultTerrain, uint32 seed );

        /** @brief 사각형(양 끝 포함)을 한 지형으로 칠하고, 칠한 셀 수를 반환합니다. */
        int32 fillTerrain( const int2& fromCell, const int2& toCell, const hashed_string& terrainID );
        /** @brief 유닛을 놓습니다. 모르는 기체나 파일럿이거나, 격자 밖이거나, 이미 유닛이 선 셀이거나, 못 들어가는 지형이면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addUnit( const hashed_string& unitID, const hashed_string& pilotID, int32 team, const int2& cell, int32 pilotLevel = 1 );
        void                          setCommander( int32 unitIndex, bool bCommander );
        /** @brief 1턴을 시작합니다(유닛을 모두 놓은 뒤에 호출). */
        void startBattle();
        /**
         * @brief 전투 동안 공유 땅을 빌립니다. 전장 전체(막힘 아님)를 한 번에 얻으며, 전장 셀 (0, 0) 이 땅 셀 @p origin 에 해당합니다. 전투가 끝나면 `releaseLand` 로 반납합니다.
         * @return 그 위치에 남의 땅이 있으면 false 이며 땅을 묶지 않는다(전장은 단독으로 동작한다).
         */
        [[nodiscard]] bool claimLand( LandRegistry& land, const int2& origin );
        /** @brief 빌린 전장 땅을 반납하고 바인딩을 해제합니다(전투가 끝났을 때). */
        void releaseLand();

        // --- 차례 ---
        bool canAct( int32 unitIndex ) const;
        /**
         * @brief 유닛의 행동을 끝냅니다. 페이즈의 모든 유닛이 끝났으면 다음 페이즈(또는 다음 유닛)로 넘깁니다.
         * @details 방금 격파로 추가 행동을 얻은 유닛(`Unit::_bExtraActionReady`)은 이 호출 한 번이 차례를 넘기지 않는다 — 공격 뒤에 행동을 끝내는 호출자(디렉터 · AI)가 규칙을 다시 묻지 않는다.
         */
        void endUnitAction( int32 unitIndex );
        /** @brief 지금 페이즈를 통째로 끝냅니다(남은 유닛은 대기). 개별 행동 순이면 지금 유닛만 끝냅니다. */
        void  endPhase();
        int32 getPhaseTeam() const { return _phaseTeam; }
        int32 getTurn() const { return _turn; }
        /** @brief 개별 행동 순에서 지금 차례인 유닛을 반환합니다(페이즈 방식이면 -1). */
        int32 getActiveUnit() const { return _activeUnit; }

        /** @brief 이동 범위를 구합니다. 적이 선 셀은 막히고, 아군이 선 셀은 지나갈 수 있지만 멈출 수는 없습니다. ZOC 가 켜져 있으면 적과 이웃한 셀에서 더 나아가지 못합니다. */
        void computeMoveRange( int32 unitIndex, GridReachability& outReach ) const;
        /** @brief 유닛을 이동합니다(차례이고, 아직 움직이지 않았고, 범위 안이어야 함). 걸은 셀 수만큼 이동 회피가 쌓입니다. */
        [[nodiscard]] bool moveUnit( int32 unitIndex, const int2& cell );
        /**
         * @brief 이웃한 유닛을 반대쪽으로 한 칸 밉니다(발더스 게이트 3 의 밀치기 — 보조 행동이라 행동을 끝내지 않고 차례당 한 번).
         * @details 자기보다 큰 유닛은 밀지 못한다. 갈 칸이 격자 밖 · 점유 · 진입 불가 · 더 높으면 아무것도 쓰지 않고 false 다. 낮은 칸으로 떨어지면 낙하 피해를 받는다(비행은 받지 않는다).
         */
        [[nodiscard]] bool shoveUnit( int32 unitIndex, int32 targetIndex );

        // --- 지형 높이 · 표면 ---
        /** @brief 그 셀의 높이 단입니다. 격자 밖은 0 입니다. */
        int32 computeHeight( const int2& cell ) const;
        bool  isBurning( const int2& cell ) const;
        int32 countBurningCells() const;

        /** @brief 위협 범위("빨간 칸")를 모읍니다. 이동 후 쓸 수 있는 무기는 갈 수 있는 모든 셀에서, 나머지는 지금 셀에서 닿는 셀을 기준으로 합니다. */
        void collectThreatCells( int32 unitIndex, vector<int2>& outListCell ) const;

        // --- 무기 ---
        const SRPGWeaponDef* findWeapon( const Unit& unit, int32 weaponIndex ) const;
        /** @brief EN, 탄, 기력, 이동 후 사용 조건을 확인합니다(차례와 사거리는 보지 않습니다). */
        SRPGWeaponStatus computeWeaponStatus( const Unit& unit, int32 weaponIndex, bool bAfterMove ) const;
        /** @brief EN 과 탄을 소모합니다. */
        void consumeWeapon( int32 unitIndex, int32 weaponIndex );

        // --- 상태 변화(전투 계산이 호출한다) ---
        /** @brief 피해를 줍니다. 격파하면 true 를 반환하고, 제 차례에 공격을 건 @p attackerIndex 는 추가 행동을 얻습니다(`SRPGRules::_extraActionLimit`, 반격 · 지원 · 동기 타격과 밀치기 낙하는 얻지 못한다). */
        [[nodiscard]] bool applyDamage( int32 unitIndex, int32 amount, const optional<int32> attackerIndex );
        void               addMorale( int32 unitIndex, int32 delta );
        /** @brief 파일럿과 기체에 경험치를 줍니다. */
        void addXP( int32 unitIndex, int64 amount );
        void pushEvent( const SRPGEvent& event ) { _eventBuffer.push( event ); }
        /** @brief 이벤트를 꺼내는 창구입니다. `claim` 으로 표를 받은 쪽만 꺼낼 수 있다 — 같은 월드를 붙인 화면 · 시스템이 서로의 이벤트를 가져가지 못한다. */
        NotificationPoller<SRPGEvent> makeEventPoller() { return NotificationPoller<SRPGEvent>{ _eventBuffer }; }

        /**
         * @brief 크기, 셀마다 지형 정의 id, 유닛(기체와 파일럿 id, 탄, 레벨 둘, 셀, HP, EN, 기력, 회피, 명단 슬롯, 팀, 차례 비트), 차례(`TurnOrder`), 난수,
         *        턴, 활성 유닛, 페이즈 팀을 씁니다. 정의는 id 로 저장하고 읽을 때 카탈로그에서 찾습니다.
         *        무기 목록은 기체 정의에서 다시 만들고, 설정은 `initialize` 에서 받으므로 저장하지 않습니다. 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그와 같은 크기로 지은 전장에 읽어야 합니다. 데이터가 깨졌거나 없는 정의가 있으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        // --- 개발 ---
        /** @brief 기체 레벨 조건을 채운 개발 분기를 모읍니다. 격파된 유닛은 분기가 없습니다. */
        void collectDevelopChoices( int32 unitIndex, vector<hashed_string>& outListUnitID ) const;
        /** @brief 다른 기체로 개발합니다. 파일럿과 위치는 그대로이고 기체 레벨은 1 이 되며 HP, EN, 탄이 가득 찹니다. 조건이 안 되면 false 를 반환합니다. */
        [[nodiscard]] bool upgradeUnit( int32 unitIndex, const hashed_string& targetUnitID );

        // --- 조회 ---
        /** @brief @p cell 에서 @p unit 의 가장 가까운 살아 있는 적까지의 거리입니다. 적이 없으면 -1 입니다. */
        int32 computeNearestHostileDistance( const Unit& unit, const int2& cell ) const;
        bool  isInside( const int2& cell ) const { return _topology.isInside( cell ); }
        /** @brief 그 셀에 선 살아 있는 유닛을 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findUnitAt( const int2& cell ) const;
        /** @brief 그 팀의 살아 있는 유닛 수를 반환합니다. */
        int32 countAlive( int32 team ) const;
        /** @brief 승부가 났으면(살아 있는 유닛이 있는 팀이 하나 이하) true 입니다. 그 뒤로는 페이즈 · 차례 · 턴이 넘어가지 않는다(전멸 즉시 끝 — 파이어 엠블렘 · XCOM 과 같다). */
        bool isBattleDecided() const;

        /** @brief 유닛을 고치려고 받습니다. 받는 순간 개정 번호를 올리므로 읽기만 할 때는 `findUnit` 을 씁니다. */
        Unit*                  getMutableUnit( int32 unitIndex );
        const Unit*            findUnit( int32 unitIndex ) const;
        const vector<Unit>&    getUnits() const { return _listUnit; }
        const SRPGRules&       getSettings() const { return _settings; }
        DeterministicRandom32& getRandom() { return _random; }
        int32                  getWidth() const { return _topology._width; }
        int32                  getHeight() const { return _topology._height; }
        /**
         * @brief 유닛 · 지형 · 차례가 바뀔 때마다 오르는 개정 번호입니다. 같으면 `collectThreatCells` 같은 조회의 입력이 그대로라 결과를 다시 쓸 수 있습니다.
         * @details 유닛을 고치는 길은 `getMutableUnit` 과 아래 변경 함수뿐이라 그 자리에서 올린다(읽기 전용 `getUnits` 는 올리지 않는다).
         */
        uint32 getRevision() const { return _revision; }

        static constexpr int32 kFullDamagePercent = 100; ///< 깎지 않은 피해 비율(지원 방어 · 동기 공격만 낮춘다)
        // ---- 전투 계산(결과 형식은 `SRPGCombatResult.h`). 모두 정수 계산이며 나눗셈은 버림이다 ----
        // - 공격력 = 위력 x (100 + 능력치) / 100 x 적성 / 100 x 기력 / 100. 능력치는 무기에 따라 사격, 격투, 각성 중 하나이다.
        // - 방어력 = (장갑 + 수비) x (100 + 지형 방어) / 100
        // - 피해 = max( 최소 피해, 공격력 - 방어력 ) x 비율 / 100. 비율은 지원 방어와 동기 공격에서 100 미만이고, 크리티컬이면 크리티컬 배율 / 100 을 곱한다.
        // - 명중 = ( 기본 + 무기 명중 + 반응 차 + 크기 차 x 크기 단계 - 지형 회피 - 운동성 - 이동 회피 + 사기 단계 명중 ) x 적성 / 100 이며 0..100 으로 자른다.
        // - 크리티컬 = 기본 + 무기 크리티컬 + max( 0, 각성 차 ) / 2 + 사기 단계 크리티컬이며 0..100 으로 자른다. 사기 단계는 공격자의 기력이 닿은 가장 높은 단계(`SRPGRules::countMoraleTier`)다.
        // 실제 전투 순서는 주 공격, 동기 공격, 지원 공격, 반격(방어자가 살아 있을 때)이다. 판정 순서가 항상 같으므로 같은 시드이면 같은 결과가 나온다.
        /** @brief 한 번의 타격을 예측합니다(사거리와 차례는 보지 않습니다). @p damagePercent 는 피해 비율입니다. */
        SRPGStrikePreview computeStrike( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                         const int2& defenderCell, int32 damagePercent = kFullDamagePercent ) const;
        /** @brief @p attackerCell 로 옮겼다고 가정하고 예측합니다(AI 와 이동 전 미리 보기용). */
        SRPGWeaponStatus computeForecastFrom( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                              bool bAfterMove, Forecast& outForecast ) const;

        /** @brief 공격합니다. 실패하면 상태만 담고 아무것도 바꾸지 않습니다. 행동 끝내기(`endUnitAction`)는 호출하는 쪽이 합니다. */
        SRPGWeaponStatus executeAttack( int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, SRPGCombatResult& outResult );
        /** @brief MAP 병기를 씁니다. 범위 안의 적(@p bFriendlyFire 면 아군도)마다 한 번씩 타격하며 반격과 지원은 없습니다. 맞을 유닛이 없으면 `InvalidTarget` 입니다. */
        SRPGWeaponStatus executeMapAttack( int32 attackerIndex, int32 weaponIndex, const int2& aimCell, bool bFriendlyFire, SRPGCombatResult& outResult );

    private:
        void startPhase( int32 team );
        /** @brief 턴이 오를 때 불타는 칸의 유닛에 피해를 주고 원소 격자를 한 스텝 진행합니다. */
        void stepSurfaces();
        /** @brief 무기의 원소를 셀들의 표면에 가합니다. 원소 없는 무기면 아무것도 하지 않습니다. */
        void applyElement( const SRPGWeaponDef& weapon, const vector<int2>& listCell );
        void advancePhase();
        /** @brief 공격 중인 유닛이 격파했을 때 이동 · 공격을 다시 열어 줍니다(차례당 `_extraActionLimit` 번까지). */
        void grantExtraAction( int32 unitIndex );
        /** @brief 차례가 시작된 유닛이 지원 유닛이면(`SRPGUnitDef::_supportRepair` · `_supportSupply`) 이웃한 아군의 HP · EN 을 정의의 상한까지 채웁니다. */
        void applyUnitSupport( int32 unitIndex );
        void activateNextUnit();
        void resetUnitTurn( Unit& unit );
        void refillUnit( Unit& unit );
        bool isPhaseFinished() const;
        // --- 이동 ---
        /** @brief 유닛이 그 셀에 들어가는 비용을 반환합니다(지형, 이동 타입, 적성 반영). 들어갈 수 없으면 -1 이며, 다른 유닛은 고려하지 않습니다. */
        int32 computeTerrainCost( const Unit& unit, const int2& cell ) const;
        /** @brief 표면 원소 표에서 "불타는 중" 상태의 번호입니다. 표면 격자가 없거나 표에 그 상태가 없으면 없습니다. */
        optional<int32> findBurningStatus() const;
        [[nodiscard]] FUNCTION( TestCallable )
        bool setTerrain( const int2& cell, const hashed_string& terrainID );
        /**
         * @brief MAP 병기가 덮는 셀을 모읍니다(격자 밖은 뺍니다). `Self` 는 @p aimCell 쪽으로 패턴을 돌리고, `Target` 은 @p aimCell 이 사거리 안이어야 합니다.
         * @return 겨눌 수 없으면 false 를 반환한다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool collectMapCells( int32 unitIndex, int32 weaponIndex, const int2& aimCell, vector<int2>& outListCell ) const;
        FUNCTION( TestCallable )
        const SRPGTerrainDef* findTerrainAt( const int2& cell ) const;
        /** @brief 유닛이 그 셀에서 쓰는 적성(%)을 반환합니다. */
        FUNCTION( TestCallable )
        int32 computeAptitude( const Unit& unit, const int2& cell ) const;
        /** @brief 지금 위치에서의 예측을 계산합니다. */
        FUNCTION( TestCallable )
        SRPGWeaponStatus computeForecast( int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, Forecast& outForecast ) const;
        /** @brief 방어자가 @p attackerCell 의 공격자에게 반격할 무기(기대 피해가 가장 큰 것)를 반환합니다. 없으면 비어 있습니다. */
        FUNCTION( TestCallable )
        optional<int32> findCounterWeapon( int32 defenderIndex, int32 attackerIndex, const int2& attackerCell ) const;

    private:
        PROPERTY( CustomSave )
        vector<const SRPGTerrainDef*> _listTerrain; ///< 셀마다의 지형이다
        PROPERTY( CustomSave )
        vector<Unit> _listUnit;
        PROPERTY( NoSave )
        NotificationBuffer<SRPGEvent> _eventBuffer;
        PROPERTY( NoSave )
        mutable GridSearchScratch _cellMarks; ///< `collectThreatCells` 가 "한 셀은 한 번만" 처리하려고 쓰는 표시이다
        PROPERTY( NoSave )
        SRPGRules          _settings;
        const SRPGCatalog* _pCatalog;
        PROPERTY( CustomSave )
        optional<ElementGrid> _surfaces; ///< 표면 원소 격자. 원소 표가 없는 카탈로그는 비어 있다
        PROPERTY( CustomSave )
        GridTopology _topology; ///< 설정 값 — 읽기는 같은 크기인지만 본다(io.expect)
        PROPERTY( NoSave )
        LandBinding _land; ///< 전투 동안 빌린 공유 땅(없으면 단독 동작)
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _turn{ 0 };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _activeUnit{ constant::InvalidIndex::kInt32 };
        PROPERTY( RuntimeState, Min = 0, Max = 2 )
        int32 _phaseTeam{ kPlayerTeam };
        PROPERTY( RuntimeState )
        TurnOrder _turnOrder{};
        PROPERTY( NoSave )
        uint32 _revision{ 0 }; ///< `getRevision`. 저장하지 않는다(읽은 뒤에도 올라 캐시가 다시 구한다)
    };
} // namespace sw
