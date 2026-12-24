/**
 * @file NetLaneBattleGameModeComponent.cpp
 * @brief 공격로 대전 미니게임(lanebattle)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)가 판의 정본입니다(가드 · 패리 판정 포함).
 * @details 호스트는 0 번, 원격 클라이언트는 서버가 앉힌 자리(`findSeat`)를 몬다. 클라이언트의 명령은 서버가 검사해 받아들인 것만 양쪽 판에 들어간다(`LaneBattleNetSession`).
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"
#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NetLaneBattleGameModeComponent
     * @brief 서버는 원격 요청을 자기 판에 넣고 기록 · 걸음을 보내며, 클라이언트는 받은 기록을 그 걸음에 다시 넣습니다.
     */
    REFLECT( Category = "LaneBattle", DisplayName = "Net Lane Battle Game Mode", Tooltip = "Runs the lane battle; with an open net session the host is the authority and each client controls one champion, seated on alternating teams" )
    class NetLaneBattleGameModeComponent : public LaneBattleGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NetLaneBattleGameModeComponent( GameObject& owner );
        ~NetLaneBattleGameModeComponent() override;

        /** @brief 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        int32              getLocalPlayer() const override;
        [[nodiscard]] bool submitPlayerCommand( LaneCommand command ) override;

        /** @brief 넷 판에서 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). */
        FUNCTION( Watch = "LaneBattleNet.RemoteCommands", Tooltip = "Commands of the remote player the match accepted" )
        int32 countRemoteCommands() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               advanceMatch( GameSeconds frameTime ) override;

    private:
        void advanceServer( GameSeconds frameTime );

    private:
        PROPERTY( Transient )
        LaneBattleNetSession _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
    };
} // namespace sw

namespace sw
{
    NetLaneBattleGameModeComponent::NetLaneBattleGameModeComponent( GameObject& owner )
        : LaneBattleGameModeComponent{ owner }
        , _session{}
    {
    }

    NetLaneBattleGameModeComponent::~NetLaneBattleGameModeComponent() = default;

    void NetLaneBattleGameModeComponent::onEndPlay()
    {
        _session.close();
        LaneBattleGameModeComponent::onEndPlay();
    }

    int32 NetLaneBattleGameModeComponent::getLocalPlayer() const
    {
        if ( _session.isClient() == false )
            return LaneBattleGameModeComponent::getLocalPlayer();
        const int32 seat = _session.getSeatSlot();
        if ( seat != constant::invalid_index::kInt32 )
            return seat;
        // 자리를 받기 전에는 첫 원격 자리를 보여 준다(명령은 `submitPlayerCommand` 가 막는다).
        const LaneBattleCatalog* const pCatalog = getMatch().getCatalog();
        return pCatalog != nullptr ? LaneBattleNetTraits::findSeat( *pCatalog, 0 ) : 0;
    }

    bool NetLaneBattleGameModeComponent::submitPlayerCommand( LaneCommand command )
    {
        if ( _session.isClient() == false )
            return LaneBattleGameModeComponent::submitPlayerCommand( command );
        const bool bSeated = _session.getSeatSlot() != constant::invalid_index::kInt32;
        return bSeated && isAcceptingInput() && _session.sendCommand( getMatch(), command ); // 판에는 서버가 받아들인 뒤에 들어온다
    }

    int32 NetLaneBattleGameModeComponent::countRemoteCommands() const
    {
        int32 count = 0;
        for ( const LaneCommand& command : getMatch().getCommandLog() )
        {
            count += command._champion != 0 && command._kind != LaneCommandKind::SetBot ? 1 : 0;
        }
        return count;
    }

    bool NetLaneBattleGameModeComponent::startGame()
    {
        if ( LaneBattleGameModeComponent::startGame() == false || _session.open( *getMatch().getCatalog() ) == false )
            return false;
        if ( _session.isClient() == false )
            return true;
        // 클라이언트의 판은 서버의 기록만 받는다 — 시작하며 넣은 자동 플레이 명령을 버리고 다시 연다.
        return editMatch().initialize( *getMatch().getCatalog(), getMatch().getSeed() );
    }

    void NetLaneBattleGameModeComponent::advanceMatch( GameSeconds frameTime )
    {
        if ( _session.isClient() )
            _session.advanceClient( editMatch(), frameTime.count() );
        else
            advanceServer( frameTime );
    }

    void NetLaneBattleGameModeComponent::advanceServer( GameSeconds frameTime )
    {
        if ( _session.isServer() )
            _session.applyRequests( editMatch() );
        LaneBattleGameModeComponent::advanceMatch( frameTime );
        _session.sendProgress( getMatch().getCommandLog(), getMatch().getStepCount() );
    }
} // namespace sw

#include "NetLaneBattleGameModeComponent.cpp.gen.inl"
