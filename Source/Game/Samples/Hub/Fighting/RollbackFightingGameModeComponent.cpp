/**
 * @file RollbackFightingGameModeComponent.cpp
 * @brief 격투 미니게임(fighting)의 디렉터 — 혼자 하면 격투 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 두 사람이 버튼 한 바이트만 나누는 롤백 대전입니다.
 * @details 격투 키트(`Game_Fighting`)와 락스텝 키트(`Game_NetLockstep`)를 섞는 게임 몫이다(키트끼리는 서로 모른다). 서버(리슨 호스트)가 0 번(왼쪽), 붙은 클라이언트가 1 번(오른쪽)을 쥐고
 *          컴퓨터 상대는 쓰지 않는다. 클라이언트의 승패는 자기 번호 기준이다(`getLocalPlayer`). HUD 와 카메라는 키트 그대로라 0 번 기준이다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Samples/Hub/Fighting/FightingRollbackSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RollbackFightingGameModeComponent
     * @brief 넷 세션이 열렸으면 두 프로세스가 같은 프레임을 롤백으로 맞춰 돕니다. 판 끝 · 소리는 모든 입력이 확인된 프레임의 알림만 냅니다.
     */
    REFLECT( Category = "Fighting", DisplayName = "Rollback Fighting Game Mode", Tooltip = "Runs the fighting match; with an open net session two players share only their buttons (rollback)" )
    class RollbackFightingGameModeComponent : public FightingGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RollbackFightingGameModeComponent( GameObject& owner );
        ~RollbackFightingGameModeComponent() override;

        /** @brief 롤백을 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        [[nodiscard]] bool submitPlayerDraft( const hashed_string& choice ) override;
        int32              getLocalPlayer() const override { return _rollback.getLocalPlayer(); }

        /** @brief 롤백 세션이 돌린 프레임 수입니다. 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Frame", Tooltip = "Frame the rollback match reached (no value outside a network match)" )
        optional<int32> findRollbackFrame() const;
        /** @brief 이 프로세스가 맡은 플레이어입니다(0 서버, 1 클라이언트). 롤백 대전이 아니면 값이 없습니다. */
        FUNCTION( Watch = "FightingRollback.Player", Tooltip = "Player this process runs in the network match (0 host, 1 client; no value outside one)" )
        optional<int32> findRollbackPlayer() const;
        /** @brief 이 프로세스의 판을 상대와 한 번 갈라놓습니다(서버의 정정을 테스트한다). 롤백 대전이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "rollback.corrupt", Tooltip = "Make this process's rollback match diverge once so the host has to correct it" ) bool corruptState();

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               advanceStep( bool bAutoPlay ) override;
        bool               isSetupExternal() const override { return _rollback.isActive(); }
        void               pollMatchEvents( vector<FightingEvent>& outListEvent ) override;

    private:
        /** @brief 지금 차례가 내 것이면 고른 후보의 입력 바이트를 냅니다(자동 플레이면 고를 수 있는 첫 후보). 아니면 빈 고르기입니다. */
        uint8 makeDraftInput( bool bAutoPlay );

    private:
        PROPERTY( Transient )
        int32 _pendingChoice; ///< 고른 후보 번호. `_pendingTurn` 차례에만 보낸다
        PROPERTY( Transient )
        int32 _pendingTurn; ///< 고른 때의 단계 · 차례(`makeTurnKey`)
        PROPERTY( Transient )
        FightingRollbackSession _rollback; ///< 2 인 대전(넷 세션이 열렸을 때)의 롤백. 판 상태가 아니라 세이브에 싣지 않는다
    };

    RollbackFightingGameModeComponent::RollbackFightingGameModeComponent( GameObject& owner )
        : FightingGameModeComponent{ owner }
        , _pendingChoice{ constant::invalid_index::kInt32 }
        , _pendingTurn{ constant::invalid_index::kInt32 }
        , _rollback{}
    {
    }

    RollbackFightingGameModeComponent::~RollbackFightingGameModeComponent() = default;

    namespace
    {
        struct RollbackFightingGameModeComponentInternal
        {
            static constexpr int32 kFighterStageOffset = 100; ///< 무대 단계와 캐릭터 단계의 차례 번호가 겹치지 않게 한다

            static int32 makeTurnKey( const FightingMatchSetup& setup )
            {
                return setup.findDraft()->getTurnIndex() + ( setup.isStagePhase() ? 0 : kFighterStageOffset );
            }
        };
    } // namespace

    void RollbackFightingGameModeComponent::onEndPlay()
    {
        _rollback.close();
        FightingGameModeComponent::onEndPlay();
    }

    bool RollbackFightingGameModeComponent::startGame()
    {
        if ( FightingGameModeComponent::startGame() == false || _rollback.open() == false )
            return false;
        _pendingChoice = constant::invalid_index::kInt32;
        _pendingTurn   = constant::invalid_index::kInt32;
        return true;
    }

    void RollbackFightingGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        // 판 도중 상대를 잃으면 판을 비김으로 끝낸다 - 남은 사람이 컴퓨터를 상대로 이어 하지 않는다(클라이언트는 1 번이라 키트의 컴퓨터 상대 자리와 맞지 않는다).
        if ( _rollback.releaseLostSession() )
        {
            SW_LOG_INFO_ID( "RollbackFighting.PeerLost", "[Fighting] the other player left or the match diverged - the match ends in a draw" );
            finishMatch( MatchResult::Draw );
            return;
        }
        FightingGameModeComponent::updateMatch( frameTime );
    }

    void RollbackFightingGameModeComponent::advanceStep( bool bAutoPlay )
    {
        if ( _rollback.isActive() == false )
        {
            FightingGameModeComponent::advanceStep( bAutoPlay );
            return;
        }
        uint8 localByte = 0;
        if ( getSetup().isActive() )
            localByte = makeDraftInput( bAutoPlay );
        else
            localByte = FightingMatch::encodeInput( bAutoPlay ? makeBotInput( _rollback.getLocalPlayer() ) : consumePlayerInput() );
        (void)_rollback.advance( requireMatch(), getMutableSetup(), getStepSeconds(), localByte ); // 못 낸 걸음은 건너뛴다(상대를 기다리거나 너무 앞섰다)
    }

    bool RollbackFightingGameModeComponent::submitPlayerDraft( const hashed_string& choice )
    {
        if ( _rollback.isActive() == false )
            return FightingGameModeComponent::submitPlayerDraft( choice );
        const FightingMatchSetup& setup = getSetup();
        if ( setup.isAvailable( _rollback.getLocalPlayer(), choice ) == false )
            return false;
        const vector<hashed_string>& listChoice = setup.getChoices();
        for ( int32 index = 0; index < static_cast<int32>( listChoice.size() ); ++index )
        {
            if ( listChoice[static_cast<size_t>( index )] != choice )
                continue;
            _pendingChoice = index;
            _pendingTurn   = RollbackFightingGameModeComponentInternal::makeTurnKey( setup );
            return true;
        }
        return false;
    }

    uint8 RollbackFightingGameModeComponent::makeDraftInput( bool bAutoPlay )
    {
        const FightingMatchSetup& setup = getSetup();
        const DraftTurn* const    pTurn = setup.findDraft()->findTurn();
        if ( pTurn == nullptr || pTurn->_team != _rollback.getLocalPlayer() )
            return FightingRollbackSession::makeDraftByte( constant::invalid_index::kInt32 );
        const int32 turnKey = RollbackFightingGameModeComponentInternal::makeTurnKey( setup );
        if ( bAutoPlay && _pendingTurn != turnKey )
        {
            for ( const hashed_string& choice : setup.getChoices() )
            {
                if ( submitPlayerDraft( choice ) )
                    break;
            }
        }
        // 차례가 넘어갈 때까지 계속 싣는다 — 한 번만 실으면 멈춘 프레임에 먼저 실린 값에 가려진다.
        return FightingRollbackSession::makeDraftByte( _pendingTurn == turnKey ? _pendingChoice : constant::invalid_index::kInt32 );
    }

    void RollbackFightingGameModeComponent::pollMatchEvents( vector<FightingEvent>& outListEvent )
    {
        if ( _rollback.isActive() )
            _rollback.collectConfirmedEvents( outListEvent );
        else
            FightingGameModeComponent::pollMatchEvents( outListEvent );
    }

    optional<int32> RollbackFightingGameModeComponent::findRollbackFrame() const
    {
        return _rollback.isActive() ? optional<int32>( _rollback.getSession().getFrame() ) : nullopt;
    }

    bool RollbackFightingGameModeComponent::corruptState()
    {
        if ( _rollback.isActive() == false )
            return false;
        _rollback.requestCorrupt();
        return true;
    }

    optional<int32> RollbackFightingGameModeComponent::findRollbackPlayer() const
    {
        return _rollback.isActive() ? optional<int32>( _rollback.getLocalPlayer() ) : nullopt;
    }
} // namespace sw

#include "RollbackFightingGameModeComponent.cpp.gen.inl"
