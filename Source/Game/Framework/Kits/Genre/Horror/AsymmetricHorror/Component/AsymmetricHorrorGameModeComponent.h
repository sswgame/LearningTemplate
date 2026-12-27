/**
 * @file AsymmetricHorrorGameModeComponent.h
 * @brief 비대칭 공포 키트(`Game_AsymmetricHorror`)의 디렉터 — 생존자 여럿 대 살인마 한 판을 진행합니다. 규칙은 키트의 판(`AsymmetricHorrorMatch`), 무대는 씬 데이터(`AsymmetricHorrorMapLayout`),
 *        살인마와 사람이 없는 생존자는 봇(`AsymmetricHorrorBot`)입니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_AsymmetricHorror`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          생존자 0 은 늘 사람이고, 나머지는 그 생존자의 입력이 처음 온 때부터 사람이 잡는다(한 화면 협동의 중간 참가) — 그 전에는 봇이다. 자동 플레이면 모두 봇이다.
 *          판이 끝나면 결과를 잠시 보이고 미니게임을 `win` · `draw` · `lose` 로 끝낸다. 자리는 모두 절대 자리다.
 *          시나리오: `dev/game/automation/asymmetric_horror/asymmetric_horror_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorBot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorMatch.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AsymmetricHorrorGameModeComponent
     * @brief 수리 → 전원 → 탈출구(또는 해치) → 탈출 · 희생까지 한 판을 생존자 입력 명령과 봇으로 진행합니다.
     */
    REFLECT( Category = "AsymmetricHorror", DisplayName = "Asymmetric Horror Game Mode",
             Tooltip = "Runs one asymmetric horror match: survivors from input commands or bots against a killer bot, to escape or sacrifice" )
    class SW_KIT_API AsymmetricHorrorGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit AsymmetricHorrorGameModeComponent( GameObject& owner );
        ~AsymmetricHorrorGameModeComponent() override;

        void               collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;
        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 생존자 @p survivor 의 이번 프레임 입력을 넘깁니다. 다음 걸음이 씁니다(이동 · 누르고 있음은 마지막 값, 누름은 걸음이 쓸 때까지 모은다).
         * @details 빈 입력이 아니면 그 생존자를 사람이 잡은 것으로 본다.
         * @return 판이 진행 중이고 그 생존자가 있으면 true 입니다.
         */
        [[nodiscard]] bool submitSurvivorInput( int32 survivor, const AsymmetricHorrorCommand& command );
        /** @brief 생존자 @p survivor 를 잡던 사람이 떠났습니다(패드가 끊겼다). 받아 둔 입력을 버리고 봇이 이어받으며, 다시 입력이 오면 사람이 되찾습니다. 생존자 0 은 늘 사람이라 그대로다. */
        void releaseSurvivor( int32 survivor );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판입니다. 판을 열기 전에 부르면 오류로 멈춥니다. */
        const AsymmetricHorrorMatch&     getMatch() const { return requireMatch(); }
        const AsymmetricHorrorMapLayout& getStage() const { return _stage; }
        /** @brief 판이 열렸고 결과가 나지 않았으면 true 입니다. */
        bool isAcceptingInput() const override { return isStarted() && isMatchEnded() == false; }
        /** @brief 사람이 잡은 생존자이면 true 입니다. */
        bool isHuman( int32 survivor ) const;
        /** @brief 무대의 자리(절대)를 형식으로 감쌉니다. */
        static AbsolutePosition toAbsolute( const float3& stagePosition ) { return AbsolutePosition{ stagePosition }; }
        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 멈춘다). 감시 값(`find…`)은 열기 전에 값이 없다.
        int32 getCompletedGenerators() const { return requireMatch().getCompletedGeneratorCount(); }
        FUNCTION( Watch = "AsymmetricHorror.Generators", Tooltip = "Generators repaired" )
        optional<int32> findCompletedGenerators() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::getCompletedGenerators ); }
        /** @brief 전원까지 남은 발전기 수입니다(전원이 들어왔으면 0). */
        int32 countRemainingGenerators() const { return requireMatch().countRemainingGenerators(); }
        int32 countOpenGates() const;
        FUNCTION( Watch = "AsymmetricHorror.OpenGates", Tooltip = "Exit gates that stand open" )
        optional<int32> findOpenGates() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::countOpenGates ); }
        int32           countEscaped() const { return countState( SurvivorState::Escaped ); }
        FUNCTION( Watch = "AsymmetricHorror.Escaped", Tooltip = "Survivors who escaped" )
        optional<int32> findEscaped() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::countEscaped ); }
        int32           countSacrificed() const { return countState( SurvivorState::Sacrificed ); }
        FUNCTION( Watch = "AsymmetricHorror.Sacrificed", Tooltip = "Survivors who were sacrificed" )
        optional<int32> findSacrificed() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::countSacrificed ); }
        bool            isEveryGatePowered() const { return requireMatch().isEveryGatePowered(); }
        FUNCTION( Watch = "AsymmetricHorror.GatesPowered", Tooltip = "1 when the exit gates have power" )
        optional<bool> findGatesPowered() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::isEveryGatePowered ); }
        float32        getPlayerX() const;
        FUNCTION( Watch = "AsymmetricHorror.PlayerX", Tooltip = "Absolute X of survivor 0 (m)" )
        optional<float32> findPlayerX() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::getPlayerX ); }
        /** @brief 생존자 0 이 하고 있는 일(`SurvivorActivity`)입니다. */
        SurvivorActivity getPlayerActivity() const;
        FUNCTION( Watch = "AsymmetricHorror.PlayerActivity", Tooltip = "SurvivorActivity name of what the first survivor does" )
        optional<SurvivorActivity> findPlayerActivity() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::getPlayerActivity ); }
        FUNCTION( Watch = "AsymmetricHorror.PlayerState", Tooltip = "SurvivorState name of the first survivor" )
        optional<SurvivorState> findPlayerState() const;
        FUNCTION( Watch = "AsymmetricHorror.CompanionState", Tooltip = "SurvivorState name of the second survivor" )
        optional<SurvivorState> findCompanionState() const;
        FUNCTION( Watch = "AsymmetricHorror.HookStage", Tooltip = "Hook stage the first survivor reached (0 when never hooked)" )
        optional<int32> findPlayerHookStage() const;
        FUNCTION( Watch = "AsymmetricHorror.Score", Tooltip = "Bloodpoints of the first survivor over all categories" )
        optional<float32> findPlayerScore() const;
        FUNCTION( Watch = "AsymmetricHorror.SkillCheckLeft", Tooltip = "Seconds until the open skill check of the first survivor is due; absent while no check is open" )
        optional<float32> findSkillCheckLeft() const;
        int32             getDroppedPalletCount() const;
        FUNCTION( Watch = "AsymmetricHorror.PalletsDropped", Tooltip = "Pallets lying across the path (dropped and not broken yet)" )
        optional<int32> findDroppedPalletCount() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::getDroppedPalletCount ); }
        int32           countKickedGenerators() const;
        FUNCTION( Watch = "AsymmetricHorror.KickedGenerators", Tooltip = "Generators losing progress after a kick" )
        optional<int32> findKickedGenerators() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::countKickedGenerators ); }
        float32         sumRepairProgress() const;
        FUNCTION( Watch = "AsymmetricHorror.RepairProgress", Tooltip = "Repair progress of all generators added up (1 each)" )
        optional<float32> findRepairProgress() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::sumRepairProgress ); }
        bool              isHatchOpen() const { return requireMatch().isHatchOpen(); }
        FUNCTION( Watch = "AsymmetricHorror.HatchOpen", Tooltip = "1 while the hatch stands open" )
        optional<bool> findHatchOpen() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::isHatchOpen ); }
        float32        getCollapseLeft() const { return requireMatch().getCollapseLeft(); }
        FUNCTION( Watch = "AsymmetricHorror.CollapseLeft", Tooltip = "Seconds until the collapse sacrifices everyone still inside (0 before it starts)" )
        optional<float32> findCollapseLeft() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::getCollapseLeft ); }
        bool              isKillerStunned() const { return requireMatch().getKiller()._stunRemaining.isActive(); }
        FUNCTION( Watch = "AsymmetricHorror.KillerStunned", Tooltip = "1 while the killer is stunned" )
        optional<bool> findKillerStunned() const { return _match.transformWith( *this, &AsymmetricHorrorGameModeComponent::isKillerStunned ); }
        FUNCTION( Watch = "AsymmetricHorror.KillerTargets", Tooltip = "Survivors the killer remembers seeing or hearing" )
        int32 getKillerTargetCount() const { return _bot.getPerceivedCount(); }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.freezekiller", Tooltip = "Stop (1) or release (0) the killer bot; releasing also ends its head start" ) bool freezeKiller( float32 on );
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.freezebots", Tooltip = "Stop (1) or run (0) the survivor bots" ) bool freezeSurvivorBots( float32 on );
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.hit", Tooltip = "Hurt a survivor by one step (healthy, injured, dying) as a killer attack does" ) bool hitSurvivor( int32 survivor );
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.place", Tooltip = "Put a survivor (0 is the player) or the killer (-1, facing the player) on a stage position" ) bool place( int32 subject, float32 x, float32 z );

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 씬 데이터로 판의 설정을 만듭니다. */
        AsymmetricHorrorMatchRules makeSettings() const;
        /** @brief 같은 카탈로그 · 설정으로 판을 새로 엽니다(판을 열 때 · 상태를 읽기 전). 판이 거절하면 이유를 남기고 false 입니다. */
        [[nodiscard]] bool           initializeMatch();
        const AsymmetricHorrorMatch& requireMatch() const { return _match.value( SW_FUNCTION_SIGNATURE ); }
        AsymmetricHorrorMatch&       requireMatch() { return _match.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 생존자 하나의 명령을 판에 적용합니다. */
        void applyCommand( int32 survivor, const AsymmetricHorrorCommand& command, float32 deltaTime );
        /** @brief 쓰기 누름 — 곁에서 할 수 있는 첫 일을 합니다. 할 일이 없으면 아무것도 하지 않습니다. */
        void interact( int32 survivor );
        /** @brief 이벤트를 로그로 내고 결과를 정합니다. */
        void  settle();
        int32 countState( SurvivorState state ) const;
        /** @brief 생존자 @p survivor 입니다. 판을 열기 전이거나 없는 번호면 null 입니다. */
        const AsymmetricHorrorSurvivor* findSurvivor( int32 survivor ) const { return _match.has_value() ? _match->findSurvivor( survivor ) : nullptr; }

    private:
        PROPERTY( Category = "Match", DisplayName = "Killer", Tooltip = "Killer id (catalog) the bot plays" )
        CatalogKey<AsymmetricHorrorKillerDef> _killer{};
        PROPERTY( Category = "Match", DisplayName = "Fixed Step", Min = 0.001, Max = 1.0, Units = s )
        float32 _fixedStep{ 1.0f / 30.0f };
        PROPERTY( Category = "Match", DisplayName = "Seed" )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Match", DisplayName = "Killer Release", Tooltip = "The killer stands still this long after the match opens", Min = 0.0, Units = s )
        Duration _killerReleaseDuration{};
        PROPERTY( Category = "Match", DisplayName = "Stage" )
        AsymmetricHorrorMapLayout _stage{};
        PROPERTY( Category = "Bot", DisplayName = "Bot" )
        AsymmetricHorrorBotRules _botSettings{};
        PROPERTY( Category = "Result", DisplayName = "Escape Reward", Tooltip = "Money the base game gets per escaped survivor", Min = 0 )
        int32 _escapeReward{ 0 };
        PROPERTY( Required, Category = "Sound", DisplayName = "AsymmetricHorrorEventType Sounds", Tooltip = "Sound event per AsymmetricHorrorEventType; an empty value is silent (every key must be written)" )
        EnumArray<AsymmetricHorrorEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Check Passed Sound" )
        hashed_string _checkPassedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Check Failed Sound" )
        hashed_string _checkFailedSound;

        BoundAssetRef<AsymmetricHorrorRulesCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<AsymmetricHorrorMatch> _match; ///< 같은 카탈로그 · 설정으로 새로 연 판에 읽는다(`initializeMatch`)
        PROPERTY( Transient )
        vector<AsymmetricHorrorEvent> _listEvent; ///< 걸음마다 비워 다시 쓰는 알림 그릇
        PROPERTY( RuntimeState )
        uint32 _humanMask{ 0 }; ///< 사람이 잡은 생존자의 비트(생존자 0 은 늘 사람이라 넣지 않는다)
        PROPERTY( RuntimeState )
        AsymmetricHorrorBot _bot{}; ///< 살인마의 기억(본 자리)은 다음 걸음의 추격이 읽는다. 자기 상태 코덱으로 실리고 수치는 `startGame` 이 넣었다
        PROPERTY( RuntimeState )
        vector<AsymmetricHorrorCommand> _listCommand{}; ///< 생존자마다 받아 둔 입력(누름은 다음 걸음이 쓸 때까지 모인다). 수는 판의 생존자 수와 같다(손 본문이 본다)
        PROPERTY( RuntimeState )
        Countdown _killerRelease{};
        PROPERTY( Transient )
        uint8 _bKillerFrozen{ SW_FALSE }; ///< 개발 명령이 세운 살인마 봇
        PROPERTY( Transient )
        uint8 _bSurvivorBotsFrozen{ SW_FALSE }; ///< 개발 명령이 세운 생존자 봇

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<AsymmetricHorrorGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
