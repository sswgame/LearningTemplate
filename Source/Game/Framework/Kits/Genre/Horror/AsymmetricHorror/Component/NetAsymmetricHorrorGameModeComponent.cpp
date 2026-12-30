/**
 * @file NetAsymmetricHorrorGameModeComponent.cpp
 * @brief 비대칭 호러 미니게임(asymmetrichorror)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)의 판 스냅샷을 붙은 클라이언트에 주기로 보냅니다.
 * @details 규칙은 `AsymmetricHorrorGameModeComponent` 가 하고 여기는 스냅샷을 공용 세션(`MatchNetSession`)에 잇는다. 클라이언트는 자기 판을 그대로 돌리고 받은 마지막 스냅샷만 든다.
 *          스냅샷은 화면용으로 양자화한 값이라 판 상태로 복원하지 않는다(`AsymmetricHorrorSnapshot`).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NetAsymmetricHorrorGameModeComponent
     * @brief 넷 세션이 열렸으면 서버가 간격(`_netSendInterval`)마다 판 스냅샷을 보냅니다. 판이 끝난 걸음에는 마지막 상태를 간격과 무관하게 보냅니다.
     */
    REFLECT( Category = "AsymmetricHorror", DisplayName = "Net Asymmetric Horror Game Mode", Tooltip = "Runs the asymmetric horror match; with an open net session the host sends its match snapshot to the joined clients" )
    class NetAsymmetricHorrorGameModeComponent : public AsymmetricHorrorGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NetAsymmetricHorrorGameModeComponent( GameObject& owner );
        ~NetAsymmetricHorrorGameModeComponent() override;

        /** @brief 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 서버가 보낸 마지막 스냅샷의 틱입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "AsymmetricHorrorNet.SnapshotTick", Tooltip = "Tick of the last match snapshot received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;

    private:
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two snapshots the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 200 ) };
        PROPERTY( NoSave )
        MatchNetSession<AsymmetricHorrorSnapshot> _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
    };

    NetAsymmetricHorrorGameModeComponent::NetAsymmetricHorrorGameModeComponent( GameObject& owner )
        : AsymmetricHorrorGameModeComponent{ owner }
        , _session{}
    {
    }

    NetAsymmetricHorrorGameModeComponent::~NetAsymmetricHorrorGameModeComponent() = default;

    void NetAsymmetricHorrorGameModeComponent::onEndPlay()
    {
        _session.close();
        AsymmetricHorrorGameModeComponent::onEndPlay();
    }

    bool NetAsymmetricHorrorGameModeComponent::startGame()
    {
        return AsymmetricHorrorGameModeComponent::startGame() && _session.open();
    }

    void NetAsymmetricHorrorGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        AsymmetricHorrorGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        AsymmetricHorrorSnapshot snapshot;
        getMatch().makeSnapshot( snapshot );
        _session.send( snapshot, isMatchEnded() );
    }

    optional<int32> NetAsymmetricHorrorGameModeComponent::findNetSnapshotTick() const
    {
        const AsymmetricHorrorSnapshot* const pSnapshot = _session.findRemote();
        return pSnapshot != nullptr ? optional<int32>( static_cast<int32>( pSnapshot->_tick ) ) : nullopt;
    }
} // namespace sw

#include "NetAsymmetricHorrorGameModeComponent.cpp.gen.inl"
