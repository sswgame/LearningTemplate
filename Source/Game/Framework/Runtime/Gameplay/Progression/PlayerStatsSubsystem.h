/**
 * @file PlayerStatsSubsystem.h
 * @brief 플레이어의 통계 · 업적 · 플랫폼 서비스를 한 줄로 잇는 게임 인스턴스 서브시스템입니다 — 게임이 통계를 올리면(`requireStats().increment`) 업적이 풀리고 플랫폼이 받습니다.
 * @details - 통계 · 업적 정의는 팩 gamesettings 의 `statCatalog`(`*.stats.xml`)다. 적지 않은 게임에는 아무 일도 하지 않는다(`isActive` 가 false).
 *          - 플랫폼은 지금 SDK 없는 로컬 구현(`LocalPlatformServices`, 사용자 설정 파일 옆 `platform/<게임>/`) 하나다. 스팀은 SDK 를 쥔 플러그인이 `IPlatformServices` 를
 *            구현해 같은 자리에 넣는다(라이선스 · 외부 계정이라 저장소가 링크하지 않는다).
 *          - 통계와 푼 업적은 플랫폼의 클라우드 파일(`stats.bin` · `achievements.bin`)로 저장한다 — 스팀 게임이 진행을 Steam Cloud 에 두는 것과 같은 길이고,
 *            로컬 구현은 그 파일을 폴더에 둔다. 기동에서 읽고, 업적이 풀릴 때와 종료 때 쓴다.
 *          - 플랫폼을 받은 호스트에서만 선다(`setPlatform` — 게임 인스턴스가 사용자 설정 파일이 있는 클라이언트에만 넣는다). 전용 서버는 플레이어 통계를 갖지 않는다(서버 권위 통계는 순위표 키트의 몫이다).
 *          언리얼 `IOnlineStats` · `IOnlineAchievements` 를 잇는 게임 인스턴스 서브시스템, 유니티 `Social` 의 자리다(기억에 의존).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementTracker.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

namespace sw
{
    struct GameSettings;

    class GameModeComponent;
    class LocalPlatformServices;

    /**
     * @class PlayerStatsSubsystem
     * @brief 통계 · 업적 · 플랫폼의 소유자입니다. 게임 스레드에서 씁니다(`game::findSubsystem<PlayerStatsSubsystem>()`).
     */
    class SW_GAME_API PlayerStatsSubsystem final : public GameInstanceSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 플랫폼 통계 · 업적이다. 규칙이 읽지 않는다
        SW_SUBSYSTEM_NAME( "PlayerStats", MemoryTag::Game );
        static constexpr const utf8* kStatsCloudFile        = "stats.bin";
        static constexpr const utf8* kAchievementsCloudFile = "achievements.bin";

        /** @param settings 팩 설정입니다. 게임 인스턴스의 칸이라 이 객체보다 오래 삽니다. */
        explicit PlayerStatsSubsystem( const GameSettings& settings );
        ~PlayerStatsSubsystem() override;

        PlayerStatsSubsystem( const PlayerStatsSubsystem& )            = delete;
        PlayerStatsSubsystem& operator=( const PlayerStatsSubsystem& ) = delete;

        /**
         * @brief 쓸 플랫폼 @p platform 을 받습니다(소유한다). 저장 자리는 호스트가 정한다 — 게임 인스턴스가 기동(`initializeSubsystem`) 앞에 사용자 설정 파일 옆 폴더의 플랫폼을 넣고,
         *        테스트는 같은 입구로 임시 폴더의 플랫폼을 넣는다. 받지 못한 호스트(전용 서버)에서는 통계도 진행 파일도 서지 않는다.
         */
        void setPlatform( unique_ptr<LocalPlatformServices> platform );

        // Subsystem - 카탈로그를 적었는데 읽지 못하거나 업적이 없는 통계를 보면 실패다(통계 없이 조용히 돌지 않는다).
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

        /** @brief 플랫폼의 모아 둔 쓰기를 내보냅니다. 게임 인스턴스가 프레임마다 부릅니다. */
        void update();
        /** @brief 통계와 푼 업적을 플랫폼 클라우드 파일로 씁니다. 실패하면 false 입니다(경고). 이 실행이 읽지 못한 파일은 `discardRefusedStats` 전에는 쓰지 않습니다. */
        bool save();
        /**
         * @brief 이 실행이 읽지 못했거나 틀려서 거절한 통계 · 업적 파일(`stats.bin` · `achievements.bin`)을 버리기로 합니다 — 다음 `save` 가 지금 값으로 덮습니다.
         * @details 진행 파일의 `discardRefusedProgress` 와 같은 자리다. 부르지 않으면 그 파일은 실행마다 거절되고 통계 · 업적이 저장되지 않는다.
         *          사용자가 그 기록을 버리기로 했을 때만 부른다 — 되돌릴 수 없는 버리기라 저장 길에 섞지 않고 따로 부르는 입구로 둔다(Steam `ISteamUserStats::ResetAllStats` 와 같은 자리, 기억).
         */
        void discardRefusedStats();
        // 진행 파일은 상태 형식(`SW_DECLARE_STATE_IO`)으로만 쓰고 읽는다 — 바이트를 받는 입구는 private 이라 손으로 짠 글을 넣을 수 없다.
        // 파일 이름은 디렉터의 씬 칸(`GameModeComponent::getProgressFile`)에서만 온다 — 이름 글을 받는 입구도 private 이라 키트가 상수 이름을 적을 수 없다
        // (키트 상수면 같은 키트의 둘째 게임이 첫 게임의 진행을 읽는다).
        /**
         * @brief 상태 @p state 를 판 @p gameMode 의 진행 파일로 씁니다. 플랫폼이 서지 않았거나 이름이 틀리거나(`findProgressFileName`) 실을 수 없으면 false 입니다.
         * @details 이 실행이 거절한 파일(`readProgress` 가 false 였거나 키트가 `refuseProgress` 로 알렸다)도 쓰지 않고 false 다 — 새 빌드가 남겼거나 고칠 수 있는 파일을 빈 진행으로 덮지 않는다.
         *          키트마다 "읽었나" 깃발을 들지 않게 여기 한 곳이 기억한다(`readStateFile`). 사용자가 진행을 일부러 비울 때는 `discardRefusedProgress` 뒤에 쓴다.
         */
        template <typename TState>
        [[nodiscard]] bool writeProgress( const GameModeComponent& gameMode, const TState& state )
        {
            const string_view fileName = findProgressFileName( gameMode );
            return fileName.empty() == false && writeStateFile( fileName, state );
        }
        /**
         * @brief 판 @p gameMode 의 진행 파일을 @p inoutState 로 읽습니다. 플랫폼이 서지 않았거나 파일이 없으면 그대로 두고 true 입니다.
         *        이름이 틀렸거나, 플랫폼이 있는 파일을 읽지 못했거나, 파일이 틀렸으면 false 이고 상태는 그대로입니다.
         */
        template <typename TState>
        [[nodiscard]] bool readProgress( const GameModeComponent& gameMode, TState& inoutState )
        {
            const string_view fileName = findProgressFileName( gameMode );
            return fileName.empty() == false && readStateFile( fileName, inoutState );
        }
        /**
         * @brief 판 @p gameMode 의 진행 파일을 거절한 것으로 적습니다 — 이 실행의 `writeProgress` 가 그 파일을 덮지 않습니다.
         * @details 바이트는 읽혔지만(`readProgress` 가 true) 키트의 데이터와 맞지 않아 쓰지 않기로 한 판정(강화 카탈로그에 없는 랭크, 판에 없는 시설의 NPC)을 받는 입구다.
         *          상태 검사가 거절한 파일은 `readProgress` 가 스스로 적으므로 부르지 않는다.
         */
        void refuseProgress( const GameModeComponent& gameMode );
        /** @brief 판 @p gameMode 의 거절한 진행 파일을 버리기로 합니다 — 다음 `writeProgress` 가 그 파일을 덮습니다. 사용자가 진행을 일부러 비울 때만 부릅니다. */
        void discardRefusedProgress( const GameModeComponent& gameMode );
        /**
         * @brief 판 @p gameMode 의 진행 파일 이름입니다. 칸이 비었거나, 클라우드 슬롯 이름 규칙 밖이거나, 통계 · 업적 파일 이름이면 오류(`PlayerStatsSubsystem.ProgressFileInvalid`)를 남기고 빈 글입니다.
         * @details 플랫폼이 서지 않은 실행에서도 본다 — 칸을 빠뜨린 씬이 저장 없는 실행에서 조용히 지나가지 않는다.
         *          진행을 저장하는 디렉터는 `startGame` 에서 이것이 빈 글이면 판을 열지 않는다(`requirePlayerState` 와 같은 자리 — 열어 두면 저장 없이 돌다 진행을 잃는다).
         */
        [[nodiscard]] static string_view findProgressFileName( const GameModeComponent& gameMode );

        /** @brief 통계 카탈로그를 적은 게임이고 이 호스트에서 섰으며 카탈로그가 열려 있으면 true 입니다. 아니면 `requireStats` · `requireAchievements` 는 멈춥니다(먼저 이것을 본다). */
        bool isActive() const { return _stats.has_value(); }
        /** @brief 통계입니다. 열려 있지 않으면 오류를 남기고 멈춥니다(`isActive` 로 먼저 본다). */
        PlayerStats& requireStats()
        {
            if ( _stats.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_stats;
        }
        const PlayerStats& requireStats() const
        {
            if ( _stats.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_stats;
        }
        /** @brief 업적 추적기입니다. 열려 있지 않으면 오류를 남기고 멈춥니다(`isActive` 로 먼저 본다). */
        const AchievementTracker& requireAchievements() const
        {
            if ( _achievements.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_achievements;
        }
        /** @brief 로컬 플랫폼입니다(감시 값 · 개발 명령이 플랫폼 쪽 상태를 본다). 서지 않았으면 nullptr 입니다. */
        const LocalPlatformServices* findLocalPlatform() const { return _pPlatform.get(); }
        /** @brief 통계 · 업적 정의입니다. 서지 않았으면 nullptr 입니다. */
        const StatCatalog* findCatalog() const { return _catalog.findBound(); }

    private:
        /** @brief 이 실행이 읽지 못한 파일(`readStateFile` 이 false)이면 쓰지 않고 false 입니다 — 통계 · 업적 파일도 같은 길이라 읽지 못한 파일을 빈 상태로 덮지 않는다. */
        template <typename TState>
        [[nodiscard]] bool writeStateFile( string_view fileName, const TState& state )
        {
            vector<uint8> bytes;
            return isProgressFileRefused( fileName ) == false && StateIO::writeBytes( state, bytes ) && writeProgressFile( fileName, std::move( bytes ) );
        }
        /**
         * @brief 플랫폼이 서지 않았거나 파일이 없으면 그대로 두고 true 입니다. 플랫폼이 있는 파일을 읽지 못했거나(`ReadResult::Invalid`) 파일이 틀렸으면 false 이고,
         *        그 파일은 이 실행의 `writeStateFile` 이 덮지 않습니다(결과를 여기 한 곳이 적는다).
         */
        template <typename TState>
        [[nodiscard]] bool readStateFile( string_view fileName, TState& inoutState )
        {
            vector<uint8>    bytes;
            const ReadResult result = readProgressFile( fileName, bytes );
            bool             bKept  = result == ReadResult::Missing;
            if ( result == ReadResult::Read )
            {
                Archive archive( bytes.data(), bytes.size() );
                bKept = inoutState.readState( archive );
            }
            recordProgressRead( fileName, bKept );
            return bKept;
        }
        [[nodiscard]] bool writeProgressFile( string_view fileName, vector<uint8> bytes );
        /** @brief 이 실행이 진행 파일 @p fileName 의 읽기를 거절했으면 true 입니다. */
        [[nodiscard]] bool isProgressFileRefused( string_view fileName ) const;
        /** @brief 진행 파일 @p fileName 을 읽은 결과를 적습니다(읽혔거나 없었으면 거절 목록에서 뺀다). */
        void recordProgressRead( string_view fileName, bool bRead );
        /** @brief 플랫폼의 읽기 결과 그대로입니다(`IPlatformServices::readCloudFile`). 플랫폼이 서지 않았으면 `Missing` 이고, 읽었을 때만 @p outBytes 에 바이트가 있습니다. */
        [[nodiscard]] ReadResult readProgressFile( string_view fileName, vector<uint8>& outBytes );
        /**
         * @brief 통계 · 업적을 @p catalog(묶인 판)로 새로 엽니다(값은 비어 있다 — 부르는 쪽이 `loadFromPlatform` 한다). 업적 정의가 틀리면 오류를 남기고 false 이며, 이때 통계 · 업적은 닫힌 채다.
         * @details 닫힌 동안 `save` 는 false 를 돌려 플랫폼 파일을 빈 상태로 덮지 않는다.
         */
        [[nodiscard]] bool openCatalog( const StatCatalog& catalog );
        /** @brief 통계 · 업적을 닫습니다(추적기가 통계를 듣고 있어 추적기를 먼저 닫는다). */
        void closeCatalog();
        void loadFromPlatform();
        void onAchievementUnlocked( const AchievementDef& achievement );

    private:
        const GameSettings&               _settings;
        SharedAssetBinding<StatCatalog>   _catalog;      ///< 연 카탈로그와 통계 · 업적이 가리키는 판 — 다시 읽히면 `update` 가 새 판에 다시 묶는다
        unique_ptr<LocalPlatformServices> _pPlatform;    ///< 게임 코드는 `IPlatformServices` 로만 부른다(추적기 · 클라우드 파일). 스토어 SDK 플러그인이 생기면 이 칸의 형식을 넓힌다
        optional<PlayerStats>             _stats;        ///< 카탈로그가 열려 있는 동안만 있다. 다시 읽힌 카탈로그는 새로 만든다
        optional<AchievementTracker>      _achievements; ///< `_stats` 를 듣는다 - 뒤에 선언해 먼저 사라진다
        Subscription                      _unlockSubscription;
        vector<string>                    _listRefusedProgressFile; ///< 이 실행이 거절한 파일 이름(진행 파일 · 통계 · 업적) — `writeStateFile` 이 덮지 않는다
    };
} // namespace sw
