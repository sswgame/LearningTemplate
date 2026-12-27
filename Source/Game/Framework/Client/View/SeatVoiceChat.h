/**
 * @file SeatVoiceChat.h
 * @brief 자리 세션(`SeatNetSessionComponent`)의 음성을 잇는 뷰의 한 벌입니다 — 들은 패킷을 재생하고, 마이크의 말을 패킷으로 만들어 세션에 싣습니다.
 * @details 뷰마다 마이크(`VoiceCapture`) · 재생(`VoicePlayback`) 멤버 둘과 "들은 것 넣기 → 재생 → 잡기 → 보내기" 를 다시 적던 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Client/View/VoiceCapture.h"
#include "Game/Framework/Client/View/VoicePlayback.h"

namespace sw
{
    class GameObjectManager;
    class SeatNetSessionComponent;

    /** @class SeatVoiceChat @brief 뷰가 멤버 하나로 드는 음성 잇기입니다. 게임 스레드(틱 뒤)에서만 씁니다. */
    class SW_GAME_API SeatVoiceChat
    {
    public:
        /**
         * @brief 한 프레임의 음성입니다. @p pSession 이 들은 패킷을 재생에 넣고, @p bTalking 이면 마이크의 말을 패킷으로 만들어 @p pSession 에 싣습니다.
         * @return 이번 프레임에 만든 패킷 수입니다. 세션이 없으면(@p pSession nullptr) 재생 · 잡기만 하고 패킷은 버린다 — 혼자 하는 판이 "말했다" 를 이 수로 안다.
         */
        uint32 update( const GameObjectManager* pManager, SeatNetSessionComponent* pSession, bool bTalking );
        /** @brief 마이크를 닫고 모은 소리를 버립니다(플레이 끝). */
        void close();

    private:
        VoiceCapture  _capture{}; ///< 마이크 — 다시 켜면 새로 연다
        VoicePlayback _playback{};
    };
} // namespace sw
