/**
 * @file SquadGuildNetSessionComponent.h
 * @brief 같은 오브젝트의 분대전 시연(`SquadBattleDemoComponent`)의 길드 협동 보스를 서버가 판정하게 합니다. 자리마다 버튼 기록을 받아 `SquadGuildJudge` 가 다시 돌리고, 끝난 판을 순위표에 냅니다.
 * @details 클라이언트는 입장을 요청하고, 서버가 받아들인 뒤에 자기 화면의 판을 같은 규칙으로 돌리며 버튼을 보낸다. 화면의 피해는 예측이고 순위 · 가장 좋은 피해 · 남은 횟수는 서버가 보낸 값이다.
 *          계정의 하루 입장은 저장소에 남는다(`ISquadGuildEntryStore`) — 입장을 청한 뒤 저장된 답이 와야 판이 열린다.
 *          사람은 접속 주체(계정)로만 정한다. 넷 판의 배율은 씬 데이터뿐이다 — 낀 장비는 클라이언트의 값이라 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Samples/Hub/FeatureDemo/SquadGuildJudge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    REFLECT( Category = "FeatureDemo", DisplayName = "Squad Guild Net Session", Tooltip = "Server judge of the guild boss of the squad battle demo on the same object" )
    class SquadGuildNetSessionComponent : public SeatNetSessionComponent
    {
    public:
        REFLECT_BODY();

        explicit SquadGuildNetSessionComponent( GameObject& owner );
        ~SquadGuildNetSessionComponent() override;

        void onEndPlay() override;

        /** @brief 클라이언트: 입장을 요청합니다. 서버가 받아들이면 시연의 판이 열립니다. */
        void submitStart();
        /** @brief 클라이언트: 화면의 판이 한 걸음 나아간 버튼을 적습니다. */
        void recordStep( uint32 buttonMask );
        /** @brief 화면의 길드 보스 판이 끝났습니다. 클라이언트는 남은 기록을 보내고, 호스트는 피해 @p damage 를 장부에 적습니다. */
        void finishRound( int32 damage );

        /** @brief 오늘 남은 입장입니다(클라이언트가 서버에서 받은 값). */
        int32 getTryCount() const { return _state._tryCount; }
        int32 getBestDamage() const;
        int32 getRank() const;

    protected:
        int32   getSeatCount() const override { return _seatCount; }
        void    updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) override;
        void    writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) override;
        void    updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) override;
        float32 computeVoiceGain( int32 /*speaker*/, int32 /*listener*/ ) const override { return 0.0f; }

    private:
        void applyState( const SquadGuildNetState& state );
        /** @brief 서버: 저장소의 답을 판정에 적고, 새로 앉은 계정의 기록 읽기를 맡깁니다. */
        void updateEntries( const SquadGuildRules& rules, MonotonicNanoseconds now );
        /** @brief 서버: 자리 @p key 의 입장 청 하나입니다. 계정은 저장소를 거치고, 계정 없는 접속은 바로 엽니다. */
        void startEntry( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day, MonotonicNanoseconds now );
        /** @brief 끝난 판의 점수를 계정의 이름으로 순위표에 냅니다. 계정 없는 접속은 내지 않습니다. */
        void reportScores();

    private:
        PROPERTY( Category = "Network", DisplayName = "Seat Count", Min = 2, Max = 16 )
        int32 _seatCount{ 8 };
        PROPERTY( NoSave )
        uint8 _bHasState{ SW_FALSE };
        PROPERTY( NoSave )
        uint8 _bStartQueued{ SW_FALSE }; ///< 클라이언트: 아직 보내지 않은 입장 요청
        PROPERTY( NoSave )
        uint8 _bStartRequested{ SW_FALSE }; ///< 클라이언트: 답을 기다리는 입장 요청. 다시 접속해 받은 옛 판을 열지 않게 한다
        PROPERTY( Category = "Squad", DisplayName = "Input Grace", Units = s, Min = 0.0, Tooltip = "Extra time after the guild time limit before the server closes a run whose input stopped" )
        Duration _inputGrace{ Duration::fromSeconds( 5 ) };
        PROPERTY( Category = "Squad", DisplayName = "Leaderboard", Tooltip = "Board that receives the judged damage of each run; empty keeps the ranking in this server only" )
        string _boardID{};

        PROPERTY( NoSave )
        SquadGuildJudge _judge{};
        PROPERTY( NoSave )
        vector<optional<SquadContenderKey>> _listSeatKey{}; ///< 서버: 자리마다 앉은 사람
        PROPERTY( NoSave )
        shared_ptr<SquadGuildEntryInbox> _pEntryInbox{}; ///< 서버: 저장소 일의 답. 판을 내리면 버린다(남은 일은 제 편지함에 쓰고 끝난다)
        PROPERTY( NoSave )
        SquadInputRecorder _recorder{};
        PROPERTY( NoSave )
        SquadGuildNetState _state{}; ///< 클라이언트: 마지막으로 받은 값
    };
} // namespace sw
