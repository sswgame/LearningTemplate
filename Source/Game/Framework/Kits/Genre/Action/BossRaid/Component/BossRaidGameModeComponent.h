/**
 * @file BossRaidGameModeComponent.h
 * @brief 레이드 키트(`Game_BossRaid`)의 디렉터 — 출정 준비(직업 · 트라이포드 · 각인 · 보석)와 관문 한 판(`BossRaidEncounter`)을 진행합니다.
 * @details 준비 화면에서 위아래로 칸을 고르고 좌우로 바꾸며, 출정 칸에서 확인하면 판이 열립니다. 토벌하면 `Win`, 전멸하면 `Lose` 로 끝냅니다.
 *          시나리오: `dev/game/automation/boss_raid/`.
 *          넷 세션이 열려 있으면 서버(리슨 호스트)의 판이 정본이라 사람 여럿이 같은 보스 · 단계 · 보상을 본다(`MatchNetSession`). 서버는 판(`BossRaidSnapshot`)을 간격(`_netSendInterval`)마다, 끝난 걸음에는
 *          간격과 무관하게 보낸다. 호스트는 공격대 0 번이고 원격 사람은 온 차례대로 1 번부터 맡아 그 조작(`BossRaidMemberInput`)이 호스트 판의 그 공격대원을 몬다. 자동 플레이를 켠 사람과 떠난 사람의
 *          자리는 동료 판단이 다시 맡는다. 준비 화면(관문 · 편성)은 호스트가 고른다(공격대장이 관문을 정하는 로스트아크와 같다).
 *          shortcut: 원격 사람의 직업 · 갈래는 호스트가 정한 편성의 동료 자리 그대로다, 준비 화면을 사람마다 따로 복제할 때 자리별 빌드를 싣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/Component/PreparedMatchGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidEncounter.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidProgress.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"
#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"
#include "Game/Framework/Runtime/Base/Network/RemoteSeatTable.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BossRaidRowOps;

    /**
     * @class BossRaidGameModeComponent
     * @brief 준비 → 관문 → 결과(순위 · 최우수 선수)를 진행합니다.
     */
    REFLECT( Category = "BossRaid", DisplayName = "Boss Raid Game Mode", Tooltip = "Runs a four person raid: pick class, skill branches, engravings and gems, then stagger, counter and survive the boss gimmicks. With an open net session the host is the authority and each joined client drives one party member" )
    class SW_KIT_API BossRaidGameModeComponent : public PreparedMatchGameModeComponent
    {
    public:
        /** @brief 준비 화면의 칸 하나입니다. */
        struct Row
        {
            hashed_string         _group{};         ///< 트라이포드 묶음
            int32                 _index{ 0 };      ///< 스킬 · 각인 번호
            const BossRaidRowOps* _pOps{ nullptr }; ///< 칸 종류의 글 · 넘기기입니다(.cpp 의 `BossRaidGameModeComponent::RowOps` 줄)
        };

        REFLECT_BODY();

        explicit BossRaidGameModeComponent( GameObject& owner );
        ~BossRaidGameModeComponent() override;

        /** @brief 넷 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 화면의 칸을 @p step 만큼 옮깁니다. */
        void moveRow( int32 step );
        /** @brief 고른 칸의 값을 @p step 방향으로 넘깁니다. */
        void changeRow( int32 step );
        /** @brief 출정 칸에서 판을 엽니다. 다른 칸에서는 아무것도 하지 않습니다. */
        void confirm();
        /** @brief 이동 방향입니다(길이 1 이하). 다음 갱신까지 유지합니다. */
        void setMoveInput( const float2& move ) { _command._move = move; }
        void pressSkill( int32 slot ) { _command._skillSlot = slot; }
        void pressItem( int32 slot ) { _command._itemSlot = slot; }
        void pressIdentity() { _command._bIdentity = true; }
        void pressSummon() { _command._bSummon = true; }

        // ---- 여러 사람(호스트의 판이 정본, `BossRaidSnapshot.h`) ----
        /** @brief 서버가 보낸 판 가운데 마지막으로 받아 본 것의 차례입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.SnapshotTick", Tooltip = "Tick of the last raid state received from the host (no value on the host or in a solo raid)" )
        optional<int32> findNetSnapshotTick() const;
        /** @brief 호스트가 준 내 공격대원 번호입니다. 호스트의 판을 받은 적이 없으면 값이 없습니다. */
        FUNCTION( Watch = "BossRaidNet.LocalMember", Tooltip = "Party member the host gave this client (no value on the host or in a solo raid)" )
        optional<int32> findNetLocalMember() const;

        // ---- 읽기 ----
        const BossRaidEncounter& getEncounter() const { return _encounter; }
        const BossRaidCatalog*   findCatalog() const { return _pCatalog.get(); }
        int32                    getRow() const { return _row; }
        /** @brief 이 기계의 사람이 맡은 공격대원입니다. 혼자 하는 판과 호스트는 0 이고, 호스트를 따르는 판은 호스트가 준 자리입니다(자리를 못 받았으면 0 번을 본다). */
        int32 getLocalMember() const { return _localMember; }
        /** @brief 공격대원 @p index 를 그릴 자리입니다. 호스트를 따르는 판은 받은 표본 사이를 이은 자리이고(내 공격대원은 예측한 자리), 스스로 돌리는 판은 규칙의 자리입니다. 아래 둘도 같습니다. */
        float2 computeShownMemberPosition( int32 index ) const;
        float2 computeShownBossPosition() const;
        float2 computeShownBossFacing() const;
        /** @brief 준비 화면의 칸들입니다. */
        vector<Row> collectRows() const;
        /** @brief 칸 @p row 의 보일 글입니다. 자리 밖이면 빈 글입니다. */
        string findRowLabel( int32 row ) const;
        /** @brief 끝난 판의 순위 · 최우수 선수 글입니다. 끝나지 않았으면 빈 글입니다. */
        string findResultLine() const;

        FUNCTION( Watch = "BossRaid.Gold", Tooltip = "Gold earned from weekly gate rewards" )
        optional<int32> findGold() const;
        FUNCTION( Watch = "BossRaid.ItemLevel", Tooltip = "Party item level that gates require" )
        optional<int32> findItemLevel() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        [[nodiscard]] bool startEncounter() override;
        void               updateEncounter( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        struct RowOps; ///< 칸 종류마다의 글 · 넘기기 줄(.cpp)

        /** @brief 클라이언트: 새로 온 판을 덮고, 조작을 올리고, 내 공격대원을 그 조작으로 바로 움직여 보입니다. */
        void followHost( const BossRaidSnapshot& snapshot, GameSeconds frameTime );
        /** @brief 클라이언트: 모인 조작을 때(`MatchInputPacer`)에 맞춰 올립니다. */
        void sendChangedInput();
        /** @brief 호스트: 떠난 사람의 공격대원을 동료 판단에 돌려주고 받은 조작을 겁니다. */
        void applyRemoteInputs();
        /** @brief 호스트: 판을 연결마다 보냅니다. 새 연결에 빈 공격대원을 맡기고 그 번호와 확인 틱(`makeInputAcks`)을 @p snapshot 에 채웁니다. */
        void sendToMembers( BossRaidSnapshot& snapshot );
        /** @brief 호스트: 지금 판을 @p outSnapshot 의 상태 바이트로 씁니다. 판이 열리지 않았거나 바이트가 상한을 넘으면 false 입니다. */
        [[nodiscard]] bool tryMakeHostSnapshot( BossRaidSnapshot& outSnapshot );
        /** @brief 호스트: 공격대원마다 그 자리가 치른 예측 틱(`NetInputAck::computeTick`)입니다. 0 은 원격 입력을 받지 않은 자리입니다. */
        vector<uint32> makeInputAcks() const;
        /**
         * @brief 클라이언트: 호스트의 판 @p snapshot 을 이 판에 덮고, 넘어간 단계의 소리 · 결과 · 이번 주 보상을 이쪽에서 치릅니다.
         * @details 데이터와 맞지 않는 판은 버리고 false 입니다. 받아들인 뒤로 이 판은 호스트를 따른다 — 준비 화면 조작(`moveRow` · `changeRow` · `confirm`)을 받지 않는다.
         *          들어왔을 때 이미 끝나 있던 판은 결과만 보이고 보상을 치르지 않는다(끝나는 걸음을 함께 본 사람만 받는다). 자리를 못 받아 구경하는 사람도 받지 않는다.
         *          규칙 상태는 받은 그대로이고, 공격대 · 보스의 자리는 표본으로 모아 이어 그린다(`followServerClock`). @p sendInterval 은 호스트가 보내는 간격이다.
         */
        [[nodiscard]] bool applyHostSnapshot( const BossRaidSnapshot& snapshot, Duration sendInterval );
        /** @brief 클라이언트: 그리는 시각을 월드 서버 시계에 맞춥니다. 새 판이 오지 않은 프레임에도 부릅니다. */
        void followServerClock();
        /** @brief 클라이언트: 호스트에 마지막으로 보낸 조작 @p sent 를 내 공격대원의 그리는 자리에 바로 적용합니다. 보낸 뒤 프레임마다 부릅니다. 규칙 상태는 받은 판 그대로입니다. */
        void predictLocalMember( GameSeconds frameTime, const BossRaidMemberInput& sent );
        /** @brief 호스트: 원격 사람의 조작 @p input 을 공격대원 @p memberIndex 에 겁니다. 자동 플레이면 동료 판단에 돌려줍니다. 0 번과 범위 밖은 받지 않습니다. */
        void applyMemberInput( int32 memberIndex, const BossRaidMemberInput& input );
        /** @brief 호스트: 원격 사람이 떠난 공격대원을 동료 판단에 돌려줍니다. */
        void releaseMember( int32 memberIndex );
        /** @brief 클라이언트: 지금까지 모인 이쪽 조작입니다. 누름은 남아 있으므로 보낸 뒤 `clearMemberPresses` 로 비웁니다. */
        BossRaidMemberInput makeMemberInput() const;
        /** @brief 클라이언트: 호스트에 보낸 누름을 비웁니다(이동은 다음 입력까지 남는다). */
        void clearMemberPresses() { _command.clearPresses(); }
        /** @brief 받은 표본 사이를 이은 공격대원 @p index 의 자리입니다. 표본이 없으면 규칙의 자리입니다. */
        float2 computeTrackedMemberPosition( int32 index ) const;
        /** @brief 저장한 진행을 읽고 이번 주로 넘깁니다. 진행 파일 이름이 틀렸으면 false 입니다. */
        [[nodiscard]] bool openProgress();
        FUNCTION( TestCallable )
        void saveProgress() const;
        /** @brief 걸음 뒤의 일(소리 · 결과 로그 · 끝내기)을 합니다. */
        void settle( BossRaidPhase before, int32 counterCount, int32 staggerCount );
        /** @brief `serializeGameState` 의 몸통입니다. 쓰기는 `io.isOk()`, 읽기는 읽은 판을 받아들였을 때만 true 입니다(데이터와 맞지 않으면 버리고 그대로 둔다). @p bPreparing 이면 읽은 판에 싸움이 없습니다. */
        bool serializeRaid( StateIO& io, bool bPreparing );

    private:
        PROPERTY( Required, Category = "Run", DisplayName = "Skill Trees", Tooltip = "Skill tree catalog whose trees hold the tripod nodes" )
        AssetRef<SkillTreeCatalog> _tripodTreePath{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Counter Sound" )
        hashed_string _counterSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Stagger Sound" )
        hashed_string _staggerSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Gimmick Sound" )
        hashed_string _gimmickSound{};
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two raid states the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 100 ) };

        BoundAssetRef<BossRaidCatalog>     _pCatalog;
        shared_ptr<const SkillTreeCatalog> _pTrees;
        PROPERTY( CustomSave )
        BossRaidEncounter _encounter;
        PROPERTY( CustomSave )
        BossRaidBuild _build;
        PROPERTY( NoSave )
        BossRaidProgress _progress{}; ///< 판 상태가 아니라 저장 파일에 남는 누적 진행
        PROPERTY( RuntimeState )
        int32 _refusalCount{ 0 };
        PROPERTY( CustomSave )
        int32 _row;
        PROPERTY( CustomSave )
        int32 _gateIndex;
        PROPERTY( NoSave )
        BossRaidCommand _command;
        PROPERTY( NoSave )
        NetPoseTrack _hostTrack{}; ///< 클라이언트: 호스트가 보낸 공격대 · 보스 자세
        PROPERTY( NoSave )
        NetSelfPose _selfPose{}; ///< 클라이언트: 내 공격대원의 예측 자리
        PROPERTY( NoSave )
        array<NetInputAck, BossRaidEncounter::kPartySize> _arrInputAck{}; ///< 호스트: 원격 공격대원의 입력을 어디까지 치렀는가
        PROPERTY( NoSave )
        int32 _localMember; ///< `getLocalMember`
        PROPERTY( NoSave )
        MatchNetSession<BossRaidSnapshot, BossRaidMemberInput> _session{}; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
        PROPERTY( NoSave )
        RemoteSeatTable<> _seatTable{}; ///< 서버: 원격 연결이 맡은 공격대원
        PROPERTY( NoSave )
        vector<MatchReceivedInput<BossRaidMemberInput>> _listRemoteInput{}; ///< 서버: 이번 걸음에 꺼낸 공격대원 조작
        PROPERTY( NoSave )
        vector<int32> _listConnection{}; ///< 서버: 이번 판을 받을 연결
        PROPERTY( NoSave )
        BossRaidMemberInput _sentInput{}; ///< 클라이언트: 마지막으로 올린 조작
        PROPERTY( NoSave )
        MatchInputPacer _inputPacer{}; ///< 클라이언트: 조작을 올릴 때
        PROPERTY( NoSave )
        uint32 _sendTick{ 0 }; ///< 서버: 보낸 판의 차례. 세션과 함께 `startGame` 이 다시 센다
        PROPERTY( NoSave )
        uint32 _seenTick{ 0 }; ///< 클라이언트: 마지막으로 받아 본 판의 차례(0 은 아직 없음)
        PROPERTY( NoSave, ReadOnly, Watch = "BossRaidNet.RemoteInputs", Tooltip = "Inputs of remote people the host applied to their party members (auto play notices are not counted)" )
        int32 _remoteInputCount{ 0 };
        PROPERTY( NoSave )
        uint8 _bFollowingHost : 1; ///< 호스트의 판을 받았다(`applyHostSnapshot`) — 준비 화면 조작을 받지 않는다
        PROPERTY( NoSave )
        uint8 _bSpectator : 1; ///< 호스트가 자리를 주지 않아 구경만 한다 — 보상을 받지 않는다
        PROPERTY( NoSave )
        uint8                  _bInputServed : 1; ///< 클라이언트: 마지막 표본에서 호스트가 내 입력으로 내 공격대원을 몰았다. 아니면 동료 판단이 몬다
        [[maybe_unused]] uint8 _reserved     : 5;
    };
} // namespace sw
