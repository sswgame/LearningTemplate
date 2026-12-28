/**
 * @file SeatNetSessionComponent.h
 * @brief `SeatSession` 을 씬의 넷 링크에 붙이는 컴포넌트 바탕입니다. 게임은 파생에서 자리 적용 · 상태 쓰기 · 읽기 · 들리는 세기만 정합니다.
 * @details 호스트(리슨 서버 · 혼자 하는 게임)는 0 번 자리이고 접속한 연결은 1 번부터 받는다. 음성의 거리 감쇠는 서버가 정하고, 여기서는 저장하지 않고 넘기기만 한다.
 *          shortcut: 전용 서버에서도 0 번 자리는 호스트 몫으로 비어 있다, 전용 서버로 이 게임을 열 때 첫 원격 자리를 데이터로 뺀다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

#include "Foundation/Compression/VoiceChatFormat.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    REFLECT( Abstract, Category = "Network", DisplayName = "Seat Net Session", Tooltip = "Base of server-authoritative seat multiplayer with proximity voice" )
    class SW_GAME_API SeatNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32  kHostSeat    = 0;
        static constexpr uint32 kStateStride = 4; ///< 상태를 보내는 간격(서버 틱, 약 66 ms)

        explicit SeatNetSessionComponent( GameObject& owner );
        ~SeatNetSessionComponent() override;

        void onEndPlay() override;

        /** @brief 서버가 따로 있는 클라이언트면 true 입니다(게임을 스스로 돌리지 않는다). */
        bool isReplica() const { return isStarted() && isServer() == false; }
        /** @brief 내 자리입니다. 클라이언트가 아직 자리를 모르면 `SeatSessionMessage::kNoSeat` 입니다. */
        FUNCTION( Watch = "Seat.Local", Tooltip = "Seat of the local player; -1 before the server assigns one" )
        int32 getLocalSeat() const { return isReplica() ? _client.getSeat() : kHostSeat; }

        /** @brief 내 마이크의 Opus 패킷 하나를 내보냅니다. */
        void submitVoice( const vector<uint8>& packet );
        /** @brief 지난 호출 뒤에 나에게 들린 블록입니다. 재생하는 쪽이 가져갑니다. */
        vector<SeatVoiceBlock> takeHeard();

        /** @brief 마이크 없이 자리 @p speakerSeat 에서 시험음 한 블록을 말하게 합니다(시나리오). 클라이언트는 자기 자리로만 말하고, 그 블록은 마이크와 같은 길로 서버에 갑니다. */
        [[nodiscard]] FUNCTION( DevCommand = "seat.voicetone", Tooltip = "Speak one test tone block from a seat without a microphone" )
        bool feedVoiceTone( float32 speakerSeat );

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) final;
        void updateNetSession( GameObjectManager& manager ) final;

        /** @brief 게임이 쓰는 자리 수입니다. */
        virtual int32 getSeatCount() const = 0;
        /** @brief 서버: 받은 행동 · 입력을 게임에 적용하고 바뀐 레코드를 냅니다. */
        virtual void updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) = 0;
        /** @brief 서버: 자리 @p seat 에게 보여도 되는 상태만 씁니다. */
        virtual void writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) = 0;
        /** @brief 클라이언트: 받은 상태를 적용하고 입력 · 행동을 보냅니다. */
        virtual void updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) = 0;
        /** @brief @p listener 에게 @p speaker 의 말이 들리는 세기([0, 1])입니다. 0 이면 보내지 않습니다. */
        virtual float32 computeVoiceGain( int32 speaker, int32 listener ) const = 0;
        /** @brief 자리 @p speaker 가 말했습니다(서버 · 혼자 하는 게임). */
        virtual void onVoiceReceived( GameObjectManager& /*manager*/, int32 /*speaker*/ ) {}

    private:
        void routeVoice( GameObjectManager& manager, const SeatVoiceBlock& block );
        void pushHeard( SeatVoiceBlock&& block );

    private:
        PROPERTY( Transient )
        SeatSessionServer _server{};
        PROPERTY( Transient )
        SeatSessionClient _client{};
        PROPERTY( Transient )
        vector<SeatVoiceBlock> _heardList{};
        PROPERTY( Transient )
        MonotonicNanoseconds _lastUpdateTime{};
        PROPERTY( Transient )
        uint32 _sentStateIndex{ 0 }; ///< 서버: 상태를 마지막으로 보낸 `서버 틱 / kStateStride`
        PROPERTY( Transient )
        VoiceChatEncoder _toneEncoder{}; ///< 시험음(`seat.voicetone`)의 흐름
        PROPERTY( Transient )
        uint32 _hostVoiceSequence{ 0 };
        PROPERTY( Transient )
        uint32 _toneSequence{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "Seat.VoiceHeard", Tooltip = "Voice blocks the local player has heard" )
        int32 _heardCount{ 0 };
    };
} // namespace sw
