/**
 * @file HiddenRoleGameModeComponent.h
 * @brief 숨은 역할 키트(`Game_HiddenRole`)의 디렉터 — 한 판(`HiddenRoleRound`)을 진행합니다.
 * @details 대기 화면에서 희망 역할을 골라 시작하고, 결과가 나면 미니게임을 끝낸다. 호스트가 플레이어 0 이고 접속한 사람이 다음 자리를 받는다(`HiddenRoleNetSessionComponent`).
 *          남은 자리는 봇이다. 클라이언트의 디렉터는 판을 돌리지 않고, 명령을 쌓아 서버에 보내고 가린 판을 받아 보인다.
 *          시나리오: `dev/game/automation/hidden_role/hidden_role.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/HiddenRoleRound.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;

    /** @brief 사람이 판에 내리는 한 번의 명령입니다(서버에 그대로 실린다). */
    ENUM()
    enum class HiddenRoleCommand : uint8
    {
        Choose = 0, ///< 인자: 희망 `HiddenRoleRole`
        Interact,
        Attack,
        Sabotage,
        Vote, ///< 인자: 대상 자리(`HiddenRolePlayer::kSkip` 은 건너뛰기)
        Count,
    };

    /**
     * @class HiddenRoleGameModeComponent
     * @brief 임무와 처치, 신고 · 회의 · 투표, 유령을 진행합니다.
     */
    REFLECT( Category = "HiddenRole", DisplayName = "Hidden Role Game Mode", Tooltip = "Runs a social deduction round: tasks, kills, body reports, meetings, votes, ghosts and proximity voice" )
    class SW_KIT_API HiddenRoleGameModeComponent : public MatchGameModeComponent
    {
    public:
        /** @brief 아직 서버에 보내지 않은 명령 하나입니다. */
        struct CommandEntry
        {
            int32             _argument{ 0 };
            HiddenRoleCommand _command{ HiddenRoleCommand::Interact };
        };

        REFLECT_BODY();

        explicit HiddenRoleGameModeComponent( GameObject& owner );
        ~HiddenRoleGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 대기 화면에서 @p preferred 역할로 판을 엽니다. */
        [[nodiscard]] bool choose( HiddenRoleRole preferred );
        /** @brief 걸음 방향입니다(길이 1 이하). 다음 갱신까지 유지합니다. */
        void               setMoveInput( const float2& direction ) { _local._move = direction; }
        [[nodiscard]] bool interact();
        [[nodiscard]] bool attack();
        [[nodiscard]] bool sabotage();
        /** @brief 회의에서 @p target(-1 은 건너뛰기)에게 투표합니다. */
        [[nodiscard]] bool vote( int32 target );
        /** @brief 로컬 사람이 마이크에 말했습니다. */
        void speak();

        // ---- 여러 사람(`HiddenRoleNetSessionComponent` 가 부른다) ----
        /** @brief 자리 @p seat 의 명령을 실행합니다. 할 수 없으면 false 입니다. */
        [[nodiscard]] bool executeCommand( int32 seat, HiddenRoleCommand command, int32 argument );
        /** @brief 자리 @p seat 의 사람이 말했습니다. */
        void speakAs( int32 seat );
        /** @brief 접속한 사람이 쥔 자리입니다(봇이 몰지 않는다). */
        void setRemoteSeats( uint32 mask ) { _remoteMask = mask; }
        /** @brief 서버: 자리 @p seat 의 사람이 보낸 걸음과 그 입력의 차례 @p sequence 입니다(0 은 받은 입력이 없다). */
        void setRemoteMove( int32 seat, const float2& direction, uint32 sequence );
        /** @brief 서버: 자리 @p seat 의 입력을 어디까지 치렀는지입니다. 상태에 실어 그 사람의 예측을 맞춥니다. */
        NetInputAck findInputAck( int32 seat ) const;
        /**
         * @brief 클라이언트: 서버가 틱 @p serverTick 에 보낸 가린 판을 받습니다. 보이는 사람의 자리는 표본으로 모아 이어 그립니다. @p sendInterval 은 서버가 보내는 간격입니다.
         * @param inputSequence 서버가 내 자리에 건 입력의 차례(0 은 아직 없음)이고, @p servedTicks 는 그 입력으로 흐른 틱 수입니다. 내 자리의 예측을 여기에 맞춥니다.
         */
        void applyReplica( const HiddenRoleRound& round, uint32 serverTick, Duration sendInterval, uint32 inputSequence, uint32 servedTicks );
        /** @brief 클라이언트: 그리는 시각을 월드 서버 시계 @p clock 에 맞춥니다. 프레임에 한 번입니다. */
        void followServerClock( NetClock& clock ) { _local._hostTrack.follow( clock ); }
        /** @brief 클라이언트: 이번 걸음의 예측에 쓴 이동입니다. 서버에 보낼 값입니다. */
        const float2& getPredictedMove() const { return _local._predictedMove; }
        /** @brief 클라이언트: `getPredictedMove` 를 차례 @p sequence 로 보냈습니다. 서버가 그 차례를 돌려주면 어느 예측 틱인지 찾습니다. */
        void                 recordSentInput( uint32 sequence );
        vector<CommandEntry> takeCommands();
        /** @brief 내 자리입니다. 혼자 하거나 호스트면 0 입니다. */
        int32 getLocalSeat() const;

        // ---- 읽기 ----
        bool                   isAcceptingInput() const override { return isAwaitingPlayerCommand(); }
        const HiddenRoleRound& getRound() const { return _round; }
        const HiddenRoleRules& getRules() const { return _rules; }
        /** @brief 사람 @p index 를 그릴 자리입니다. 서버를 따르는 판은 받은 표본 사이를 이은 자리이고(나는 예측한 자리), 스스로 돌리는 판과 안 보이는 사람은 판의 자리입니다. */
        float2 computeShownPosition( int32 index ) const;
        /** @brief 마지막 사건을 화면 문장으로 만듭니다. 없으면 빈 글입니다. */
        string describeEvent() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 내 명령입니다. 클라이언트면 보낼 줄에 세우고, 아니면 바로 실행합니다. */
        [[nodiscard]] bool submitCommand( HiddenRoleCommand command, int32 argument );
        /** @brief 판이 끝났으면 결과를 보이기 시작합니다. */
        FUNCTION( TestCallable )
        void settle();
        void playChanges( HiddenRolePhase before );
        /** @brief 클라이언트: 지금 걸음 입력을 내 자리의 그리는 자리에 바로 적용합니다. 판의 자리는 받은 그대로입니다. */
        void predictLocalPlayer( GameSeconds frameTime );
        /** @brief 받은 표본 사이를 이은 자리입니다. 표본이 없거나 안 보이는 사람이면 판의 자리입니다. */
        float2 computeTrackedPosition( int32 index ) const;
        /** @brief 서버가 따로 있어 판을 스스로 돌리지 않으면 true 입니다. */
        bool isReplica() const;

    private:
        PROPERTY( Required, Category = "Round", DisplayName = "Rules" )
        HiddenRoleRules _rules{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Meeting Sound" )
        hashed_string _meetingSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        /** @brief 이 프로세스만 드는 판 값(걸음 입력 · 넷 예측)입니다. 싣지 않으며 `startGame` 이 통째로 새로 둔다 — 칸을 더해도 초기화가 빠지지 않는다. */
        struct LocalState
        {
            float2               _move{};
            vector<float2>       _listRemoteMove{};     ///< 자리마다 접속한 사람의 걸음
            vector<CommandEntry> _listPendingCommand{}; ///< 클라이언트: 서버에 보낼 명령
            NetPoseTrack         _hostTrack{};          ///< 클라이언트: 서버가 보낸 사람 자리(칸 = 플레이어 번호)
            vector<NetInputAck>  _listInputAck{};       ///< 서버: 자리마다 접속한 사람의 입력을 어디까지 치렀는가
            NetSelfPose          _selfPose{};           ///< 클라이언트: 내 예측 자리
            NetInputTickLog      _sentInputTicks{};     ///< 클라이언트: 보낸 입력의 차례를 쓰기 앞의 예측 틱
            float2               _predictedMove{};
            uint32               _predictedFromTick{ 0 };   ///< 클라이언트: `_predictedMove` 를 쓰기 앞의 예측 틱
            uint8                _bInputServed{ SW_FALSE }; ///< 클라이언트: 서버가 내 입력으로 내 자리를 몰고, 그 입력의 예측 틱을 안다. 아니면 견줄 것이 없어 표본을 따른다
        };

        PROPERTY( CustomSave )
        HiddenRoleRound _round;
        PROPERTY( NoSave )
        LocalState _local{};
        PROPERTY( NoSave )
        uint32 _remoteMask{ 0 };
    };
} // namespace sw
