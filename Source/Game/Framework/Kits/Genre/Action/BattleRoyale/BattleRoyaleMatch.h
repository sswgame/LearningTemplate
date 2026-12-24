/**
 * @file BattleRoyaleMatch.h
 * @brief 배틀로얄 한 판을 진행합니다. 팀과 순위(기반 MatchState: 부활 없음, 마지막 팀 승리), 기절(기반 HealthStateMachine), 팀원 부활 진행(기반 InteractionProgress),
 *        팀 전원 기절 시 전멸 처리, 자기장 피해, 보급 상자, 남은 인원과 킬 피드 알림을 다룹니다.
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
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleLoadout.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleLootSpot.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionProgress.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BattleRoyaleStepTag;
    /** @brief 배틀로얄 판의 고정 걸음 수입니다(`BattleRoyaleMatch::kFixedStep`). */
    using BattleRoyaleStep = StepCount<BattleRoyaleStepTag>;

    class Archive;
    class BattleRoyaleCatalog;
    class ItemCatalog;
    class LootCatalog;

    /** @brief 한 사람입니다. 번호는 `MatchState` 참가자 번호와 같습니다. */
    struct BattleRoyalePlayer
    {
        HealthStateMachine  _healthMachine{};
        InteractionProgress _revive{}; ///< 이 사람을 살리는 진행(팀원이 붙는다)
        BattleRoyaleLoadout _loadout;
        Inventory           _inventory; ///< 슬롯 수와 무게 한도가 장비(`_loadout`)에서 나오므로 장비 뒤에 선언한다
        float2              _position{};
        int32               _team{ constant::invalid_index::kInt32 };
        int32               _kills{ 0 };
        int32               _knocks{ 0 };                                       ///< 기절시킨 수
        int32               _downedBy{ constant::invalid_index::kInt32 };       ///< 기절시킨 사람(출혈사와 전멸 처치의 귀속 대상). 상태 바이트 칸이라 없으면 -1 이다
        int32               _revivingTarget{ constant::invalid_index::kInt32 }; ///< 지금 살리고 있는 팀원

        BattleRoyalePlayer( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog );

        bool isAlive() const { return _healthMachine.isAlive(); }
        /** @brief 기절시킨 사람입니다. 환경이 기절시켰거나 기절하지 않았으면 없음입니다. */
        optional<int32> findDownedBy() const { return _downedBy >= 0 ? optional<int32>( _downedBy ) : nullopt; }
        bool            isDowned() const { return _healthMachine.isDowned(); }
        bool            isDead() const { return _healthMachine.isDead(); }
    };
} // namespace sw

namespace sw
{
    /** @brief 떨어진 보급 상자 하나입니다. */
    REFLECT()
    struct BattleRoyaleSupplyDrop
    {
        REFLECT_BODY();

        PROPERTY()
        vector<BattleRoyaleGroundItem> _listItem{};
        PROPERTY()
        float2 _position{};
    };
} // namespace sw

namespace sw
{
    /** @brief `BattleRoyaleEvent` 의 종류입니다(`BattleRoyaleEvent::Kind`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class BattleRoyaleEventKind : uint8
    {
        PlayerDowned = 0,  ///< _player 가 _other 에게 기절당했다(킬 피드 "knocked")
        PlayerKilled,      ///< _player 가 _other 에게 죽었다(_other 가 없으면 자기장이나 환경). _value 는 남은 인원
        ReviveStarted,     ///< _other 가 기절한 _player 를 살리기 시작했다
        ReviveInterrupted, ///< 맞아서 끊겼다
        PlayerRevived,     ///< _other 가 _player 를 살렸다
        ArmorBroken,       ///< _player 의 방어구가 부서졌다(_value 는 BattleRoyaleHitZone)
        TeamEliminated,    ///< _team 이 전멸했다. _value 는 순위
        SupplyDropLanded,  ///< _value 는 보급 상자 번호, _position 은 착지 위치
        MatchEnded,        ///< _team 이 이긴 팀(없으면 무승부)
        Count
    };

    /** @brief 판에서 생긴 일(킬 피드, 화면 알림)입니다. */
    struct BattleRoyaleEvent
    {
        using Kind = BattleRoyaleEventKind; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `BattleRoyaleEventKind` 이다
        float2          _position{};
        optional<int32> _player{};
        optional<int32> _other{};
        optional<int32> _team{};
        int32           _value{ 0 };
        Kind            _kind{ Kind::PlayerDowned };
    };
} // namespace sw

namespace sw
{
    /**
     * @class BattleRoyaleMatch
     * @brief 판의 규칙만 돌립니다. 몸, 총알, 화면은 게임이 처리하고, 맞은 피해와 위치를 이 클래스에 알려 줍니다. 카탈로그 세 개는 빌려 씁니다.
     * @details 고정 걸음(`kFixedStep`)마다 자기장, 원 밖 피해(방어구 무시, 귀속 없음), 체력(출혈), 부활 진행, 보급 상자 순서로 처리한다.
     *          - 피해는 방어구(맞은 부위), `HealthStateMachine` 순서로 들어간다. 체력이 0이면 기절하고, 팀에 서 있는 사람이 없으면 기절한 팀원이 모두 죽는다(팀 전멸).
     *          - 부활은 팀원이 `beginRevive` 로 붙는 `InteractionProgress` 다. 여럿이 붙으면 빨라지고, 모두 떠나거나 기절한 쪽이 맞으면 처음부터 다시 시작한다.
     *            살리는 동안 출혈이 멈추고, 다 차면 `HealthStateMachine` 가 살아난다.
     *          - 죽음은 `MatchState::reportKill` 로 알린다. 부활이 없어서 바로 탈락하고, 팀이 다 떨어지면 남은 팀 수에 1을 더한 값이 순위가 되며, 한 팀만 남으면 그 팀이 이긴다.
     *          - 출혈사, 전멸, 기절 뒤 자기장 사망은 기절시킨 사람의 처치로 센다.
     *          시드가 같고 같은 순서로 호출하면 같은 판이 나온다.
     */
    REFLECT( Abstract )
    class SW_KIT_API BattleRoyaleMatch
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kFixedStep = 0.1f;

        /**
         * @brief 카탈로그, 아이템, 전리품, 시드, 지형으로 빈 판을 만듭니다. 카탈로그와 지형은 빌려 쓰며 판보다 오래 살아야 합니다.
         * @details 전리품(@p pLootCatalog)은 보급 상자가 있는 판(`<SupplyDrop times>` 를 적은 카탈로그)의 것이다 — 시각을 적지 않은 판만 nullptr 을 줄 수 있다.
         *          시각을 적었는데 전리품 카탈로그나 그 표가 없거나 자기장이 맵 크기를 거절하면 오류를 남기고 없음이다.
         */
        [[nodiscard]] static optional<BattleRoyaleMatch> make( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog, const LootCatalog* pLootCatalog, uint32 seed, const IBattleRoyaleZoneQuery& terrain );
        int32                                            addTeam( const hashed_string& name );
        /** @brief 사람을 추가하고 번호를 반환합니다(`start` 전에 호출합니다). 없는 팀이거나 카탈로그의 체력 설정이 범위 밖이면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addPlayer( int32 team );
        void                          start();
        void                          update( GameSeconds frameTime );

        void setPlayerPosition( int32 player, const float2& position );
        /**
         * @brief @p attacker(−1이면 환경)가 @p victim 에게 피해를 줍니다. 방어구를 거친 뒤 체력(기절 중이면 출혈 체력)이 실제로 받은 양을 반환합니다.
         * @details 같은 팀끼리의 피해는 받지 않는다.
         */
        float32 applyDamage( int32 victim, int32 attacker, float32 damage, BattleRoyaleHitZone hitZone );
        /** @brief 서 있는 @p player 의 체력을 채우고 실제로 찬 양을 반환합니다(부스트). */
        float32 healPlayer( int32 player, float32 amount );
        /** @brief 보급 상자 하나를 @p position 에 내립니다(시각 일정 · 조명탄). 전리품 카탈로그가 없는 판이면 false 입니다. */
        [[nodiscard]] bool callSupplyDrop( const float2& position );
        /** @brief @p reviver 가 기절한 팀원 @p target 을 살리기 시작합니다. 같은 팀이고, 서 있고, 상대가 기절했고, 붙을 자리가 남아 있어야 합니다. */
        [[nodiscard]] bool beginRevive( int32 reviver, int32 target );
        /** @brief 살리기를 그만둡니다(움직였거나 떠난 경우). */
        void endRevive( int32 reviver );
        void pollEvents( vector<BattleRoyaleEvent>& outListEvent );

        const BattleRoyalePlayer* findPlayer( int32 player ) const;
        BattleRoyalePlayer*       findPlayerMutable( int32 player );
        int32                     getPlayerCount() const { return static_cast<int32>( _listPlayer.size() ); }
        /** @brief 죽지 않은 사람(기절 포함)의 수입니다. */
        int32 countRemainingPlayers() const;
        /**
         * @brief 죽은 @p viewer 가 볼 다음 사람입니다. @p after 다음 번호부터 돌며 살아 있는(기절 포함) 팀원을 고르고, 팀원이 없으면 살아 있는 아무나입니다.
         * @param after 지금 보는 사람입니다. 처음이면 `constant::invalid_index::kInt32` 입니다.
         */
        optional<int32>                       findSpectatorTarget( int32 viewer, int32 after ) const;
        const BattleRoyaleZone&               getZone() const { return _zone; }
        BattleRoyaleZone&                     getZoneMutable() { return _zone; }
        const MatchState&                     getMatchState() const { return _matchState; }
        const vector<BattleRoyaleSupplyDrop>& getSupplyDrops() const { return _listSupplyDrop; }
        /** @brief 시작한 뒤 진행 중에 지난 시간입니다(걸음 수 × `kFixedStep`). */
        float32 getTime() const { return _stepCount.getElapsed( StepSeconds{ kFixedStep } ).count(); }

        /**
         * @brief 판(`MatchState`), 자기장(`BattleRoyaleZone`), 난수, 고정 걸음 타이머, 걸음 수, 다음 보급 상자 인덱스를 씁니다. 사람마다 체력, 부활 진행(붙은 팀원과 진행량), 가방(`Inventory`),
         *        장비, 위치, 팀, 처치, 기절시킨 수, 기절시킨 사람, 살리는 대상도 쓰고, 보급 상자도 씁니다. 카탈로그 세 개와 지형은 `make` 에서 받은 것이라 싣지 않고,
         *        알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 사람은 카탈로그 설정으로 다시 만든 뒤 값을 읽습니다(`make` 로 만든 판에서 읽어야 합니다).
         *        사람 수가 판의 참가자 수와 다르거나, 없는 팀이거나, 아이템 슬롯 수가 다르거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        BattleRoyaleMatch( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog, const LootCatalog* pLootCatalog );

        /** @brief 카탈로그 설정으로 사람 하나를 만듭니다(체력, 부활, 장비, 가방). 체력 설정이 범위 밖이라 거절되면 false 입니다. */
        [[nodiscard]] bool initializePlayer( BattleRoyalePlayer& outPlayer, int32 team, int32 participant ) const;
        void               stepFixed( StepSeconds step );
        void               processHealthMachine( int32 player );
        void               handleDowned( int32 player, optional<int32> instigator );
        void               handleDeath( int32 player, optional<int32> instigator );
        void               interruptRevive( int32 target, bool bNotify );
        void               finishRevive( int32 target );
        /** @brief @p target 을 살리던 사람을 모두 풀고, 그 가운데 번호가 가장 앞인 사람을 돌려줍니다. 없으면 비어 있다. */
        optional<int32> releaseRevivers( int32 target );
        void            resolveTeamWipe( int32 team );
        void            dropSupply();
        void            collectMatchEvents();
        void            pushEvent( BattleRoyaleEvent::Kind kind, optional<int32> player, optional<int32> other, optional<int32> team, int32 value );

    private:
        PROPERTY( CustomState )
        vector<BattleRoyalePlayer> _listPlayer; ///< 읽는 중 카탈로그 설정으로 사람을 다시 만든 뒤(`initializePlayer`) 읽고, 가방(`Inventory`)은 손 본문 형식이라 손 본문이 싣는다
        // 아래 넷은 보급 상자보다 앞에 둔다. 반사 블록의 끝은 보급 상자 · 판 시각 · 다음 보급 상자다.
        PROPERTY( RuntimeState )
        MatchState _matchState{}; ///< 번호 검사 · 알림 비우기는 점수판의 `ReadValidate` 와 읽은 뒤 처리기가 한다. 사람 목록보다 먼저 읽힌다
        PROPERTY( RuntimeState )
        BattleRoyaleZone _zone{}; ///< 단계 검사 · 알림 비우기는 자기장의 `ReadValidate` 와 읽은 뒤 처리기가 한다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        FixedStepTimer _stepTimer{ kFixedStep, 1.0f };
        PROPERTY( RuntimeState )
        vector<BattleRoyaleSupplyDrop> _listSupplyDrop{};
        PROPERTY( Transient )
        NotificationBuffer<BattleRoyaleEvent> _eventBuffer;
        const BattleRoyaleCatalog*            _pCatalog;
        const ItemCatalog*                    _pItemCatalog;
        const LootCatalog*                    _pLootCatalog;
        PROPERTY( RuntimeState )
        BattleRoyaleStep _stepCount{}; ///< 진행 중에 돈 고정 걸음 수. 보급 상자 시각을 이것으로 잰다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _nextSupplyDrop{ 0 }; ///< 다음에 떨어질 보급 상자 시각의 인덱스
    };
} // namespace sw
