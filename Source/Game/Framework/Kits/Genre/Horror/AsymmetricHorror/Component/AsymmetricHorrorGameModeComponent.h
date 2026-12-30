/**
 * @file AsymmetricHorrorGameModeComponent.h
 * @brief 비대칭 공포 키트(`Game_AsymmetricHorror`)의 디렉터 — 생존자 여럿 대 살인마 한 판을 진행합니다. 규칙은 키트의 판(`AsymmetricHorrorMatch`), 무대는 씬 데이터(`AsymmetricHorrorMapLayout`),
 *        살인마와 사람이 없는 생존자는 봇(`AsymmetricHorrorBot`)입니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_AsymmetricHorror`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          생존자 0 은 늘 사람이고, 나머지는 그 생존자의 입력이 처음 온 때부터 사람이 잡는다(한 화면 협동의 중간 참가) — 그 전에는 봇이다. 자동 플레이면 모두 봇이다.
 *          판이 끝나면 결과를 잠시 보이고 미니게임을 `win` · `draw` · `lose` 로 끝낸다. 자리는 모두 절대 자리다.
 *          넷 세션이 열려 있으면 서버(리슨 호스트)가 판 스냅샷(`AsymmetricHorrorSnapshot`)을 간격(`_netSendInterval`)마다, 판이 끝난 걸음에는 간격과 무관하게 보낸다(`MatchNetSession`).
 *          클라이언트는 자기 판을 그대로 돌리고 받은 마지막 스냅샷만 든다 — 화면용으로 양자화한 값이라 판 상태로 복원하지 않는다.
 *          시나리오: `dev/game/automation/asymmetric_horror/asymmetric_horror_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorBot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorMatch.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"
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

        static constexpr int32 kPlayer = 0; ///< 늘 사람이 잡는 생존자(카메라 · 감시 값의 주인)

        explicit AsymmetricHorrorGameModeComponent( GameObject& owner );
        ~AsymmetricHorrorGameModeComponent() override;

        /** @brief 넷 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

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
        /** @brief 무대의 자리(절대)를 형식으로 감쌉니다. */
        static AbsolutePosition toAbsolute( const float3& stagePosition ) { return AbsolutePosition{ stagePosition }; }
        /** @brief 전원까지 남은 발전기 수입니다(전원이 들어왔으면 0). */
        int32 countRemainingGenerators() const { return requireMatch().countRemainingGenerators(); }
        /** @brief 서버가 보낸 마지막 스냅샷의 틱입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "AsymmetricHorrorNet.SnapshotTick", Tooltip = "Tick of the last match snapshot received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const;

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
        FUNCTION( TestCallable )
        const AsymmetricHorrorSurvivor* findSurvivor( int32 survivor ) const { return _match.has_value() ? _match->findSurvivor( survivor ) : nullptr; }
        /** @brief 사람이 잡은 생존자이면 true 입니다. */
        FUNCTION( TestCallable )
        bool isHuman( int32 survivor ) const;
        FUNCTION( TestCallable )
        int32 getCompletedGenerators() const { return requireMatch().getCompletedGeneratorCount(); }
        FUNCTION( TestCallable )
        int32 countOpenGates() const;
        FUNCTION( TestCallable )
        int32 countEscaped() const { return countState( SurvivorState::Escaped ); }
        FUNCTION( TestCallable )
        int32 countSacrificed() const { return countState( SurvivorState::Sacrificed ); }
        FUNCTION( TestCallable )
        bool isEveryGatePowered() const { return requireMatch().isEveryGatePowered(); }
        /** @brief 생존자 0 이 하고 있는 일(`SurvivorActivity`)입니다. */
        FUNCTION( TestCallable )
        SurvivorActivity getPlayerActivity() const;

    private:
        PROPERTY( Category = "Match", DisplayName = "Killer", Tooltip = "Killer id (catalog) the bot plays" )
        CatalogKey<AsymmetricHorrorKillerDef> _killer{};
        PROPERTY( Category = "Match", DisplayName = "Fixed Step", Min = 0.001, Max = 1.0, Units = s )
        float32 _fixedStep{ 1.0f / 30.0f };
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
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two snapshots the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 200 ) };

        PROPERTY( RuntimeState )
        uint32                                      _humanMask{ 0 }; ///< 사람이 잡은 생존자의 비트(생존자 0 은 늘 사람이라 넣지 않는다)
        BoundAssetRef<AsymmetricHorrorRulesCatalog> _pCatalog;
        PROPERTY( CustomSave )
        optional<AsymmetricHorrorMatch> _match; ///< 같은 카탈로그 · 설정으로 새로 연 판에 읽는다(`initializeMatch`)
        PROPERTY( NoSave )
        vector<AsymmetricHorrorEvent> _listEvent; ///< 걸음마다 비워 다시 쓰는 알림 그릇
        PROPERTY( RuntimeState )
        AsymmetricHorrorBot _bot{}; ///< 살인마의 기억(본 자리)은 다음 걸음의 추격이 읽는다. 자기 상태 코덱으로 실리고 수치는 `startGame` 이 넣었다
        PROPERTY( RuntimeState )
        vector<AsymmetricHorrorCommand> _listCommand{}; ///< 생존자마다 받아 둔 입력(누름은 다음 걸음이 쓸 때까지 모인다). 수는 판의 생존자 수와 같다(손 본문이 본다)
        PROPERTY( RuntimeState )
        Countdown _killerRelease{};
        PROPERTY( NoSave )
        uint8 _bKillerFrozen{ SW_FALSE }; ///< 개발 명령이 세운 살인마 봇
        PROPERTY( NoSave )
        MatchNetSession<AsymmetricHorrorSnapshot> _session{}; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<AsymmetricHorrorGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
