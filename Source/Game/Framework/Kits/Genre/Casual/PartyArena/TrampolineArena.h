/**
 * @file TrampolineArena.h
 * @brief 트램펄린 아레나(바이킹 온 트램펄린 류)를 구현합니다. 둥근 트램펄린 위에서 튕기며 공중 공격과 내려찍기로 상대를 밀어 떨어뜨리면 점수를 얻습니다.
 * @details 키트 자체의 2.5D 물리를 쓴다. 수평은 XZ 이고 높이는 Y(트램펄린 면이 0)이다. 옆에서 보는 2D 게임은 Z 를 0 으로 두면 된다.
 *
 *          튕김: 면에 닿으면 잠깐(`_contactTime`) 눌려 있다가 튀어 오른다. 닿는 순간을 목표로 점프 입력을 기반 `TimingJudge` 로 판정해 창 안이면
 *          콤보가 하나 오르고, 튀는 높이는 `_baseBounceHeight + 콤보 x _comboHeightStep` 이다(콤보는 `_maxCombo` 에서 멈춘다).
 *          미리 누른 입력(닿기 전 창 안)도, 눌려 있는 동안의 입력(닿은 뒤 창 안)도 받는다. 창을 놓치면 콤보가 0 으로 돌아간다.
 *          공중 공격은 그 방향으로 짧게 돌진하고 닿은 상대를 밀어낸다. 내려찍기는 곧장 떨어져 닿는 위치 둘레를 밀어내고 콤보를 끊는다.
 *          트램펄린 밖에 떨어지면 탈락(링 아웃)이고, 최근 `_creditSpan` 안에 민 사람이 점수를 받는다(기반 `MatchState` 의 처치, 도움, 부활 대기를 쓴다).
 *          고정 걸음과 시드 난수(아이템)를 쓰므로 같은 입력이면 같은 판이 나온다(락스텝이며 입력은 `writeInput` 과 `readInput` 으로 주고받는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawnState.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TrampolineStepTag;
    /** @brief 트램펄린 아레나의 고정 걸음 수입니다. 닿은 · 누른 · 맞은 걸음을 같은 시계로 견준다. */
    using TrampolineStepCount = StepCount<TrampolineStepTag>;

    class Archive;
    class BitReader;
    class BitWriter;
    class ItemCatalog;
    struct ItemDef;

    /**
     * @brief 아레나 수치입니다. 거리 단위는 m, 시간 단위는 초입니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `TrampolineArena::initialize` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     */
    REFLECT()
    struct SW_KIT_API TrampolineRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 0.001, Max = 1.0 )
        float32 _step{ constant::time::kDefaultFixedStepSeconds };
        PROPERTY( Min = 1.0 )
        float32 _arenaRadius{ 8.0f };
        PROPERTY( Min = 0.1 )
        float32 _gravity{ 30.0f };
        PROPERTY( Min = 0.0 )
        float32 _baseBounceHeight{ 2.0f };
        PROPERTY( Min = 0.0 )
        float32 _comboHeightStep{ 0.75f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _contactTime{ Duration::fromSeconds( 0.12 ) }; ///< 면에 눌려 있는 시간이다. 늦은 판정 창은 이보다 길 수 없다
        PROPERTY( Min = 0.001, Max = 1.0, Tooltip = "A bounce pressed this close to the landing is Perfect", Units = s )
        Duration _perfectWindow{ Duration::fromSeconds( 0.05 ) };
        PROPERTY( Min = 0.001, Max = 1.0, Tooltip = "A bounce pressed this close to the landing is Good - not narrower than the Perfect window", Units = s )
        Duration _goodWindow{ Duration::fromSeconds( 0.1 ) };
        PROPERTY( Min = 0.0 )
        float32 _spawnHeight{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _airMoveSpeed{ 6.0f };
        PROPERTY( Min = 0.0 )
        float32 _airAcceleration{ 20.0f };
        PROPERTY( Min = 0.0 )
        float32 _knockbackDrag{ 3.0f }; ///< 밀려난 속도가 줄어드는 정도(/초)
        PROPERTY( Min = 0.0 )
        float32 _bodyRadius{ 0.5f };
        PROPERTY( Min = 0.0 )
        float32 _attackDashSpeed{ 12.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _attackDuration{ Duration::fromSeconds( 0.25 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _attackCooldown{ Duration::fromSeconds( 0.6 ) };
        PROPERTY( Min = 0.0 )
        float32 _attackRadius{ 0.8f }; ///< 몸 반지름에 더한다
        PROPERTY( Min = 0.0 )
        float32 _attackKnockback{ 9.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _stunTime{ Duration::fromSeconds( 0.4 ) }; ///< 맞은 뒤 조작이 먹히지 않는 시간
        PROPERTY( Min = 0.0 )
        float32 _poundSpeed{ 25.0f };
        PROPERTY( Min = 0.0 )
        float32 _poundMinHeight{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _poundRadius{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _poundKnockback{ 7.0f };
        PROPERTY( Min = 0.0 )
        float32 _poundHitHeight{ 1.0f }; ///< 이보다 낮은 상대만 내려찍기에 밀린다
        PROPERTY( Min = 0.0, Units = s )
        Duration _creditSpan{ Duration::fromSeconds( 3 ) };
        PROPERTY( Max = 0.0 )
        float32 _fallDepth{ -4.0f }; ///< 밖으로 떨어져 이 높이 아래가 되면 탈락한다
        PROPERTY( Min = 0.0, Units = s )
        Duration _respawnDelay{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _spawnInvulnerable{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0 )
        float32 _pickupRadius{ 1.0f };
        PROPERTY( Min = 0 )
        int32 _maxCombo{ 4 };
        PROPERTY( Min = 0 )
        int32 _ringOutScore{ 1 };
        PROPERTY( Min = 0 )
        int32 _selfOutPenalty{ 0 }; ///< 아무도 밀지 않았는데 떨어지면 깎는 점수
        // ---- 컴퓨터 상대의 조향(`TrampolineArena::makeBotInput`) — 난이도라 코드 상수가 아니라 이 칸이다 ----
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _botSafeRadiusRatio{ 0.7f }; ///< 무대 반지름의 이 비율 밖이면 가운데로 돌아온다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _botAttackRangeRatio{ 0.5f }; ///< 돌진 거리(속도 × 시간)의 이 비율에 몸 닿는 거리를 더해 친다
        PROPERTY( Min = 0.0, Max = 1.0, Units = s )
        Duration _botJumpLead{ Duration::fromSeconds( 0.03 ) }; ///< 면에 닿기 이만큼 전부터 점프를 누른다
    };

    /** @brief 아레나가 읽는 파티 아이템의 이름입니다 — 효과(`<PartyItem effect>`) 셋과 `Heavy` 가 반드시 적는 능력치(`<Stats>`) 셋. */
    struct TrampolineItemName
    {
        static constexpr utf8 kSuperBounce[]    = "SuperBounce";
        static constexpr utf8 kHeavy[]          = "Heavy";
        static constexpr utf8 kShield[]         = "Shield";
        static constexpr utf8 kDuration[]       = "duration"; ///< 여기부터 셋은 `Heavy` 의 능력치
        static constexpr utf8 kKnockbackTaken[] = "knockbackTaken";
        static constexpr utf8 kKnockbackDealt[] = "knockbackDealt";
    };

    /** @brief 한 걸음의 입력입니다. 눌림은 다음 걸음 하나에만 반영합니다. */
    struct TrampolineInput
    {
        float32 _moveX{ 0.0f }; ///< -1..1
        float32 _moveZ{ 0.0f };
        uint8   _bJumpPressed{ SW_FALSE };
        uint8   _bAttackPressed{ SW_FALSE };
        uint8   _bPoundPressed{ SW_FALSE };
    };

    /** @brief 사람의 상태입니다. */
    ENUM()
    enum class TrampolinePlayerState : uint8
    {
        Air = 0,
        Contact,    ///< 면에 눌려 있다
        Falling,    ///< 트램펄린 밖으로 떨어지는 중이다
        Respawning, ///< 탈락해서 부활을 기다린다
        Count,
    };

    /** @brief 사람 한 명입니다. */
    struct TrampolinePlayer
    {
        float3                        _position{};
        float3                        _velocity{};
        float3                        _facing{ 0.0f, 0.0f, 1.0f };
        TrampolineInput               _input{};
        TrampolineStepCount           _landStep{};      ///< 마지막으로 면에 닿은 걸음
        optional<TrampolineStepCount> _jumpPressStep{}; ///< 이번 튕김에 쓸 점프를 누른 걸음(쓰거나 내려찍으면 비운다)
        Countdown                     _contactTimer{};
        Countdown                     _attackTimer{};
        Countdown                     _attackCooldown{};
        Countdown                     _stunTimer{};
        Countdown                     _invulnerableTimer{};
        optional<TrampolineStepCount> _lastHitStep{}; ///< 마지막으로 밀린 걸음. 링 아웃 점수를 민 사람에게 줄지 본다
        Countdown                     _heavyTimer{};
        float32                       _knockbackTaken{ 1.0f }; ///< Heavy 동안 받는 밀림 배율
        float32                       _knockbackDealt{ 1.0f };
        int32                         _combo{ 0 };
        int32                         _lastHitter{ constant::invalid_index::kInt32 }; ///< 상태 바이트 칸이라 없으면 -1 이다
        uint8                         _bPounding{ SW_FALSE };
        uint8                         _bSuperBounce{ SW_FALSE };
        uint8                         _bShield{ SW_FALSE };
        uint8                         _bHitThisDash{ SW_FALSE };
        TrampolinePlayerState         _state{ TrampolinePlayerState::Air };

        /** @brief 판 위(공중이거나 닿은 중)에 있으면 true 입니다. 떨어지는 중 · 탈락은 맞지도 겨눠지지도 않는다. */
        bool isOnBoard() const { return _state == TrampolinePlayerState::Air || _state == TrampolinePlayerState::Contact; }
    };

    /** @brief `TrampolineEvent` 의 종류입니다(`TrampolineEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class TrampolineEventType : uint8
    {
        Bounced = 0, ///< `_value` 는 콤보, `_grade` 는 판정이다(비어 있으면 창 밖)
        ComboBroken, ///< `_value` 는 끊긴 콤보이다
        Attacked,
        Hit,           ///< `_player` 는 맞은 쪽, `_other` 는 때린 쪽이다
        ShieldBlocked, ///< `_player` 는 막은 쪽이다
        GroundPound,   ///< `_value` 는 밀린 사람 수이다
        RingOut,       ///< `_player` 는 떨어진 쪽, `_other` 는 점수를 받은 쪽이다(없으면 스스로 떨어졌다)
        Respawned,
        ItemPicked, ///< `_itemID` 를 쓴다
        Count,
    };

    /** @brief 아레나에서 일어난 일을 알리는 이벤트입니다. */
    struct TrampolineEvent
    {
        using Type = TrampolineEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `TrampolineEventType` 이다
        hashed_string   _grade{};
        hashed_string   _itemID{};
        int32           _player{ constant::invalid_index::kInt32 };
        optional<int32> _other{};
        int32           _value{ 0 };
        Type            _type{ Type::Bounced };
    };

    /**
     * @class TrampolineArena
     * @brief 한 라운드의 아레나입니다. 점수, 부활 대기, 시간 제한은 안의 `MatchState`(사람마다 팀 하나)가 가지고 있습니다.
     */
    REFLECT()
    class SW_KIT_API TrampolineArena
    {
    public:
        REFLECT_BODY();

        TrampolineArena();

        /**
         * @brief 2~4명으로 라운드를 준비합니다. @p roundTime 이 0 이면 시간 제한이 없고, @p scoreLimit 이 0 이면 점수 제한이 없습니다.
         * @details 사람 수가 범위 밖이거나, 설정이 범위 밖이거나, @p roundTime · @p scoreLimit 가 음수이면 오류를 남기고 false 를 반환합니다(0 으로 올려 받지 않는다).
         *          @p pItems 에 줄이 있으면 @p pItemCatalog 가 있어야 하고, 나오는 아이템마다 `PartyItem` 조각이 있어야 합니다. 아니면 오류와 false 입니다.
         * @param pItemCatalog 공통 아이템 카탈로그(효과는 `PartyItem` 조각, 수치는 `<Stats>`). 빌려 쓰므로 무대보다 오래 살아야 합니다. 아이템 없는 판이면 nullptr 이어도 됩니다.
         * @param pItems 나오는 아이템의 정의. 빌려 쓰므로 무대보다 오래 살아야 합니다. nullptr 이면 아이템이 나오지 않습니다.
         */
        [[nodiscard]] bool initialize( const TrampolineRules& settings, int32 playerCount, Duration roundTime, int32 scoreLimit, uint32 seed, const ItemCatalog* pItemCatalog,
                                       const PartyItemSpawner* pItems );
        /** @brief 놓인 아이템의 진행입니다. 아이템 없는 판(`initialize` 에 아이템 표나 카탈로그가 없다)이면 nullptr 입니다. */
        PartyItemSpawnState*       findItemSpawner() { return _itemSpawner.findValue(); }
        const PartyItemSpawnState* findItemSpawner() const { return _itemSpawner.findValue(); }
        void                       start();

        void setInput( int32 player, const TrampolineInput& input );
        /** @brief @p player 가 아이템 @p itemID 를 주운 것과 같은 효과를 줍니다. 무대 위에 없거나 `PartyItem` 조각이 없는 아이템이면 false 입니다. */
        [[nodiscard]] bool giveItem( int32 player, const hashed_string& itemID );
        /** @brief @p player 를 멈춘 공중의 몸으로 @p position 에 둡니다(콤보 · 아이템 효과는 그대로다). 무대 위에 없으면 false 입니다. */
        [[nodiscard]] bool placePlayer( int32 player, const float3& position );
        /** @brief 프레임 시간을 고정 걸음으로 나눠 진행하고, 진행한 걸음 수를 반환합니다. 판이 도는 동안(`start` 뒤 끝나기 전)만 시간이 흐릅니다. */
        int32 update( GameSeconds frameTime );

        /** @brief 락스텝 입력을 직렬화합니다(3 + 8 + 8 비트). */
        static void            writeInput( BitWriter& writer, const TrampolineInput& input );
        static TrampolineInput readInput( BitReader& reader );
        /** @brief `writeInput` 으로 쓰고 `readInput` 으로 읽은 것과 같은 값입니다(할당 없이). 사람의 입력이 다른 자리가 받는 값과 같게 하려고 프레임마다 부릅니다. */
        [[nodiscard]] static TrampolineInput quantizeInput( const TrampolineInput& input );

        /**
         * @brief 사람마다 몸, 받아 둔 입력, 타이머, 콤보, 아이템 효과와 아이템 상태, 경기(`MatchState`), 고정 걸음, 걸음 수를 씁니다. 설정, 판정 창, 아이템 정의는 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 인원이 다르거나, 경기의 팀 · 참가자 수가 인원과 다르거나, 값이 범위 밖이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 이번 라운드 점수를 사람 순서로 반환합니다. */
        void computeRoundScores( vector<int32>& outListScore ) const;

        const TrampolinePlayer* findPlayer( int32 player ) const;
        int32                   getPlayerCount() const { return static_cast<int32>( _listPlayer.size() ); }
        /** @brief 봇이 맡은 @p player 의 이번 걸음 입력입니다. 무대에 없거나(떨어지는 중 · 부활 대기) 없는 번호면 빈 입력입니다. */
        TrampolineInput        makeBotInput( int32 player ) const;
        const MatchState&      getMatch() const { return _match; }
        bool                   isRoundOver() const { return _match.getPhase() == MatchPhase::Ended; }
        const TrampolineRules& getSettings() const { return _settings; }
        void                   pollEvents( vector<TrampolineEvent>& outListEvent );

    private:
        friend struct TrampolineArenaTestAccess; ///< 테스트만 비공개 멤버를 본다

        float3 makeSpawnPosition( int32 player ) const;
        void   updatePlayer( int32 player, StepSeconds step );
        /** @brief 트램펄린에 눌린 동안 점프 입력을 모으고, 눌림이 끝나면 닿은 순간을 목표로 판정해 띄웁니다. */
        void updateContact( int32 player, StepSeconds step );
        /** @brief 공중 한 프레임입니다. 찍기 · 돌진을 시작하고, 속도와 위치를 진행하고, 내려오면 착지나 낙하로 넘깁니다. */
        void updateAir( int32 player, StepSeconds step );
        void updateAirControl( TrampolinePlayer& body, float32 deltaTime ) const;
        void land( int32 player );
        /** @brief 맞힌 판정 창으로 띄웁니다. nullptr 이거나 콤보를 끊는 창이면 콤보가 끊긴다. */
        void launch( int32 player, const TimingWindow* pWindow );
        void updateAttacks();
        /** @brief 상대를 밀어냅니다. 방패가 있으면 방패만 깨고(`ShieldBlocked`) false 입니다. 돌진과 내려찍기가 같은 규칙을 씁니다. */
        [[nodiscard]] bool knockBack( int32 victim, int32 attacker, const float3& direction, float32 strength );
        void               ringOut( int32 player );
        void               respawn( int32 player );
        void               pickUpItems( PartyItemSpawnState& spawner );
        /** @brief 주운 아이템의 효과를 내고 `ItemPicked` 를 알립니다. `PartyItem` 조각이 없으면 false 입니다. */
        [[nodiscard]] bool takeItem( int32 player, const hashed_string& itemID );
        void               applyItem( int32 player, const ItemDef& def, const PartyItemFragment& party );
        void               pushEvent( TrampolineEvent::Type type, int32 player, optional<int32> other, int32 value );
        /** @brief 콤보 @p combo 일 때 튀는 높이를 반환합니다. */
        float32 computeBounceHeight( int32 combo ) const;
        void    step();

    private:
        PROPERTY( CustomSave )
        vector<TrampolinePlayer> _listPlayer; ///< 인원 · 최대 콤보 · 판 걸음에 묶인 검사가 있어 손으로 싣는다(`serializePlayer`)
        PROPERTY( NoSave )
        NotificationBuffer<TrampolineEvent> _eventBuffer;
        PROPERTY( NoSave )
        TrampolineRules _settings;
        PROPERTY( NoSave )
        TimingJudge _judge;
        /// 놓인 아이템을 카탈로그 · 감독이 아는 살아 있는 번호와 견주는 손 검사가 있어 손 본문이 싣는다.
        PROPERTY( CustomSave )
        optional<PartyItemSpawnState> _itemSpawner;  ///< 아이템 표와 카탈로그가 함께 있을 때만 있다(`initialize`)
        const ItemCatalog*            _pItemCatalog; ///< 빌린 공통 아이템 카탈로그. `_itemSpawner` 가 있으면 늘 있다
        PROPERTY( RuntimeState )
        TrampolineStepCount _stepCount{}; ///< 판이 돈 고정 걸음 수
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState )
        MatchState _match{}; ///< 사람 목록보다 먼저 읽히고, 손 본문이 읽은 뒤 인원 · 몸 상태와 맞춰 본다
    };
} // namespace sw
