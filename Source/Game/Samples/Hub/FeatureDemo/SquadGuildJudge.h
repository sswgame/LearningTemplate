/**
 * @file SquadGuildJudge.h
 * @brief 길드 협동 보스의 서버 판정입니다. 사람마다 하루 입장 횟수를 세고, 받은 버튼 기록으로 판을 다시 돌려(`SquadTrial`) 피해와 순위를 정합니다.
 * @details 클라이언트는 버튼만 보낸다. 피해 · 장비 배율 · 남은 횟수는 받지 않는다. 판은 걸음 수로 끝나므로 빨리 보내서 얻는 것이 없고, 느리게 보내는 쪽(슬로 모션)은 벽시계 마감이 막는다.
 *          계정의 입장 횟수는 저장소에 둔다(`ISquadGuildEntryStore` — 입장을 청하고 저장된 답이 오면 판을 연다). 여기 든 진행은 그 사본이다.
 *          계정 없는 접속(개발 접속 · 리슨 호스트)은 연결이 사람이라 남길 곳이 없어 메모리에서만 센다(`start`). 가장 좋은 피해는 이 서버가 떠 있는 동안만 든다(순위표의 점수는 저장된다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/SquadTrial.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Samples/Hub/FeatureDemo/ISquadGuildEntryStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 자리 행동 번호입니다(선 위의 값이라 뒤에만 더한다). */
    ENUM()
    enum class SquadGuildCommand : uint8
    {
        Start = 0,
        Input, ///< 인자는 `SquadInputRun::pack`
    };

    /** @brief 길드 보스 한 판의 규칙입니다. 가리키는 데이터는 씬의 시연(`SquadBattleDemoComponent`)이 들고, 그 프레임 안에서만 씁니다. */
    struct SquadGuildRules
    {
        const SquadBattleDef*        _pSetup{ nullptr };
        const WeaponCatalog*         _pWeapons{ nullptr };
        const ProjectileCatalog*     _pProjectiles{ nullptr };
        const ElementChart*          _pElements{ nullptr };
        const PeriodicProgressRules* _pProgressRules{ nullptr };
        hashed_string                _allowanceID{}; ///< 한 번 들어갈 때 쓰는 횟수
        SquadBattle::Modifiers       _modifiers{};
        Duration                     _timeLimit{};
        uint32                       _seed{ 0 };
    };

    /** @brief 겨루는 사람의 열쇠입니다. 계정이 있으면 다시 접속해도 같은 사람이고, 없으면(개발 접속 · 리슨 호스트) 연결이 사람입니다. */
    struct SquadContenderKey
    {
        static constexpr int32 kHostConnection = -1;

        uint64 _accountID{ 0 };
        int32  _connectionID{ kHostConnection };

        static SquadContenderKey make( uint64 accountID, int32 connectionID ) { return SquadContenderKey{ accountID, accountID != 0 ? kHostConnection : connectionID }; }

        bool operator==( const SquadContenderKey& other ) const { return _accountID == other._accountID && _connectionID == other._connectionID; }
    };

    /** @brief 서버가 한 사람에게 알리는 값입니다. */
    struct SquadGuildNetState
    {
        static constexpr StateFormatDesc kFormat{ "SGNT" };

        uint32 _runNumber{ 0 }; ///< 받아들인 입장의 수 — 늘면 클라이언트가 판을 연다
        int32  _tryCount{ 0 };  ///< 오늘 남은 입장
        int32  _bestDamage{ 0 };
        int32  _rank{ 0 }; ///< 기록이 없으면 0

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.value( _runNumber );
            io.value( _tryCount );
            io.value( _bestDamage );
            io.value( _rank );
            io.validate( _tryCount >= 0 && _bestDamage >= 0 );
            io.validate( _rank >= 0 );
            io.end();
        }
    };

    /** @brief 끝난 판 하나의 점수입니다. */
    struct SquadGuildScore
    {
        uint64 _accountID{ 0 };
        int32  _damage{ 0 };
    };

    /** @brief 서버의 길드 보스 장부입니다. */
    class SquadGuildJudge
    {
    public:
        void reset();

        /** @brief @p key 의 입장 하나를 쓰고 판을 엽니다. 이미 도는 판이 있거나 남은 횟수가 없으면 false 이고 아무것도 바뀌지 않습니다. @p closeTime 까지 끝나지 않은 판은 그때의 피해로 닫습니다. */
        [[nodiscard]] bool start( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day, MonotonicNanoseconds closeTime );
        /** @brief 계정 @p key 의 저장 기록을 아직 청하지 않았으면 청했다고 적고 true 입니다. */
        [[nodiscard]] bool markLoadRequested( const SquadContenderKey& key );
        /** @brief 저장소에 입장 하나를 청해도 되면(도는 판 · 맡긴 청이 없고, 남은 횟수가 있고, 데이터로 판이 선다) 청함을 적고 true 입니다. */
        [[nodiscard]] bool beginEntry( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day );
        /** @brief 저장소의 답을 적습니다. 입장을 써 저장했으면 판을 엽니다(`start` 와 같다). 답하지 못했으면 청만 풀고 진행은 그대로입니다. */
        void applyEntry( const SquadGuildRules& rules, const SquadGuildEntryResult& result, MonotonicNanoseconds closeTime );
        /** @brief 도는 판에 버튼 기록을 넣습니다. 판이 없으면 버립니다. */
        void applyInput( const SquadGuildRules& rules, const SquadContenderKey& key, const SquadInputRun& run );
        /** @brief 마감이 지난 판을 닫습니다. */
        void closeExpired( MonotonicNanoseconds now );
        /** @brief 서버가 직접 돌린 판(리슨 호스트)의 피해를 적습니다. */
        void recordDamage( const SquadContenderKey& key, int32 damage );
        /** @brief 계정 없이 접속했다가 나간 사람을 지웁니다. 연결 번호는 다시 쓰이므로 다음 사람이 그 횟수를 물려받지 않게 합니다. */
        void removeDeparted( const vector<optional<SquadContenderKey>>& listSeated );

        SquadGuildNetState makeState( const SquadGuildRules& rules, const SquadContenderKey& key, int64 day ) const;
        int32              getBestDamage( const SquadContenderKey& key ) const;
        /** @brief 가장 좋은 피해의 순위(1 부터)입니다. 기록이 없으면 0 입니다. */
        int32 getRank( const SquadContenderKey& key ) const;
        /** @brief 지난 호출 뒤에 끝난 판의 점수입니다. */
        vector<SquadGuildScore> takeScores();

    private:
        struct Contender
        {
            SquadContenderKey    _key{};
            PeriodicProgress     _progress{};
            SquadTrial           _trial{};
            MonotonicNanoseconds _closeTime{};
            uint32               _runNumber{ 0 };
            int32                _bestDamage{ 0 };
            uint8                _bLoadRequested{ SW_FALSE };
            uint8                _bEntryPending{ SW_FALSE }; ///< 저장소에 맡긴 입장 청의 답을 기다린다
        };

        Contender& getOrCreateContender( const SquadContenderKey& key );
        /** @brief @p contender 의 판을 열고 번호를 올립니다. 데이터가 맞지 않으면 false 입니다. */
        [[nodiscard]] static bool openTrial( Contender& contender, const SquadGuildRules& rules, MonotonicNanoseconds closeTime );
        void                      finishTrial( Contender& contender );

    private:
        vector<Contender>       _listContender{};
        vector<SquadGuildScore> _listScore{};
    };
} // namespace sw
