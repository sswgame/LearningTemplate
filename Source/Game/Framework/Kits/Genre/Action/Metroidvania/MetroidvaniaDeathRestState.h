/**
 * @file MetroidvaniaDeathRestState.h
 * @brief 2D 소울라이크의 죽음과 휴식을 다룹니다. 화톳불과 기도대(세이브, 회복, 물약 충전, 적 부활, 되살아날 위치), 죽으면 통화를 그 자리의 시체에 떨어뜨리기(되찾기 전에 또 죽으면 영구 손실),
 *        회복 물약 충전 수(쉬면 충전되고 개수와 회복량을 업그레이드할 수 있음), 적 처치(통화와 전리품), 보스 처치 플래그를 관리합니다.
 * @details 할로우 나이트의 그림자, 블라스퍼머스의 죄책감 조각, 다크 소울의 혈흔이 같은 규칙이다. 시간 개념이 없고 호출한 순서로만 바뀐다(결정적이다).
 *          전리품은 기반 `LootCatalog` 를 시드가 있는 `DeterministicRandom32` 으로 굴린다.
 *          쉬는 지점은 공통 `CheckpointState`(다시 쓸 수 있는 체크포인트 — 화톳불)에 켠다. 시체 · 적 리셋 · 물약은 소울류 규칙이라 이 키트에 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Respawn/CheckpointState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    class Archive;
    class GameFlags;
    struct DeterministicRandom32;
    class ItemStackList;
    class LootCatalog;
    class MetroidvaniaCatalog;
    class HealthStateMachine;
    class Wallet;

    /** @brief 죽음과 휴식 알림의 종류입니다. */
    ENUM()
    enum class MetroidvaniaDeathRestEventKind : uint8
    {
        Rested = 0,      ///< `_id` 는 지점
        Died,            ///< `_id` 는 되살아날 지점
        CorpseDropped,   ///< `_id` 는 방, `_amount` 는 떨어뜨린 통화
        CorpseRecovered, ///< `_amount` 는 되찾은 통화
        CurrencyLost,    ///< 시체를 되찾기 전에 또 죽어서 `_amount` 만큼 영영 사라졌다
        FlaskUsed,       ///< `_amount` 는 남은 충전 수
        EnemyKilled,     ///< `_id` 는 적 종류, `_amount` 는 얻은 통화
        BossDefeated,    ///< `_id` 는 보스 플래그
        Count
    };

    /** @brief 죽음과 휴식 알림 하나입니다. */
    struct MetroidvaniaDeathRestEvent
    {
        hashed_string                  _id{};
        int32                          _amount{ 0 };
        MetroidvaniaDeathRestEventKind _type{ MetroidvaniaDeathRestEventKind::Rested };
    };
} // namespace sw

namespace sw
{
    /** @brief 떨어뜨린 시체(그림자, 혈흔)입니다. */
    REFLECT()
    struct MetroidvaniaCorpse
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _area{};
        PROPERTY()
        float2 _position{};
        PROPERTY( Min = 0 )
        int32 _currency{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bActive{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 처치 기록 하나입니다. 놓인 위치 id 단위로 기록하므로 같은 종류도 위치마다 따로 기록합니다. */
    REFLECT()
    struct MetroidvaniaKillRecord
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _spawnID{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bBoss{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MetroidvaniaDeathRestState
     * @brief 통화, 시체, 물약, 처치 기록, 되살아날 위치를 관리합니다. 체력은 기반 `HealthStateMachine` 를 빌려 받습니다.
     * @details `Abstract`: 카탈로그 · 지갑을 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다 — 비const 참조 인자는 생성기가 못 넘긴다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MetroidvaniaDeathRestState
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 카탈로그 규칙으로 처음 상태(물약 가득, 처치 없음)를 만듭니다. 통화는 빌려 온 지갑(@p wallet)에 있는 카탈로그 통화(`MetroidvaniaRules::_currency`)입니다.
         * @details 죽으면 그 통화의 잔액을 시체로 옮기고(지갑은 0이 된다), 되찾으면 지갑으로 돌려준다. 빌린 것은 이 상태보다 오래 살아야 한다.
         *          전리품(@p pLoot)은 적의 `loot` 가 켠다 — 어느 적도 적지 않은 카탈로그만 nullptr 을 줄 수 있다. 적었는데 전리품 카탈로그나 그 표가 없으면 오류를 남기고 빈 값을 돌려준다.
         *          기본 생성자가 없고 만들기가 실패할 수 있어서 `make` 로만 만든다: 카탈로그 없는 상태가 형식으로 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<MetroidvaniaDeathRestState> make( const MetroidvaniaCatalog& catalog, Wallet& wallet, const LootCatalog* pLoot );

        /**
         * @brief 쉬는 지점에서 쉽니다. 체력을 가득 채우고(`HealthStateMachine::respawn`), 물약을 충전하고, 보스가 아닌 적을 부활시키고, 되살아날 위치를 갱신합니다.
         * @return 쉬는 지점이 아니면 아무 일도 하지 않고 false 를 반환합니다.
         */
        [[nodiscard]] bool rest( const hashed_string& siteID, HealthStateMachine& healthMachine );
        /**
         * @brief 죽습니다. 가진 통화를 그 자리에 시체로 떨어뜨리고(이미 시체가 있으면 그 통화는 영영 사라집니다), 마지막으로 쉰 위치에서 되살아납니다
         *        (체력과 물약은 가득 차고, 보스가 아닌 적은 부활합니다).
         * @return 되살아날 지점 id 입니다(쉰 적이 없으면 빈 이름).
         */
        hashed_string die( const hashed_string& areaID, const float2& position, HealthStateMachine& healthMachine );
        /** @brief 시체를 되찾습니다. 같은 방이고 `_corpseRecoverRadius` 안이어야 합니다. 되찾았으면 true 를 반환합니다. */
        [[nodiscard]] bool tryRecoverCorpse( const hashed_string& areaID, const float2& position );

        /** @brief 물약을 마십니다. 충전이 남았고 살아 있으면 회복하고 true 를 반환합니다. */
        bool drinkFlask( HealthStateMachine& healthMachine );
        /** @brief 물약 충전 수를 하나 늘립니다(상한까지). 늘었으면 true 를 반환하며, 늘어난 충전은 바로 찹니다. */
        bool upgradeFlaskCharges();
        /** @brief 물약 회복량을 한 단계 올립니다. */
        void    upgradeFlaskPotency() { ++_flaskPotencyLevel; }
        float32 computeFlaskHeal() const;

        /**
         * @brief 적을 쓰러뜨립니다. 통화를 더하고, 전리품 테이블이 있으면 굴려서 @p outDrops 에 더하며, 보스면 플래그를 켭니다.
         * @param spawnID 그 적이 놓인 위치(같은 위치는 쉬기 전까지 다시 나오지 않는다)
         * @return 얻은 통화입니다. 모르는 적이거나 이미 쓰러뜨린 위치면 −1 을 반환합니다.
         */
        int32 recordKill( const hashed_string& spawnID, const hashed_string& enemyID, GameFlags& flags, DeterministicRandom32& random, ItemStackList& outDrops );
        /** @brief 그 위치의 적이 지금 살아 있는지(처치 기록이 없는지) 반환합니다. */
        bool isSpawnAlive( const hashed_string& spawnID ) const;
        /** @brief 쌓인 알림을 꺼내 갑니다. */
        void pollEvents( vector<MetroidvaniaDeathRestEvent>& outListEvent );

        int32                     getFlaskCharges() const { return _flaskCharges; }
        int32                     getFlaskMaxCharges() const { return _flaskMaxCharges; }
        const MetroidvaniaCorpse& getCorpse() const { return _corpse; }
        /** @brief 되살아날 지점(마지막으로 쉰 곳)입니다. 쉰 적이 없으면 빈 이름입니다. */
        hashed_string                         getRespawnSite() const;
        const CheckpointState&                getCheckpoints() const { return _checkpoints; }
        int32                                 getLostCurrency() const { return _lostCurrency; }
        const vector<MetroidvaniaKillRecord>& getKills() const { return _listKill; }

        /**
         * @brief 처치 기록, 시체, 되살아날 지점, 잃은 통화, 물약(충전, 최대, 회복 단계)을 씁니다. 통화 잔액은 빌려 온 지갑의 것이고 카탈로그는 만들 때 받은 것이라
         *        싣지 않으며, 알림은 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 쉬는 지점이 아닌 되살아날 지점, 겹친 처치 위치, 깨진 시체 위치이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MetroidvaniaDeathRestState( const MetroidvaniaCatalog& catalog, Wallet& wallet, const LootCatalog* pLoot );

        void          refreshWorld( HealthStateMachine& healthMachine );
        void          pushEvent( MetroidvaniaDeathRestEventKind type, const hashed_string& id, int32 amount );
        hashed_string getCurrencyName() const;

    private:
        const MetroidvaniaCatalog* _pCatalog;
        PROPERTY( RuntimeState )
        vector<MetroidvaniaKillRecord> _listKill{};
        PROPERTY( Transient )
        NotificationBuffer<MetroidvaniaDeathRestEvent> _eventBuffer;
        PROPERTY( RuntimeState )
        MetroidvaniaCorpse _corpse{};
        PROPERTY( RuntimeState )
        CheckpointState    _checkpoints{}; ///< 쉰 지점들(다시 쓸 수 있음)과 지금 되살아날 지점
        Wallet*            _pWallet;       ///< 빌려 온 지갑(늘 있다)
        const LootCatalog* _pLoot;         ///< 빌려 온 전리품(적이 `loot` 를 적은 카탈로그면 늘 있다)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _lostCurrency{ 0 }; ///< 영영 잃은 통화의 합(통계)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _flaskCharges{ 0 };
        PROPERTY( RuntimeState )
        int32 _flaskMaxCharges{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _flaskPotencyLevel{ 0 };
    };
} // namespace sw
