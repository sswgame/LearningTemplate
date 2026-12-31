/**
 * @file MechArenaSimulation.h
 * @brief 기체 대전 한 판(서버 권위)을 진행합니다. 조종사, 기체 덱, 이동(대시, 점프, 부유), 부스트 오버히트, 록온, 사격, 유도탄, 근접 콤보, 특수기, 다운치와 다운, 기상 무적, 경직, 넉백,
 *        변형, 스킬, 팀 전력 게이지, 리스폰, 기체 교체, 승패까지 다룹니다.
 * @details 고정 걸음(`FixedStepTimer`, 기본 60Hz로 근접 기술의 프레임과 같다)으로만 흐르므로 같은 입력이면 같은 결과가 나온다. 기반 클래스는 다음과 같이 쓴다.
 *          - 체력, 다운치, 기상 무적은 `HealthStateMachine` 가 맡는다(poise 가 다운치이며, 0까지 깎이면 다운되고 붕괴 시간이 누운 시간이다).
 *          - 부스트는 과열형 `RegenGauge` 가 맡는다(쓰면 열이 오르고 최대에 닿으면 오버히트가 되며, 식을 때까지 대시, 점프, 부유가 잠긴다).
 *          - 록온은 `LockOnSelector`, 주무기는 `WeaponState`(탄은 `ProjectileCatalog`), 근접은 `MoveTimeline` 이 맡는다(캔슬 창이 다음 콤보 단을 연다).
 *          - 날아가는 탄은 단일 발사체 시뮬레이션(`ProjectileSimulation`)이 돌린다. 키트는 맞을 대상(적 조종사 · 판 밖)을 답하고 맞은 뒤의 반응(다운치 · 경직 · 넉백)만 한다.
 *            반응 수치는 탄이 쏜 슬롯을 가리키는 번호(`ProjectileState::_payload` = 기체 카탈로그 번호 × `kSlotStride` + 슬롯)로 기체 정의에서 읽는다 — 탄에 수치를 베껴 두지 않는다.
 *          - 판과 전력 게이지는 `MatchState` 가 맡는다. 조종사의 덱 슬롯마다 참가자 하나를 두고, 그 슬롯 기체의 코스트를 부활 비용으로 준다.
 *            그래서 기체를 바꾸면 다음 격추 때 바뀐 기체의 코스트가 게이지에서 빠진다(통계는 조종사 단위로 모아서 읽는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RegenGauge.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MechArenaSnapshot;

    class Archive;
    class BitWriter;
    class GameSoundQueue;

    /**
     * @brief 판 규칙의 수치입니다. 시간은 초, 거리는 m 입니다.
     * @details 범위는 필드의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `MechArenaSimulation::make` 가 오류로 거절한다(`ConfigRangeUtil`). 값을 조용히 맞추지 않는다(폴백 금지 원칙).
     *          판 크기와 천장의 범위는 스냅샷(`MechArenaSnapshot`)의 위치 양자화 범위와 같다.
     */
    REFLECT()
    struct SW_KIT_API MechArenaRules
    {
        REFLECT_BODY();
        PROPERTY( Min = 0.001, Max = 1.0 )
        float32 _fixedStep{ constant::time::kDefaultFixedStepSeconds }; ///< 근접 기술의 프레임 하나가 한 걸음이다
        PROPERTY( Min = 0.0 )
        float32 _gravity{ 25.0f }; ///< 아래 방향 가속(양수). 음수면 기체가 위로 떠 오른다
        PROPERTY( Min = 1.0, Max = 100000.0 )
        float32 _arenaHalfSize{ 200.0f }; ///< 위치는 이 범위 안으로 자른다(직렬화 양자화 범위)
        PROPERTY( Min = 1.0, Max = 100000.0 )
        float32 _ceiling{ 60.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _respawnDelay{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _respawnInvulnerable{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _timeLimit{}; ///< 0이면 제한 없음. 시간이 끝나면 남은 게이지가 많은 팀이 이긴다
        PROPERTY( Min = 0.0 )
        float32 _gaugeScale{ 2.0f }; ///< `_teamGauge` 가 0이면 팀 게이지는 팀원 첫 기체의 코스트 합에 이 값을 곱한 값이다
        PROPERTY( Min = 0 )
        int32 _teamGauge{ 0 }; ///< 팀 게이지를 직접 정한다(0이면 위의 합을 쓴다)
        PROPERTY()
        uint32 _seed{ 0x5D6C0F1u }; ///< 탄 퍼짐 시드(조종사 번호를 섞는다)
    };

    /** @brief `MechInput::_buttons` 의 비트입니다. 버튼은 "누르고 있다"를 뜻하고, 눌린 순간은 월드가 앞 걸음과 비교해서 압니다(`MechInput::wasPressed`). 새 버튼은 비트만 더합니다. */
    ENUM( Flags )
    enum class MechButton : uint8
    {
        None      = 0,
        Dash      = 1u << 0,
        Jump      = 1u << 1,
        Hover     = 1u << 2, ///< 공중에서 누르고 있으면 부유한다(부스트를 소비한다)
        Fire      = 1u << 3,
        Melee     = 1u << 4,
        Special   = 1u << 5,
        Transform = 1u << 6,
        LockOn    = 1u << 7, ///< 대상이 없으면 잡고, 있으면 다음 대상으로 넘긴다
        /** @brief 눌린 순간을 쓰는 버튼입니다. 걸음 사이의 짧은 누름을 잃지 않게 앞 입력의 것을 합치고(`mergeQueuedPresses`) 걸음이 쓴 뒤 비운다(`clearTaps`). 나머지(사격 · 부유)는 마지막 값이 이긴다. */
        TapMask = Dash | Jump | Melee | Special | Transform | LockOn
    };

    /** @brief 조종사 한 명의 한 걸음 입력입니다. */
    REFLECT()
    struct SW_KIT_API MechInput
    {
        REFLECT_BODY();
        PROPERTY()
        float32 _moveX{ 0.0f }; ///< 이동 방향(월드 XZ, 길이 1 이하)
        PROPERTY()
        float32 _moveZ{ 0.0f };
        PROPERTY()
        int32 _skillSlot{ constant::InvalidIndex::kInt32 }; ///< 수동 스킬 슬롯(−1이면 없음)
        PROPERTY()
        MechButton _buttons{ MechButton::None }; ///< 누르고 있는 버튼

        /** @brief 버튼 @p button(`MechButton`)을 누르고 있으면 true 입니다. */
        [[nodiscard]] bool isDown( MechButton button ) const { return EnumUtil::hasAnyFlag( _buttons, button ); }
        /** @brief 버튼 @p button 을 누른 채 · 뗀 채로 둡니다. */
        void setDown( MechButton button, bool bDown ) { _buttons = bDown ? EnumUtil::setFlag( _buttons, button ) : EnumUtil::clearFlag( _buttons, button ); }
        /** @brief 앞 걸음의 입력 @p previous 에서는 떼어 있다가 이 입력에서 눌렸으면 true 입니다. */
        [[nodiscard]] bool wasPressed( const MechInput& previous, MechButton button ) const { return isDown( button ) && previous.isDown( button ) == false; }
        /** @brief 앞 입력 @p queued 가 아직 쓰이지 않은 누름을 이 입력의 누름에 합칩니다(이동 · 사격 · 부유는 이 입력이 이기고, 이 입력에 스킬 슬롯이 없으면 앞 것을 쓴다). */
        void mergeQueuedPresses( const MechInput& queued )
        {
            const MechButton queuedTaps = static_cast<MechButton>( static_cast<uint8>( queued._buttons ) & static_cast<uint8>( MechButton::TapMask ) );
            _buttons                    = EnumUtil::setFlag( _buttons, queuedTaps );
            if ( _skillSlot < 0 )
                _skillSlot = queued._skillSlot;
        }
        /** @brief 걸음이 쓴 누름(눌린 순간을 쓰는 버튼 · 스킬 슬롯)을 비웁니다. 이동 · 사격 · 부유는 둡니다. */
        void clearTaps()
        {
            _buttons   = EnumUtil::clearFlag( _buttons, MechButton::TapMask );
            _skillSlot = constant::InvalidIndex::kInt32;
        }
    };

    /** @brief 조종사가 판에 들고 나오는 것입니다. */
    struct MechPilotDesc
    {
        vector<hashed_string> _listMechID{};  ///< 덱(첫 슬롯으로 출격한다)
        vector<hashed_string> _listSkillID{}; ///< 장착 스킬(기체의 `_skillSlots` 개수만큼 앞에서부터 쓴다)
        float3                _spawnPosition{};
        int32                 _team{ 0 };
    };

    /** @brief 조종사의 상태입니다. */
    ENUM()
    enum class MechPilotState : uint8
    {
        Waiting = 0, ///< `start` 전
        Active,
        Down,      ///< 다운 상태로 누워 있다(조작할 수 없고, 다운치는 더 쌓이지 않는다)
        Destroyed, ///< 격추되어 리스폰을 기다린다(이때만 기체를 바꿀 수 있다)
        Retired,   ///< 판이 끝났거나 팀이 졌다
        Count,
    };

    /** @brief 기체 교체 결과입니다. */
    ENUM()
    enum class MechSwapResult : uint8
    {
        Ok = 0,
        NotDestroyed, ///< 격추되어 리스폰을 기다릴 때만 바꿀 수 있다
        InvalidSlot,
        OverCost, ///< 그 기체의 코스트가 팀의 남은 게이지보다 크다
    };

    /** @brief `MechArenaEvent` 의 종류입니다(`MechArenaEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class MechArenaEventType : uint8
    {
        Fired = 0,     ///< _pilot 이 쏘았다. _other 는 록온 대상(없으면 비어 있다), _id 는 무기 슬롯
        Hit,           ///< _pilot 이 맞은 쪽, _other 가 때린 쪽, _value 는 체력 피해. _id 는 근접이면 기술(탄이면 빈 이름)
        Downed,        ///< _pilot 이 다운되었다. _other 는 다운시킨 쪽(판 쪽 피해면 비어 있다)
        WokeUp,        ///< _pilot 에게 기상 무적이 붙었다
        Destroyed,     ///< _pilot 이 격추되었다. _other 는 격추한 쪽
        Respawned,     ///< _pilot 이 리스폰했다. _value 는 덱 슬롯
        Overheated,    ///< _pilot 이 부스트를 다 썼다
        Transformed,   ///< _pilot 이 변형했다. _id 는 새 형태
        SkillStarted,  ///< _pilot 이 스킬을 켰다. _id 는 스킬
        SkillEnded,    ///< _pilot 의 스킬이 끝났다. _id 는 스킬
        ComboAdvanced, ///< _pilot 의 콤보가 다음 단으로 넘어갔다. _value 는 새 단(0부터), _id 는 그 단의 기술
        MechSwapped,   ///< _pilot 이 기체를 바꿨다. _value 는 덱 슬롯
        MatchEnded,    ///< _other 가 이긴 팀(무승부면 비어 있다)
        Count,
    };

    /** @brief 판에서 생긴 일입니다. */
    struct MechArenaEvent
    {
        using Type = MechArenaEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `MechArenaEventType` 이다
        hashed_string   _id{};
        float32         _value{ 0.0f };
        optional<int32> _pilot{};
        optional<int32> _other{};
        Type            _type{ Type::Fired };
    };

    class MechArenaProjectileQuery;

    /**
     * @class MechArenaSimulation
     * @brief 서버가 돌리는 한 판입니다. 카탈로그는 빌려 쓰며, 판보다 오래 살아야 합니다.
     * @code
     *     optional<MechArenaSimulation> world = MechArenaSimulation::make( settings, mechCatalog, weaponCatalog, projectileCatalog, moveCatalog );
     *     const int32 amuro = world->addPilot( config ).value();
     *     world->start();
     *     world->setInput( amuro, input );
     *     world->update( deltaTime );
     *     MechArenaSnapshot snapshot;
     *     world->makeSnapshot( snapshot ); // 넷 판의 디렉터가 `MatchNetSession` 으로 보낸다
     * @endcode
     */
    REFLECT( Abstract )
    class SW_KIT_API MechArenaSimulation
    {
        friend class MechArenaProjectileQuery;

    public:
        /** @brief 조종사 하나의 상태입니다. 월드가 가지고 있고, 읽기 전용으로 내줍니다. */
        REFLECT( DevReflect )
        struct SW_KIT_API Pilot
        {
            REFLECT_BODY( DevReflect );
            HealthStateMachine          _healthStateMachine{};
            RegenGauge                  _boost{};
            LockOnSelector              _lockOn{};
            MoveTimeline                _melee{};
            vector<const MechDef*>      _listDeckMech{};
            vector<int32>               _listParticipant{}; ///< 덱 슬롯마다의 `MatchState` 참가자
            vector<const MechSkillDef*> _listSkill{};
            vector<Countdown>           _listSkillRemaining{}; ///< 켜져 있는 스킬의 남은 시간(0이면 꺼짐)
            vector<Countdown>           _listSkillCooldown{};
            vector<uint8>               _listSkillSpent{};  ///< 이번 목숨에 이미 켰다(HealthBelow)
            vector<WeaponState>         _listWeaponState{}; ///< 기체의 모든 형태와 슬롯의 무기 상태(형태마다 탄창이 따로 있다)
            vector<Countdown>           _listSpecialCooldown{};
            MechInput                   _input{};
            MechInput                   _previousInput{};
            float3                      _position{};
            float3                      _velocity{};
            float3                      _forward{ 0.0f, 0.0f, 1.0f };
            float3                      _dashDirection{};
            float3                      _spawnPosition{};
            Countdown                   _dashRemaining{};
            Countdown                   _staggerRemaining{};
            Countdown                   _transformCooldown{};
            int32                       _team{ 0 };
            int32                       _deckIndex{ 0 };     ///< 지금 장착한 덱 슬롯. 격추된 동안은 격추된 슬롯이다(무기 상태가 이 기체의 것이고 그 참가자의 부활을 기다린다)
            int32                       _nextDeckIndex{ 0 }; ///< 다음 출격에 탈 덱 슬롯(`requestMechSwap`). 출격할 때 `_deckIndex` 가 된다
            int32                       _mode{ 0 };
            int32                       _comboStage{ constant::InvalidIndex::kInt32 }; ///< 근접 콤보의 지금 단(−1이면 근접 중이 아님)
            int32                       _meleeSlot{ constant::InvalidIndex::kInt32 };
            int32                       _kills{ 0 };
            int32                       _deaths{ 0 };
            MechPilotState              _state{ MechPilotState::Waiting };
            uint8                       _bGrounded{ SW_TRUE };
            uint8                       _bMeleeHit{ SW_FALSE };    ///< 이 단에서 이미 맞혔다
            uint8                       _bMeleeQueued{ SW_FALSE }; ///< 다음 단을 눌러 두었다(캔슬 창이 열리면 나간다)
            uint8                       _bWasOverheated{ SW_FALSE };

            const MechDef*     getMech() const { return _listDeckMech.empty() ? nullptr : _listDeckMech[static_cast<size_t>( _deckIndex )]; }
            const MechModeDef* getMode() const;
            /** @brief 메카 전체 번호(`MechArenaSimulation::findSlot` 가 주는 번호)의 슬롯 정의입니다. 번호는 이 기체의 슬롯에서 왔어야 합니다. */
            const MechWeaponSlotDef& getSlot( int32 slotIndex ) const;
            /** @brief 지금 장착한 덱 슬롯의 `MatchState` 참가자입니다. 출격 전(참가자 없음)은 `constant::InvalidIndex::kInt32` 입니다. */
            int32 getParticipant() const { return _listParticipant.empty() ? constant::InvalidIndex::kInt32 : _listParticipant[static_cast<size_t>( _deckIndex )]; }
            bool  canAct() const { return _state == MechPilotState::Active && _staggerRemaining.isActive() == false; }
            /** @brief 근접을 끊습니다. 콤보 단과 슬롯을 한 곳에서 함께 비워 짝이 어긋나지 않게 한다(읽을 때 `isMeleeStateValid` 가 같은 짝을 본다). */
            void cancelMelee()
            {
                _melee.cancel();
                _comboStage   = constant::InvalidIndex::kInt32;
                _meleeSlot    = constant::InvalidIndex::kInt32;
                _bMeleeQueued = SW_FALSE;
            }
        };

        REFLECT_BODY();

        static constexpr uint32 kSlotStride     = 256; ///< 탄의 반응 번호에서 기체 번호와 슬롯을 가르는 폭(한 기체의 슬롯 수 상한)
        static constexpr int32  kUnlimitedGauge = -1;  ///< 비용을 무시하는 팀의 `getTeamGauge`(게이지 상한 없음)

        /**
         * @brief 설정과 카탈로그를 받아 빈 판을 만듭니다. 설정이 범위 밖(`MechArenaRules` 의 `PROPERTY( Min · Max )`)이면 오류를 남기고 없음입니다.
         * @details 주무기 슬롯은 무기(`WeaponCatalog`)의 기본 탄(`ProjectileCatalog`)을 장전한다.
         */
        [[nodiscard]] static optional<MechArenaSimulation> make( const MechArenaRules& settings, const MechCatalog& mechCatalog, const WeaponCatalog& weaponCatalog,
                                                                 const ProjectileCatalog& projectileCatalog, const MoveCatalog& moveCatalog );
        /** @brief 팀을 추가하고 번호를 반환합니다. */
        int32 addTeam( const hashed_string& name );
        /** @brief 조종사를 추가합니다. 덱이 비었거나, 모르는 기체 · 스킬 · 팀이거나, 덱 코스트가 상한을 넘거나, 덱 기체의 체력 설정이 범위 밖이거나, 슬롯의 무기 · 기술이 카탈로그에 없으면 이유를 돌려줍니다. */
        [[nodiscard]] expected<int32> addPilot( const MechPilotDesc& config );
        /** @brief 팀 게이지를 정하고(코스트 합) 출격시킵니다. */
        void start();
        void update( GameSeconds frameTime );

        void setInput( int32 pilot, const MechInput& input );
        /** @brief 격추된 동안 다음에 탈 덱 슬롯을 고릅니다. 코스트가 팀의 남은 게이지 안이어야 합니다. */
        MechSwapResult requestMechSwap( int32 pilot, int32 deckIndex );
        /** @brief 게임 쪽 판정(지형 낙하, 함정)의 피해를 줍니다. 무기와 같은 경로(다운치, 경직, 격추, 게이지)를 탑니다. */
        void applyDamage( int32 attacker, int32 victim, float32 damage, float32 downValue, Duration staggerTime );
        /** @brief 조종사를 그 위치로 옮깁니다(스폰 지점과 테스트용). */
        void teleport( int32 pilot, const float3& position );

        /** @brief 지금 상태를 스냅샷으로 만듭니다. */
        void makeSnapshot( MechArenaSnapshot& outSnapshot ) const;
        /**
         * @brief 세이브와 핫 리로드용 전체 상태를 씁니다. 팀 이름, 판(`MatchState`), 걸음, 조종사(덱과 스킬 id, 위치, 속도, 입력, 타이머, 체력, 부스트,
         *        록온, 근접 타임라인, 무기, 쿨다운, 전적), 탄을 씁니다. 넷 스냅샷(`MechArenaSnapshot`)은 화면용으로 양자화되어 복원할 수 없으므로 따로 둡니다.
         *        설정과 카탈로그는 `make` 에서 받은 것이라 싣지 않고, 알림은 읽을 때 비웁니다.
         *        `writeState( Archive& )` 가 쓴 바이트로 상태를 바꿉니다. 팀과 조종사는 바이트가 정하고, 기체, 스킬, 기술은 `make` 의 카탈로그에서 id 로 찾습니다.
         *        없는 id 이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();
        void pollEvents( vector<MechArenaEvent>& outListEvent );
        /** @brief 모든 주무기에서 지난번 부른 뒤 난 소리(무기 표)를 2D 로 쌓습니다(`WeaponState::queueSound`). */
        void queueWeaponSound( GameSoundQueue& inoutQueue );

        const Pilot* findPilot( int32 pilot ) const;
        /** @brief 조종사 @p pilot 이 록온한 조종사의 번호입니다. 록온이 없거나 없는 번호면 비어 있습니다. */
        optional<int32>                findLockedPilot( int32 pilot ) const;
        int32                          getPilotCount() const { return static_cast<int32>( _listPilot.size() ); }
        const vector<ProjectileState>& getProjectiles() const { return _projectiles.getProjectiles(); }
        const MatchState&              getMatch() const { return _match; }
        /** @brief 팀의 남은 전력 게이지입니다. 비용을 무시하는 팀은 `kUnlimitedGauge` 입니다. */
        int32 getTeamGauge( int32 team ) const;
        bool  isMatchEnded() const { return _match.getPhase() == MatchPhase::Ended; }
        /** @brief 지금 모드에서 그 종류의 무기 슬롯 번호(메카 전체 번호, `Pilot::_listWeaponState` 의 자리)입니다. 없으면 비어 있습니다. */
        optional<int32> findSlot( const Pilot& pilot, MechWeaponType type ) const;
        /** @brief @p other 가 @p team 의 적이고 지금 맞힐 수 있는지 반환합니다(근접, 광선, 탄, 록온 후보, 게임 모드의 봇이 같은 판정을 씁니다). */
        bool isEnemyTarget( int32 team, int32 other ) const;

    private:
        MechArenaSimulation( const MechArenaRules& settings, const MechCatalog& mechCatalog, const WeaponCatalog& weaponCatalog, const ProjectileCatalog& projectileCatalog, const MoveCatalog& moveCatalog );

        void step( StepSeconds step );
        void spawnPilot( int32 pilot, bool bRespawn );
        void stepPilot( int32 pilot, StepSeconds step );
        void stepMovement( int32 pilot, bool bControl, bool bPressedDash, bool bPressedJump, StepSeconds step );
        void stepLockOn( int32 pilot, bool bPressedLockOn, float32 deltaTime );
        void stepWeapons( int32 pilot );
        void stepMelee( int32 pilot, bool bPressedMelee );
        void stepSkills( int32 pilot, StepSeconds step );
        void stepProjectiles( float32 deltaTime );
        void stepMatch();
        void fireShot( int32 pilot, int32 slotIndex, const MechWeaponSlotDef& slot, bool bPressed );
        void fireSpecial( int32 pilot, int32 slotIndex, const MechWeaponSlotDef& slot );
        /**
         * @brief 한 발을 냅니다. 탄속 0 이면 @p direction 의 광선으로 사거리 안을 바로 맞히고, 아니면 @p projectile 을 시뮬레이션에 넣습니다.
         * @details @p projectile 의 속도 · 수치는 쏘는 쪽이 채우고, 쏜 쪽 · 팀 · 대상(@p lockTarget) · 유도 더하기 · 위치(조종사 가운데) · 반응 번호는 여기서 채운다.
         */
        void launch( int32 pilot, int32 slotIndex, const float3& direction, const optional<int32> lockTarget, ProjectileState projectile, const MechWeaponSlotDef& slot );
        /** @brief 쏘는 방향입니다. 록온 대상이 있으면 그 가운데 쪽, 없으면 조종사의 앞입니다. */
        float3 computeAimDirection( const Pilot& pilot, optional<int32> lockTarget ) const;
        /** @brief 탄의 반응 번호가 가리키는 슬롯입니다. 번호가 틀리면 nullptr 입니다. */
        const MechWeaponSlotDef* findProjectileSlot( uint32 payload ) const;
        void                     resolveHit( int32 attacker, int32 victim, float32 damage, float32 downValue, float32 knockback, Duration staggerTime, bool bKnockdown,
                                             MechWeaponType type, const hashed_string& moveID );
        void                     activateSkill( int32 pilot, int32 skillIndex );
        void                     triggerSkills( int32 pilot, MechSkillTrigger trigger );
        /** @brief 지금 장착한 기체로 체력, 부스트, 록온, 무기를 다시 짭니다. 기체의 체력 설정이 범위 밖이라 거절되면 false 입니다. */
        [[nodiscard]] bool equipMech( Pilot& pilot, int32 pilotIndex );
        /** @brief 기체의 모든 슬롯이 가리키는 무기와 근접 기술이 카탈로그에 있는지 봅니다. 없으면 오류를 남기고 false 입니다(쏘려 해도 말없이 아무 일도 없는 슬롯을 만들지 않는다). */
        [[nodiscard]] bool isMechDataComplete( const MechDef& mech ) const;
        /** @brief 조종사를 판에서 내립니다(판이 끝났거나 팀이 졌다). */
        static void retirePilot( Pilot& pilot );
        /** @brief `start` 가 판에 주는 설정입니다(복원할 때 같은 설정으로 판을 다시 엽니다). */
        MatchRules makeMatchRules() const;
        /** @brief 조종사 하나를 놓습니다. 읽을 때는 덱과 스킬을 카탈로그에서 찾고, 탄 기체를 장착한 뒤 상태를 덮어씁니다. */
        void   serializePilot( StateIO& io, int32 pilotIndex, Pilot& pilot );
        void   collectCandidates( int32 pilot, vector<LockOnCandidate>& outListCandidate ) const;
        float3 computeCenter( const Pilot& pilot ) const;
        /** @brief 록온 대상(없으면 앞쪽의 가장 좋은 대상을 잡는다)입니다. 맞힐 대상이 없으면 비어 있습니다. */
        optional<int32> selectLockOnTarget( int32 pilot );
        int32           countActiveSkills( const Pilot& pilot ) const;
        bool            isTargetable( int32 pilot ) const;
        void            pushEvent( MechArenaEvent::Type type, optional<int32> pilot, optional<int32> other, float32 value, const hashed_string& id );
        /** @brief 켜진 스킬들의 배율 곱입니다("attack", "defense", "speed", "boostRegen", "downResist"). */
        FUNCTION( TestCallable )
        float32 computeModifier( int32 pilot, const hashed_string& name ) const;

    private:
        PROPERTY( CustomSave )
        MechArenaRules _settings; ///< 규칙은 열 때 데이터에서 받고, 상태 본문은 그 가운데 씨앗만 싣는다
        PROPERTY( CustomSave )
        vector<Pilot> _listPilot; ///< 덱 · 스킬 정의 포인터 ↔ id 와 Runtime 형식(체력 기계 · 무기 상태)이 들어 손 본문이 싣는다
        PROPERTY( RuntimeState )
        vector<hashed_string> _listTeamName{};
        PROPERTY( NoSave )
        NotificationBuffer<MechArenaEvent> _eventBuffer;
        PROPERTY( NoSave )
        vector<LockOnCandidate> _listCandidateScratch;
        PROPERTY( CustomSave )
        MatchState               _match;        ///< 반사 칸으로 읽은 시작 깃발로 설정을 골라 다시 연(`initialize` 가 상태를 비운다) 뒤에 읽어야 해서 손 본문이 싣는다
        const MechCatalog*       _pMechCatalog; ///< 빌린 카탈로그 — 넷은 생성자가 함께 정한다(늘 있다)
        const WeaponCatalog*     _pWeaponCatalog;
        const ProjectileCatalog* _pProjectileCatalog;
        const MoveCatalog*       _pMoveCatalog;
        PROPERTY( RuntimeState )
        uint32 _tick{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bStarted{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bEndReported{ SW_FALSE };
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{}; ///< 걸음은 `initialize` 가 설정에서 정하고, 상태는 남은 시간만 싣는다
        PROPERTY( RuntimeState )
        ProjectileSimulation _projectiles{}; ///< 조종사 수 · 슬롯과 견주는 탄 검사는 조종사를 읽은 뒤 손 본문이 한다. 반사 본문의 끝 칸이라 테스트가 탄 줄을 본문 끝에서 잰다
    };
} // namespace sw
